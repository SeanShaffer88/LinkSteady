#include "network.h"
#include <iphlpapi.h>
#include <winhttp.h>
#include <wbemidl.h>
#include <wrl/client.h>
#include <cstdint>
#include <limits>
#include <cstddef>
#include <memory>
#include <iterator>
#include <string_view>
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
enum class RouteChoice { Unavailable, None, Ambiguous, Found };

RouteChoice FindDefaultAdapter(ADDRESS_FAMILY family, MIB_IF_ROW2& best, bool requireComplete = false) {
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
        } else if (combined == metric && adapter.InterfaceLuid.Value != best.InterfaceLuid.Value) {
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

std::wstring ReadLocalIpFor(ADDRESS_FAMILY family) {
    MIB_IF_ROW2 adapter{};
    if (FindDefaultAdapter(family, adapter) != RouteChoice::Found) return {};
    auto luid = adapter.InterfaceLuid;
    SOCKADDR_INET destination{}, source{};
    destination.si_family = family;
    // Documentation addresses are route-table inputs only. This sends no traffic.
    const auto parsed = family == AF_INET
        ? InetPtonW(AF_INET, L"192.0.2.1", &destination.Ipv4.sin_addr)
        : InetPtonW(AF_INET6, L"2001:db8::1", &destination.Ipv6.sin6_addr);
    MIB_IPFORWARD_ROW2 route{};
    if (parsed != 1 || GetBestRoute2(&luid, 0, nullptr, &destination, 0, &route, &source) != NO_ERROR ||
        route.InterfaceLuid.Value != luid.Value || !IsUsableIp(source)) return {};

    MIB_UNICASTIPADDRESS_ROW unicast{};
    InitializeUnicastIpAddressEntry(&unicast);
    unicast.InterfaceLuid = luid;
    unicast.Address = source;
    if (GetUnicastIpAddressEntry(&unicast) != NO_ERROR || unicast.SkipAsSource ||
        unicast.DadState != IpDadStatePreferred) return {};
    return FormatAddress(source);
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
    DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(request.Get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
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
