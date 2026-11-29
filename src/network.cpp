#include "network.h"
#include <iphlpapi.h>
#include <icmpapi.h>
#include <ipexport.h>
#include <winhttp.h>
#include <wlanapi.h>
#include <wbemidl.h>
#include <wrl/client.h>
#include <roapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <cstddef>
#include <cstring>
#include <memory>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
struct ComApartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
struct Bstr {
    BSTR value;
    explicit Bstr(const wchar_t* source) : value(SysAllocString(source)) {}
    ~Bstr() { SysFreeString(value); }
};
int ReadByte(IWbemClassObject* row, const wchar_t* name) {
    VARIANT value{};
    CIMTYPE type = 0;
    int result = -1;
    if (SUCCEEDED(row->Get(name, 0, &value, &type, nullptr)) && type == CIM_UINT8) {
        if (value.vt == VT_UI1) result = value.bVal;
        if (value.vt == VT_UI2 && value.uiVal <= 255) result = value.uiVal;
        if (value.vt == VT_I2 && value.iVal >= 0 && value.iVal <= 255) result = value.iVal;
        if (value.vt == VT_I4 && value.lVal >= 0 && value.lVal <= 255) result = value.lVal;
    }
    VariantClear(&value);
    return result;
}
std::wstring Rate(ULONG64 rate) {
    if (!rate || rate == std::numeric_limits<ULONG64>::max()) return L"unknown";
    wchar_t text[40]{};
    if (rate >= 1'000'000'000) swprintf_s(text, L"%.3g Gbps", static_cast<double>(rate) / 1e9);
    else if (rate >= 1'000'000) swprintf_s(text, L"%.3g Mbps", static_cast<double>(rate) / 1e6);
    else swprintf_s(text, L"%.3g Kbps", static_cast<double>(rate) / 1e3);
    return text;
}
}

static_assert(TcpStatus{0, 254, 0}.repairable());
static_assert(!TcpStatus{0, 3, 1}.repairable());
static_assert(!TcpStatus{0, 254, 1}.repairable());
static_assert(!TcpStatus{0, 255, 0}.repairable());
static_assert(!TcpStatus{1, 254, 0}.repairable());
static_assert(!TcpStatus{3, 254, 0}.repairable());
static_assert(!TcpStatus{}.repairable());

TcpStatus ReadTcpStatus() {
    ComApartment apartment;
    if (FAILED(apartment.result)) return {};
    ComPtr<IWbemLocator> locator;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(locator.GetAddressOf())))) return {};
    const Bstr nameSpace(L"ROOT\\StandardCimv2");
    const Bstr language(L"WQL");
    const Bstr query(L"SELECT AutoTuningLevelLocal, AutoTuningLevelGroupPolicy, AutoTuningLevelEffective "
                     L"FROM MSFT_NetTCPSetting WHERE SettingName='Internet'");
    if (!nameSpace.value || !language.value || !query.value) return {};
    ComPtr<IWbemServices> services;
    if (FAILED(locator->ConnectServer(nameSpace.value, nullptr, nullptr, nullptr,
                                      WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr,
                                      services.GetAddressOf()))) return {};
    if (FAILED(CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                                nullptr, EOAC_NONE))) return {};
    ComPtr<IEnumWbemClassObject> rows;
    if (FAILED(services->ExecQuery(language.value, query.value,
                                  WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_FORWARD_ONLY,
                                  nullptr, rows.GetAddressOf()))) return {};
    ComPtr<IWbemClassObject> row;
    ULONG count = 0;
    if (rows->Next(2500, 1, row.GetAddressOf(), &count) != WBEM_S_NO_ERROR || count != 1 || !row)
        return {};
    ComPtr<IWbemClassObject> extra;
    if (rows->Next(2500, 1, extra.GetAddressOf(), &count) != WBEM_S_FALSE || count != 0)
        return {};
    const auto local = ReadByte(row.Get(), L"AutoTuningLevelLocal");
    const auto policy = ReadByte(row.Get(), L"AutoTuningLevelGroupPolicy");
    const auto effective = ReadByte(row.Get(), L"AutoTuningLevelEffective");
    if (local < 0 || local > 4 || policy < 0 || (policy > 4 && policy != 254 && policy != 255) ||
        effective < 0 || effective > 1) return {};
    return {local, policy, effective};
}

std::wstring DescribeTcp(TcpStatus status) {
    constexpr const wchar_t* levels[]{L"Disabled", L"Highly restricted", L"Restricted", L"Normal", L"Experimental"};
    if (!status.available()) return L"Status unavailable";
    if (status.effective == 1) {
        if (status.policy < 0 || status.policy > 4) return L"Managed by policy";
        return std::wstring(levels[status.policy]) + L" (policy)";
    }
    return levels[status.local];
}

