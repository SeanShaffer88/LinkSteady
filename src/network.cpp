#include "network.h"
#include <iphlpapi.h>
#include <wbemidl.h>
#include <wrl/client.h>
#include <cstdint>
#include <limits>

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

std::wstring DescribeLink(ADDRESS_FAMILY family) {
    const std::wstring prefix = family == AF_INET ? L"IPv4 local link: " : L"IPv6 local link: ";
    PMIB_IPFORWARD_TABLE2 table = nullptr;
    if (GetIpForwardTable2(family, &table) != NO_ERROR || !table) return prefix + L"unavailable";

    MIB_IF_ROW2 best{};
    uint64_t metric = std::numeric_limits<uint64_t>::max();
    bool ambiguous = false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& route = table->Table[i];
        if (route.DestinationPrefix.PrefixLength) continue;
        MIB_IPINTERFACE_ROW ip{};
        InitializeIpInterfaceEntry(&ip);
        ip.Family = family;
        ip.InterfaceLuid = route.InterfaceLuid;
        if (GetIpInterfaceEntry(&ip) != NO_ERROR || !ip.Connected) continue;
        MIB_IF_ROW2 adapter{};
        adapter.InterfaceLuid = route.InterfaceLuid;
        if (GetIfEntry2(&adapter) != NO_ERROR || adapter.OperStatus != IfOperStatusUp) continue;
        const uint64_t combined = static_cast<uint64_t>(ip.Metric) + route.Metric;
        if (combined < metric) {
            best = adapter;
            metric = combined;
            ambiguous = false;
        } else if (combined == metric && adapter.InterfaceLuid.Value != best.InterfaceLuid.Value) {
            ambiguous = true;
        }
    }
    FreeMibTable(table);
    if (!best.InterfaceLuid.Value) return prefix + L"no active default route";
    if (ambiguous) return prefix + L"multiple equal-cost routes";
    if (!best.InterfaceAndOperStatusFlags.HardwareInterface) return prefix + L"virtual or tunnel route";
    return prefix + Rate(best.ReceiveLinkSpeed) + L" down / " + Rate(best.TransmitLinkSpeed) + L" up";
}