namespace {
using RouteChoice = DefaultRoute;

RouteChoice FindDefaultAdapter(ADDRESS_FAMILY family, MIB_IF_ROW2& best, bool requireComplete = false,
                               IN_ADDR* ipv4NextHop = nullptr) {
    PMIB_IPFORWARD_TABLE2 table = nullptr;
    if (GetIpForwardTable2(family, &table) != NO_ERROR || !table) return RouteChoice::Unavailable;
    const std::unique_ptr<MIB_IPFORWARD_TABLE2, decltype(&FreeMibTable)> routes(table, FreeMibTable);
    uint64_t metric = std::numeric_limits<uint64_t>::max();
    bool ambiguous = false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& route = table->Table[i];
        if (route.DestinationPrefix.PrefixLength) continue;
        MIB_IPINTERFACE_ROW ip{};
        InitializeIpInterfaceEntry(&ip);
        ip.Family = family;
        ip.InterfaceLuid = route.InterfaceLuid;
        if (GetIpInterfaceEntry(&ip) != NO_ERROR) {
            if (requireComplete) return RouteChoice::Unavailable;
            continue;
        }
        if (!ip.Connected) continue;
        MIB_IF_ROW2 adapter{};
        adapter.InterfaceLuid = route.InterfaceLuid;
        if (GetIfEntry2(&adapter) != NO_ERROR) {
            if (requireComplete) return RouteChoice::Unavailable;
            continue;
        }
        if (adapter.OperStatus != IfOperStatusUp) continue;
        const uint64_t combined = static_cast<uint64_t>(ip.Metric) + route.Metric;
        if (combined < metric) {
            best = adapter;
            metric = combined;
            ambiguous = false;
            if (ipv4NextHop) *ipv4NextHop = route.NextHop.Ipv4.sin_addr;
        } else if (combined == metric && (adapter.InterfaceLuid.Value != best.InterfaceLuid.Value ||
                   (ipv4NextHop && ipv4NextHop->s_addr != route.NextHop.Ipv4.sin_addr.s_addr))) {
            ambiguous = true;
        }
    }
    if (!best.InterfaceLuid.Value) return RouteChoice::None;
    return ambiguous ? RouteChoice::Ambiguous : RouteChoice::Found;
}

bool IsUsableIp(const SOCKADDR_INET& address) {
    if (address.si_family == AF_INET) {
        const auto& ip = address.Ipv4.sin_addr.S_un.S_un_b;
        return ip.s_b1 != 0 && ip.s_b1 != 127 && ip.s_b1 < 224 &&
               (ip.s_b1 != 169 || ip.s_b2 != 254);
    }
    if (address.si_family != AF_INET6) return false;
    const auto& ip = address.Ipv6.sin6_addr;
    return !IN6_IS_ADDR_UNSPECIFIED(&ip) && !IN6_IS_ADDR_LOOPBACK(&ip) &&
           !IN6_IS_ADDR_LINKLOCAL(&ip) && !IN6_IS_ADDR_MULTICAST(&ip) &&
           !IN6_IS_ADDR_V4MAPPED(&ip);
}

std::wstring FormatAddress(const SOCKADDR_INET& address) {
    wchar_t result[INET6_ADDRSTRLEN]{};
    const void* raw = address.si_family == AF_INET
        ? static_cast<const void*>(&address.Ipv4.sin_addr)
        : static_cast<const void*>(&address.Ipv6.sin6_addr);
    return InetNtopW(address.si_family, raw, result, std::size(result)) ? result : L"";
}

bool ResolveSourceAddress(ADDRESS_FAMILY family, const MIB_IF_ROW2& adapter,
                          const SOCKADDR_INET& destination, SOCKADDR_INET& source) {
    auto luid = adapter.InterfaceLuid;
    MIB_IPFORWARD_ROW2 route{};
    if (GetBestRoute2(&luid, 0, nullptr, &destination, 0, &route, &source) != NO_ERROR ||
        route.InterfaceLuid.Value != luid.Value || !IsUsableIp(source)) return false;
    MIB_UNICASTIPADDRESS_ROW unicast{};
    InitializeUnicastIpAddressEntry(&unicast);
    unicast.InterfaceLuid = luid;
    unicast.Address = source;
    return GetUnicastIpAddressEntry(&unicast) == NO_ERROR && !unicast.SkipAsSource &&
           unicast.DadState == IpDadStatePreferred && source.si_family == family;
}

std::wstring ReadLocalIpFor(ADDRESS_FAMILY family, const MIB_IF_ROW2& adapter) {
    SOCKADDR_INET destination{}, source{};
    destination.si_family = family;
    // Documentation addresses are route-table inputs only. This sends no traffic.
    const auto parsed = family == AF_INET
        ? InetPtonW(AF_INET, L"192.0.2.1", &destination.Ipv4.sin_addr)
        : InetPtonW(AF_INET6, L"2001:db8::1", &destination.Ipv6.sin6_addr);
    return parsed == 1 && ResolveSourceAddress(family, adapter, destination, source)
        ? FormatAddress(source) : std::wstring{};
}

std::wstring ReadLocalIpFor(ADDRESS_FAMILY family) {
    MIB_IF_ROW2 adapter{};
    return FindDefaultAdapter(family, adapter) == RouteChoice::Found
        ? ReadLocalIpFor(family, adapter) : std::wstring{};
}

class HttpHandle {
public:
    explicit HttpHandle(HINTERNET handle) : handle_(handle) {}
    ~HttpHandle() { if (handle_) WinHttpCloseHandle(handle_); }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
    HINTERNET Get() const { return handle_; }
private:
    HINTERNET handle_;
};

bool DisableHttpFeatures(HINTERNET request) {
    DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    return WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) != FALSE;
}

}

bool ReadTuningAdapter(GUID& guid, std::wstring& alias) {
    guid = {};
    alias.clear();
    MIB_IF_ROW2 adapter{};
    auto choice = FindDefaultAdapter(AF_INET, adapter, true);
    if (choice == RouteChoice::None) {
        adapter = {};
        choice = FindDefaultAdapter(AF_INET6, adapter, true);
    }
    if (choice != RouteChoice::Found || !adapter.InterfaceAndOperStatusFlags.HardwareInterface ||
        (adapter.Type != IF_TYPE_ETHERNET_CSMACD && adapter.Type != IF_TYPE_IEEE80211)) return false;
    guid = adapter.InterfaceGuid;
    alias = adapter.Alias;
    return true;
}

std::wstring ParsePublicIpResponse(std::string_view body) {
    constexpr size_t maxBody = 64;
    if (body.empty() || body.size() > maxBody) return {};
    const auto start = body.find_first_not_of(" \t\r\n");
    const auto end = body.find_last_not_of(" \t\r\n");
    if (start == std::string_view::npos) return {};
    const auto value = body.substr(start, end - start + 1);
    if (value.size() >= INET6_ADDRSTRLEN || value.find_first_not_of("0123456789abcdefABCDEF:.") !=
        std::string_view::npos) return {};
    const std::wstring literal(value.begin(), value.end());
    SOCKADDR_INET address{};
    address.si_family = AF_INET;
    if (InetPtonW(AF_INET, literal.c_str(), &address.Ipv4.sin_addr) != 1) {
        address = {};
        address.si_family = AF_INET6;
        if (InetPtonW(AF_INET6, literal.c_str(), &address.Ipv6.sin6_addr) != 1) return {};
    }
    return IsUsableIp(address) ? FormatAddress(address) : L"";
}
std::wstring DescribeLink(ADDRESS_FAMILY family) {
    const std::wstring prefix = family == AF_INET ? L"IPv4 local link: " : L"IPv6 local link: ";
    MIB_IF_ROW2 best{};
    switch (FindDefaultAdapter(family, best)) {
    case RouteChoice::Unavailable: return prefix + L"unavailable";
    case RouteChoice::None: return prefix + L"no active default route";
    case RouteChoice::Ambiguous: return prefix + L"multiple equal-cost routes";
    case RouteChoice::Found: break;
    }
    if (!best.InterfaceAndOperStatusFlags.HardwareInterface) return prefix + L"virtual or tunnel route";
    return prefix + Rate(best.ReceiveLinkSpeed) + L" down / " + Rate(best.TransmitLinkSpeed) + L" up";
}

TrafficReading ReadTraffic() {
    MIB_IF_ROW2 adapter{};
    ADDRESS_FAMILY family = AF_INET;
    auto choice = FindDefaultAdapter(family, adapter, true);
    if (choice == RouteChoice::None) {
        family = AF_INET6;
        choice = FindDefaultAdapter(family, adapter, true);
    }
    if (choice != RouteChoice::Found) return {};
    MIB_IF_ROW2 reading{};
    reading.InterfaceLuid = adapter.InterfaceLuid;
    if (GetIfEntry2(&reading) != NO_ERROR || reading.OperStatus != IfOperStatusUp ||
        reading.InterfaceGuid != adapter.InterfaceGuid) return {};
    return {family, reading.InterfaceLuid.Value, reading.InterfaceGuid, reading.Alias, GetTickCount64(),
            reading.InOctets, reading.OutOctets, reading.ReceiveLinkSpeed, reading.TransmitLinkSpeed,
            reading.InterfaceAndOperStatusFlags.HardwareInterface != 0};
}

std::wstring DescribeTraffic(const TrafficReading& start, const TrafficReading& end) {
    if (!start.luid || start.luid != end.luid || start.family != end.family || start.guid != end.guid ||
        end.tickMs <= start.tickMs || end.receivedBytes < start.receivedBytes || end.sentBytes < start.sentBytes)
        return {};
    const auto elapsed = end.tickMs - start.tickMs;
    // Reject unusually late timer delivery or a sleep that straddled the sample.
    if (elapsed < kTrafficSampleMs - 100 || elapsed > kTrafficSampleMs + 1000) return {};
    const auto seconds = static_cast<double>(elapsed) / 1000.0;
    const auto bitsPerMegabit = 1'000'000.0;
    const auto rx = static_cast<double>(end.receivedBytes - start.receivedBytes) * 8 / seconds / bitsPerMegabit;
    const auto tx = static_cast<double>(end.sentBytes - start.sentBytes) * 8 / seconds / bitsPerMegabit;
    wchar_t rates[160]{};
    swprintf_s(rates, L"Sample: %.3f seconds\nReceived: %.4g Mbps\nSent: %.4g Mbps", seconds, rx, tx);
    const auto link = !end.physical ? std::wstring(L"virtual or tunnel adapter")
        : Rate(end.receiveLink) + L" down / " + Rate(end.transmitLink) + L" up";
    return (end.alias.empty() ? std::wstring(L"Unnamed adapter") : end.alias) + L" (" +
        (end.family == AF_INET ? L"IPv4 route" : L"IPv6 route") + L")\n" + rates +
        L"\nNegotiated link: " + link + L"\n\nMeasures traffic that crossed this adapter during the sample.";
}

std::wstring ReadLocalIp() {
    auto ipv4 = ReadLocalIpFor(AF_INET);
    return ipv4.empty() ? ReadLocalIpFor(AF_INET6) : ipv4;
}

std::wstring ReadPublicIp() {
    const HttpHandle session(WinHttpOpen(L"LinkSteady", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.Get() || !WinHttpSetTimeouts(session.Get(), 3000, 3000, 3000, 3000)) return {};
    const HttpHandle connection(WinHttpConnect(session.Get(), L"api64.ipify.org", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection.Get()) return {};
    const HttpHandle request(WinHttpOpenRequest(connection.Get(), L"GET", L"/", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.Get()) return {};
    if (!DisableHttpFeatures(request.Get()) ||
        !WinHttpSendRequest(request.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.Get(), nullptr)) return {};
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) || status != HTTP_STATUS_OK) return {};

    char body[65]{};
    DWORD used = 0;
    const auto deadline = GetTickCount64() + 3000;
    while (used < sizeof(body) && GetTickCount64() < deadline) {
        DWORD received = 0;
        if (!WinHttpReadData(request.Get(), body + used, static_cast<DWORD>(sizeof(body)) - used, &received)) return {};
        if (!received) return ParsePublicIpResponse({body, used});
        used += received;
    }
    return {};
}

namespace {
RouteSummary SummarizeRoute(RouteChoice choice, const MIB_IF_ROW2& adapter) {
    if (choice != RouteChoice::Found) return {choice};
    const auto medium = !adapter.InterfaceAndOperStatusFlags.HardwareInterface ? LinkMedium::Virtual
        : adapter.Type == IF_TYPE_IEEE80211 ? LinkMedium::WiFi
        : adapter.Type == IF_TYPE_ETHERNET_CSMACD ? LinkMedium::Ethernet : LinkMedium::Other;
    return {choice, medium, adapter.ReceiveLinkSpeed, adapter.TransmitLinkSpeed};
}

struct EchoResult {
    DWORD status = 0, milliseconds = 0;
    bool issued = false, replied = false;
};

EchoResult PingIpv4(HANDLE handle, IN_ADDR source, IN_ADDR destination, DWORD timeout) {
    struct {
        ICMP_ECHO_REPLY reply{};
        char extra[32]{};
    } response;
    char payload[] = "LinkSteady";
    const auto replies = IcmpSendEcho2Ex(handle, nullptr, nullptr, nullptr, source.s_addr, destination.s_addr,
        payload, static_cast<WORD>(sizeof(payload) - 1), nullptr, &response, sizeof(response), timeout);
    const auto status = replies ? response.reply.Status : GetLastError();
    return {status, response.reply.RoundTripTime, replies || status == IP_REQ_TIMED_OUT,
            replies && status == IP_SUCCESS && response.reply.Address == destination.s_addr};
}

GatewayCheck ProbeGateway(RouteChoice choice, const MIB_IF_ROW2& adapter, IN_ADDR nextHop, DWORD& elapsed) {
    if (choice == RouteChoice::None) return GatewayCheck::NoRoute;
    if (choice == RouteChoice::Ambiguous) return GatewayCheck::Ambiguous;
    if (choice != RouteChoice::Found) return GatewayCheck::Unavailable;
    if (!nextHop.s_addr) return GatewayCheck::OnLink;

    SOCKADDR_INET target{}, source{};
    target.si_family = AF_INET;
    target.Ipv4.sin_addr = nextHop;
    if (!ResolveSourceAddress(AF_INET, adapter, target, source)) return GatewayCheck::Unavailable;
    const HANDLE channel = IcmpCreateFile();
    if (channel == INVALID_HANDLE_VALUE) return GatewayCheck::Unavailable;
    const auto echo = PingIpv4(channel, source.Ipv4.sin_addr, nextHop, 750);
    IcmpCloseHandle(channel);
    if (echo.replied) {
        elapsed = echo.milliseconds;
        return GatewayCheck::Reply;
    }
    if (echo.issued || echo.status == IP_DEST_HOST_UNREACHABLE || echo.status == IP_DEST_NET_UNREACHABLE)
        return GatewayCheck::NoReply;
    return GatewayCheck::Unavailable;
}

int CheckName() {
    const HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!done) return static_cast<int>(GetLastError());
    WSADATA sockets{};
    if (const int error = WSAStartup(MAKEWORD(2, 2), &sockets)) {
        CloseHandle(done);
        return error;
    }
    ADDRINFOEXW hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    ADDRINFOEXW* addresses = nullptr;
    timeval timeout{2, 0};
    OVERLAPPED operation{};
    operation.hEvent = done;
    int error = GetAddrInfoExW(kConnectionCheckHost, nullptr, NS_DNS, nullptr,
        &hints, &addresses, &timeout, &operation, nullptr, nullptr);
    if (error == WSA_IO_PENDING) {
        // Winsock completes the overlapped request when its resolver deadline expires.
        WaitForSingleObject(done, INFINITE);
        error = GetAddrInfoExOverlappedResult(&operation);
    }
    const bool resolved = addresses != nullptr;
    if (addresses) FreeAddrInfoExW(addresses);
    WSACleanup();
    CloseHandle(done);
    return error ? error : resolved ? 0 : WSANO_DATA;
}

DWORD CheckHttps(DWORD& status) {
    const HttpHandle session(WinHttpOpen(L"LinkSteady", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.Get() || !WinHttpSetTimeouts(session.Get(), 2000, 2000, 2000, 2500)) return GetLastError();
    DWORD retries = 2;
    if (!WinHttpSetOption(session.Get(), WINHTTP_OPTION_CONNECT_RETRIES, &retries, sizeof(retries)))
        return GetLastError();
    const HttpHandle connection(WinHttpConnect(session.Get(), kConnectionCheckHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection.Get()) return GetLastError();
    const HttpHandle request(WinHttpOpenRequest(connection.Get(), L"HEAD", L"/", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.Get() || !DisableHttpFeatures(request.Get()) ||
        !WinHttpSendRequest(request.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.Get(), nullptr)) return GetLastError();
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) return GetLastError();
    return ERROR_SUCCESS;
}

std::wstring ReadWifiName(const GUID& adapter) {
    using namespace winrt::Windows::Networking::Connectivity;
    const struct Apartment {
        HRESULT result;
        Apartment() : result(RoInitialize(RO_INIT_SINGLETHREADED)) {
            if (result == RPC_E_CHANGED_MODE) result = RoInitialize(RO_INIT_MULTITHREADED);
        }
        ~Apartment() { if (SUCCEEDED(result)) RoUninitialize(); }
    } apartment;
    if (FAILED(apartment.result)) return {};
    const auto readConnectedName = [&adapter](const ConnectionProfile& profile) -> winrt::hstring {
        if (!profile || !profile.IsWlanConnectionProfile() ||
            profile.GetNetworkConnectivityLevel() == NetworkConnectivityLevel::None) return {};
        const auto networkAdapter = profile.NetworkAdapter();
        if (!networkAdapter || networkAdapter.NetworkAdapterId() != winrt::guid{adapter}) return {};
        const auto wlan = profile.WlanConnectionProfileDetails();
        return wlan ? wlan.GetConnectedSsid() : winrt::hstring{};
    };
    try {
        auto name = readConnectedName(NetworkInformation::GetInternetConnectionProfile());
        if (!name.empty()) return {name.data(), name.size()};
        for (const auto& profile : NetworkInformation::GetConnectionProfiles()) {
            auto candidate = readConnectedName(profile);
            if (candidate.empty()) continue;
            if (!name.empty() && name != candidate) return {};
            name = std::move(candidate);
        }
        return name.empty() ? std::wstring{} : std::wstring{name.data(), name.size()};
    } catch (const winrt::hresult_error&) {
        return {};
    }
}

std::wstring DescribeRoute(const wchar_t* family, const RouteSummary& route) {
    std::wstring text = std::wstring(family) + L" Default Route: ";
    switch (route.choice) {
    case DefaultRoute::Unavailable: return text + L"Unavailable";
    case DefaultRoute::None: return text + L"No Active Route";
    case DefaultRoute::Ambiguous: return text + L"Multiple Equal-Cost Routes";
    case DefaultRoute::Found: break;
    }
    switch (route.medium) {
    case LinkMedium::WiFi: text += L"Wi-Fi"; break;
    case LinkMedium::Ethernet: text += L"Ethernet"; break;
    case LinkMedium::Virtual: return text + L"Virtual or Tunnel Adapter";
    case LinkMedium::Other: text += L"Other Adapter"; break;
    }
    return text + L" (" + Rate(route.receiveLink) + L" Down / " + Rate(route.transmitLink) + L" Up)";
}

std::wstring DescribeProbes(const ConnectionCheck& check) {
    std::wstring text = L"IPv4 Gateway: ";
    switch (check.gateway) {
    case GatewayCheck::Reply: text += L"Replied (" + std::to_wstring(check.gatewayMs) + L" ms)"; break;
    case GatewayCheck::NoReply: text += L"No Echo Reply (Ping May Be Blocked)"; break;
    case GatewayCheck::NoRoute: text += L"Skipped (No IPv4 Default Route)"; break;
    case GatewayCheck::Ambiguous: text += L"Skipped (Multiple Equal-Cost Routes)"; break;
    case GatewayCheck::OnLink: text += L"Skipped (On-Link Route)"; break;
    case GatewayCheck::Unavailable: text += L"Unavailable"; break;
    }
    text += std::wstring(L"\r\nName Resolution (") + kConnectionCheckHost + L"): ";
    text += check.nameError ? L"Failed (" + std::to_wstring(check.nameError) + L")" : L"Resolved";
    text += L"\r\nDirect HTTPS: ";
    text += check.httpStatus ? L"Reached Host (HTTP " + std::to_wstring(check.httpStatus) + L")"
        : L"No HTTP Response (" + std::to_wstring(check.httpsError) + L")";
    return text;
}

std::wstring DisplayWifiName(const std::wstring& name) {
    if (name.empty()) return L"Unavailable";
    std::wstring text;
    for (const auto ch : name) {
        if (ch < 0x20 || (ch >= 0x7f && ch <= 0x9f) || ch == 0x061c || ch == 0x200e || ch == 0x200f ||
            (ch >= 0x2028 && ch <= 0x202e) || (ch >= 0x2066 && ch <= 0x2069)) {
            wchar_t escaped[7]{};
            swprintf_s(escaped, L"\\u%04X", static_cast<unsigned int>(ch));
            text += escaped;
        } else text += ch;
    }
    return text;
}
}

ConnectionCheck ReadConnectionCheck() {
    MIB_IF_ROW2 ipv4{}, ipv6{};
    IN_ADDR gateway{};
    const auto v4 = FindDefaultAdapter(AF_INET, ipv4, true, &gateway);
    const auto v6 = FindDefaultAdapter(AF_INET6, ipv6, true);
    ConnectionCheck result{SummarizeRoute(v4, ipv4), SummarizeRoute(v6, ipv6)};
    result.gateway = ProbeGateway(v4, ipv4, gateway, result.gatewayMs);
    result.nameError = CheckName();
    result.httpsError = CheckHttps(result.httpStatus);
    return result;
}

ConnectionDetails ReadConnectionDetails(bool includePersonal) {
    MIB_IF_ROW2 ipv4{}, ipv6{};
    const auto v4 = FindDefaultAdapter(AF_INET, ipv4, true);
    const auto v6 = FindDefaultAdapter(AF_INET6, ipv6, true);
    ConnectionDetails details{SummarizeRoute(v4, ipv4), SummarizeRoute(v6, ipv6), {}, {}, {}};
    if (!includePersonal) return details;
    if (v4 == RouteChoice::Found) details.localIpv4 = ReadLocalIpFor(AF_INET, ipv4);
    if (v6 == RouteChoice::Found) details.localIpv6 = ReadLocalIpFor(AF_INET6, ipv6);
    if (details.ipv4.medium == LinkMedium::WiFi) details.wifiName = ReadWifiName(ipv4.InterfaceGuid);
    else if (details.ipv6.medium == LinkMedium::WiFi) details.wifiName = ReadWifiName(ipv6.InterfaceGuid);
    return details;
}

std::wstring DescribeConnectionCheck(const ConnectionCheck& check) {
    auto text = DescribeRoute(L"IPv4", check.ipv4) + L"\r\n" + DescribeRoute(L"IPv6", check.ipv6) +
        L"\r\n\r\n" + DescribeProbes(check);
    if (!check.httpStatus && check.nameError)
        text += L"\r\n\r\nCheck Windows network settings. If DNS is the issue, try Flush Windows DNS Cache.";
    else if (!check.httpStatus)
        text += L"\r\n\r\nDirect HTTPS may be blocked. Check Windows proxy settings or try the host in your browser.";
    else if (check.gateway == GatewayCheck::NoReply)
        text += L"\r\n\r\nThe website replied. Your gateway may ignore pings.";
    return text;
}

std::wstring DescribeDiagnostics(const ConnectionDetails& current, TcpStatus tcp,
    ConnectionCheckAge age, const ConnectionCheck& check, bool includePersonal) {
    auto text = std::wstring(L"TCP Auto-Tuning (Last Read): ") + DescribeTcp(tcp) + L"\r\n" +
        DescribeRoute(L"IPv4", current.ipv4) + L"\r\n" + DescribeRoute(L"IPv6", current.ipv6);
    if (includePersonal) {
        text += L"\r\nLocal IPv4: " + (current.localIpv4.empty() ? L"Unavailable" : current.localIpv4);
        text += L"\r\nLocal IPv6: " + (current.localIpv6.empty() ? L"Unavailable" : current.localIpv6);
        text += L"\r\nWi-Fi Network Name: " + DisplayWifiName(current.wifiName);
    }
    switch (age) {
    case ConnectionCheckAge::None: return text + L"\r\n\r\nLast Connection Check: Not Run";
    case ConnectionCheckAge::Pending: return text + L"\r\n\r\nConnection Check: In Progress";
    case ConnectionCheckAge::Stale: return text + L"\r\n\r\nLast Connection Check: Stale After a Network Change";
    case ConnectionCheckAge::Unverified:
        return text + L"\r\n\r\nLast Connection Check: Network Change Tracking Unavailable\r\n" + DescribeProbes(check);
    case ConnectionCheckAge::Current: return text + L"\r\n\r\nLast Connection Check\r\n" + DescribeProbes(check);
    }
    return text;
}

namespace {
constexpr bool ValidRssi(LONG rssi) { return rssi >= -127 && rssi < 0; }

const wchar_t* WifiBand(ULONG mhz) {
    if (mhz >= 2400 && mhz <= 2500) return L"2.4 GHz";
    if (mhz >= 4900 && mhz < 5925) return L"5 GHz";
    if (mhz >= 5925 && mhz <= 7125) return L"6 GHz";
    if (mhz >= 57000 && mhz <= 71000) return L"60 GHz";
    return nullptr;
}

void ReadWifiRadio(const GUID& adapter, WifiDetails& details) {
    DWORD version = 0;
    HANDLE handle = nullptr;
    if (WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS) return;
    struct CloseWlan {
        HANDLE handle;
        ~CloseWlan() { WlanCloseHandle(handle, nullptr); }
    } close{handle};

    const auto query = [&](WLAN_INTF_OPCODE opcode, DWORD& size) {
        void* data = nullptr;
        const auto status = WlanQueryInterface(handle, &adapter, opcode, nullptr, &size, &data, nullptr);
        if (status != ERROR_SUCCESS) size = 0;
        return std::unique_ptr<void, decltype(&WlanFreeMemory)>(data, WlanFreeMemory);
    };
    DWORD size = 0;
    auto channel = query(wlan_intf_opcode_channel_number, size);
    if (channel && size >= sizeof(ULONG)) {
        const auto reported = *static_cast<const ULONG*>(channel.get());
        if (reported <= 255) details.channel = reported;
    }

    auto quality = query(wlan_intf_opcode_realtime_connection_quality, size);
    constexpr size_t header = offsetof(WLAN_REALTIME_CONNECTION_QUALITY, linksInfo);
    if (quality && size >= header) {
        const auto& info = *static_cast<const WLAN_REALTIME_CONNECTION_QUALITY*>(quality.get());
        if (info.ulLinkQuality <= 100) details.quality = static_cast<int>(info.ulLinkQuality);
        details.multilink = info.bIsMLOConnection || info.ulNumLinks > 1;
        const auto available = (size - header) / sizeof(WLAN_REALTIME_CONNECTION_QUALITY_LINK_INFO);
        if (info.ulNumLinks <= available && info.ulNumLinks <= 16) {
            const auto* links = static_cast<const unsigned char*>(quality.get()) + header;
            for (ULONG i = 0; i < info.ulNumLinks; ++i) {
                WLAN_REALTIME_CONNECTION_QUALITY_LINK_INFO link{};
                std::memcpy(&link, links + i * sizeof(link), sizeof(link));
                if (!ValidRssi(link.lRssi) || (details.rssi && link.lRssi <= details.rssi)) continue;
                details.rssi = link.lRssi;
                // Windows headers name this MHz while the API documentation also describes kHz.
                const auto frequency = link.ulChannelCenterFrequencyMhz;
                details.frequencyMhz = WifiBand(frequency) ? frequency :
                    frequency % 1000 == 0 && WifiBand(frequency / 1000) ? frequency / 1000 : 0;
            }
        }
    }
    if (!details.rssi) {
        auto signal = query(wlan_intf_opcode_rssi, size);
        if (signal && size >= sizeof(LONG)) {
            const auto reported = *static_cast<const LONG*>(signal.get());
            if (ValidRssi(reported)) details.rssi = reported;
        }
    }
}

LatencySample PingSeries(const MIB_IF_ROW2& adapter, IN_ADDR address, bool publicHost) {
    SOCKADDR_INET target{}, source{};
    target.si_family = AF_INET;
    target.Ipv4.sin_addr = address;
    LatencySample sample;
    const auto matchesPublicRoute = [&] {
        if (!publicHost) return true;
        // Keep public probes on the adapter Windows normally selects for this exact address.
        DWORD index = 0;
        const auto status = GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&target), &index);
        if (status == NO_ERROR && index == adapter.InterfaceIndex) return true;
        sample = {};
        sample.localError = status;
        sample.status = status == NO_ERROR ? LatencyStatus::OtherRoute : LatencyStatus::Unavailable;
        return false;
    };
    if (!matchesPublicRoute()) return sample;
    if (!ResolveSourceAddress(AF_INET, adapter, target, source)) return sample;
    const HANDLE handle = IcmpCreateFile();
    if (handle == INVALID_HANDLE_VALUE) {
        sample.localError = GetLastError();
        return sample;
    }
    sample.status = LatencyStatus::Sampled;
    for (unsigned i = 0; i < kLatencySamples; ++i) {
        if (!matchesPublicRoute()) break;
        const auto echo = PingIpv4(handle, source.Ipv4.sin_addr, address, 600);
        if (!echo.issued) {
            sample.localError = echo.status ? echo.status : ERROR_GEN_FAILURE;
            break;
        }
        ++sample.issued;
        if (echo.replied) sample.times[sample.received++] = echo.milliseconds;
        if (i + 1 < kLatencySamples) Sleep(100);
    }
    IcmpCloseHandle(handle);
    return sample;
}

std::wstring DescribeLatencyTarget(LatencySample sample) {
    switch (sample.status) {
    case LatencyStatus::NoRoute: return L"Skipped (No IPv4 Default Route)";
    case LatencyStatus::Ambiguous: return L"Skipped (Multiple Equal-Cost IPv4 Routes)";
    case LatencyStatus::OnLink: return L"Skipped (No Separate Gateway)";
    case LatencyStatus::OtherRoute: return L"Skipped (Windows Selected a Different Adapter for This Address)";
    case LatencyStatus::Unavailable:
        return !sample.localError ? L"Unavailable" : L"Unavailable (Windows Error " +
            std::to_wstring(sample.localError) + L")";
    case LatencyStatus::Sampled: break;
    }
    if (!sample.issued) return L"No Echo Requests Issued (Windows Error " +
        std::to_wstring(sample.localError) + L")";
    std::wstring text;
    if (sample.received) {
        std::sort(sample.times.begin(), sample.times.begin() + sample.received);
        const double median = (static_cast<double>(sample.times[(sample.received - 1) / 2]) +
            sample.times[sample.received / 2]) / 2.0;
        wchar_t milliseconds[48]{};
        swprintf_s(milliseconds, L"Median %.1f ms", median);
        text = std::wstring(milliseconds) + L" | Range " + std::to_wstring(sample.times.front()) +
            L"-" + std::to_wstring(sample.times[sample.received - 1]) + L" ms\r\n";
    } else {
        text = L"No Echo Replies\r\n";
    }
    text += std::to_wstring(sample.issued - sample.received) + L"/" + std::to_wstring(sample.issued) +
        L" Probes Without Reply";
    if (sample.localError) text += L" | Stopped Early (Windows Error " + std::to_wstring(sample.localError) + L")";
    return text;
}
}

WifiDetails ReadWifiDetails() {
    for (const auto family : {AF_INET, AF_INET6}) {
        MIB_IF_ROW2 adapter{};
        const auto addressFamily = static_cast<ADDRESS_FAMILY>(family);
        if (FindDefaultAdapter(addressFamily, adapter, true) != RouteChoice::Found ||
            adapter.Type != IF_TYPE_IEEE80211 || !adapter.InterfaceAndOperStatusFlags.HardwareInterface) continue;
        WifiDetails details;
        details.family = addressFamily;
        details.receiveLink = adapter.ReceiveLinkSpeed;
        details.transmitLink = adapter.TransmitLinkSpeed;
        ReadWifiRadio(adapter.InterfaceGuid, details);
        return details;
    }
    return {};
}

std::wstring DescribeWifiDetails(const WifiDetails& details) {
    if (details.family == AF_UNSPEC) return L"No active Wi-Fi adapter was identified for an unambiguous default route.";
    const auto band = WifiBand(details.frequencyMhz);
    std::wstring text = details.family == AF_INET ? L"Wi-Fi (IPv4 Default Route)" : L"Wi-Fi (IPv6 Default Route)";
    text += details.multilink && details.frequencyMhz ? L"\r\nStrongest Link Signal: " : L"\r\nSignal: ";
    if (details.rssi) text += std::to_wstring(details.rssi) + L" dBm";
    else if (details.quality >= 0) text += std::to_wstring(details.quality) + L"% Quality";
    else text += L"Unavailable";
    text += details.multilink ? L"\r\nStrongest Link Band: " : L"\r\nBand: ";
    text += band ? std::wstring(band) + L" (" + std::to_wstring(details.frequencyMhz) + L" MHz)" : L"Unavailable";
    text += L"\r\nAdapter-Reported Channel: ";
    text += details.channel ? std::to_wstring(details.channel) : L"Unavailable";
    return text + L"\r\nNegotiated Link: " + Rate(details.receiveLink) + L" Down / " +
        Rate(details.transmitLink) + L" Up";
}

LatencyCheck ReadLatency() {
    MIB_IF_ROW2 adapter{};
    IN_ADDR gateway{}, external{};
    const auto choice = FindDefaultAdapter(AF_INET, adapter, true, &gateway);
    LatencyCheck check;
    if (choice != RouteChoice::Found) {
        check.gateway.status = choice == RouteChoice::None ? LatencyStatus::NoRoute :
            choice == RouteChoice::Ambiguous ? LatencyStatus::Ambiguous : LatencyStatus::Unavailable;
    } else if (gateway.s_addr) check.gateway = PingSeries(adapter, gateway, false);
    else check.gateway.status = LatencyStatus::OnLink;
    SOCKADDR_INET destination{};
    destination.si_family = AF_INET;
    if (InetPtonW(AF_INET, kLatencyAddress, &external) == 1) {
        destination.Ipv4.sin_addr = external;
        DWORD index = 0;
        const auto routeError = GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&destination), &index);
        if (routeError == NO_ERROR) {
            MIB_IF_ROW2 selected{};
            selected.InterfaceIndex = index;
            const auto adapterError = GetIfEntry2(&selected);
            if (adapterError == NO_ERROR && selected.OperStatus == IfOperStatusUp)
                check.publicHost = PingSeries(selected, external, true);
            else check.publicHost.localError = adapterError ? adapterError : ERROR_NETWORK_UNREACHABLE;
        } else {
            check.publicHost.localError = routeError;
        }
    }
    return check;
}

std::wstring DescribeLatency(const LatencyCheck& check) {
    return L"Windows Default IPv4 Gateway\r\n" + DescribeLatencyTarget(check.gateway) + L"\r\n\r\nCloudflare (" +
        kLatencyAddress + L")\r\n" + DescribeLatencyTarget(check.publicHost) +
        L"\r\n\r\nThe public check follows Windows' selected path for this address, including a VPN path where selected. "
        L"Other apps may follow provider-specific rules. Networks can filter or deprioritize echo requests.";
}

namespace {
unsigned long long FindUniqueDhcpRoute() {
    PMIB_IPFORWARD_TABLE2 routes = nullptr;
    if (GetIpForwardTable2(AF_INET, &routes) != NO_ERROR || !routes) return 0;
    const std::unique_ptr<MIB_IPFORWARD_TABLE2, decltype(&FreeMibTable)> table(routes, FreeMibTable);
    unsigned long long selected = 0;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& route = table->Table[i];
        if (route.DestinationPrefix.PrefixLength) continue;
        MIB_IPINTERFACE_ROW ip{};
        InitializeIpInterfaceEntry(&ip);
        ip.Family = AF_INET;
        ip.InterfaceLuid = route.InterfaceLuid;
        if (GetIpInterfaceEntry(&ip) != NO_ERROR) return 0;
        if (!ip.Connected) continue;
        if (!route.InterfaceLuid.Value || (selected && selected != route.InterfaceLuid.Value)) return 0;
        selected = route.InterfaceLuid.Value;
    }
    return selected;
}

// IP Helper returns the required byte count if the adapter list changes.
constexpr ULONG kMaxAdapterBytes = 1024 * 1024;
bool ReadAdapterRows(std::vector<std::byte>& buffer) {
    ULONG size = 15 * 1024;
    for (int attempt = 0; attempt < 3 && size && size <= kMaxAdapterBytes; ++attempt) {
        buffer.resize(size);
        const DWORD result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()), &size);
        if (result == NO_ERROR) return true;
        if (result != ERROR_BUFFER_OVERFLOW) break;
    }
    return false;
}
}

DhcpTarget ReadDhcpTarget() {
    const auto target = FindUniqueDhcpRoute();
    if (!target) return {};
    MIB_IF_ROW2 row{};
    row.InterfaceLuid.Value = target;
    if (GetIfEntry2(&row) != NO_ERROR || row.OperStatus != IfOperStatusUp ||
        row.MediaConnectState != MediaConnectStateConnected ||
        !row.InterfaceAndOperStatusFlags.HardwareInterface || !row.Alias[0] ||
        (row.Type != IF_TYPE_ETHERNET_CSMACD && row.Type != IF_TYPE_IEEE80211)) return {};

    std::vector<std::byte> buffer;
    if (!ReadAdapterRows(buffer)) return {};
    for (auto* adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()); adapter; adapter = adapter->Next) {
        if (adapter->Luid.Value != target || adapter->IfIndex != row.InterfaceIndex || !adapter->Dhcpv4Enabled) continue;
        for (auto* address = adapter->FirstUnicastAddress; address; address = address->Next) {
            if (address->Address.lpSockaddr && address->Address.lpSockaddr->sa_family == AF_INET &&
                address->PrefixOrigin == IpPrefixOriginDhcp && address->DadState == IpDadStatePreferred)
                return {target, row.Alias};
        }
    }
    return {};
}

DhcpRenewalResult RenewDhcpLease(unsigned long long confirmedLuid) {
    if (!confirmedLuid) return {};
    NET_LUID luid{};
    luid.Value = confirmedLuid;
    NET_IFINDEX index = 0;
    if (ConvertInterfaceLuidToIndex(&luid, &index) != NO_ERROR || !index) return {};
    ULONG size = 0;
    if (GetInterfaceInfo(nullptr, &size) != ERROR_INSUFFICIENT_BUFFER || !size || size > kMaxAdapterBytes)
        return {};
    std::vector<std::byte> buffer(size);
    auto* info = reinterpret_cast<PIP_INTERFACE_INFO>(buffer.data());
    if (GetInterfaceInfo(info, &size) != NO_ERROR || size > buffer.size() ||
        size < offsetof(IP_INTERFACE_INFO, Adapter) || info->NumAdapters < 1 ||
        static_cast<size_t>(info->NumAdapters) >
            (size - offsetof(IP_INTERFACE_INFO, Adapter)) / sizeof(IP_ADAPTER_INDEX_MAP)) return {};
    for (LONG i = 0; i < info->NumAdapters; ++i) {
        auto& map = info->Adapter[i];
        if (map.Index != index) continue;
        GUID expected{}, mapped{};
        const auto nameLength = wcsnlen_s(map.Name, std::size(map.Name));
        if (nameLength < 38 || nameLength == std::size(map.Name) ||
            FAILED(CLSIDFromString(map.Name + nameLength - 38, &mapped)) ||
            ConvertInterfaceLuidToGuid(&luid, &expected) != NO_ERROR || !IsEqualGUID(mapped, expected))
            return {};
        NET_LUID current{};
        if (ReadDhcpTarget().luid != confirmedLuid || ConvertInterfaceIndexToLuid(index, &current) != NO_ERROR ||
            current.Value != confirmedLuid) return {};
        return {true, IpRenewAddress(&map)};
    }
    return {};
}
