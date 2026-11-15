#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>
#include <string_view>

struct TcpStatus {
    int local = -1;
    int policy = -1;
    int effective = -1;
    constexpr bool available() const noexcept { return local >= 0; }
    constexpr bool repairable() const noexcept { return local == 0 && policy == 254 && effective == 0; }
};
TcpStatus ReadTcpStatus();
std::wstring DescribeTcp(TcpStatus status);
std::wstring DescribeLink(ADDRESS_FAMILY family);
std::wstring ReadLocalIp();
std::wstring ReadPublicIp();
std::wstring ParsePublicIpResponse(std::string_view body);

inline constexpr wchar_t kConnectionCheckHost[] = L"www.microsoft.com";
enum class DefaultRoute { Unavailable, None, Ambiguous, Found };
enum class LinkMedium { Other, Ethernet, WiFi, Virtual };
struct RouteSummary {
    DefaultRoute choice = DefaultRoute::Unavailable;
    LinkMedium medium = LinkMedium::Other;
    ULONG64 receiveLink = 0, transmitLink = 0;
};
enum class GatewayCheck { Unavailable, NoRoute, Ambiguous, OnLink, Reply, NoReply };
struct ConnectionCheck {
    RouteSummary ipv4, ipv6;
    GatewayCheck gateway = GatewayCheck::Unavailable;
    DWORD gatewayMs = 0;
    int nameError = 0;
    DWORD httpStatus = 0, httpsError = 0;
};
struct ConnectionDetails {
    RouteSummary ipv4, ipv6;
    std::wstring localIpv4, localIpv6, wifiName;
};
enum class ConnectionCheckAge { None, Pending, Current, Stale, Unverified };
ConnectionCheck ReadConnectionCheck();
ConnectionDetails ReadConnectionDetails(bool includePersonal);
std::wstring DescribeConnectionCheck(const ConnectionCheck& check);
std::wstring DescribeDiagnostics(const ConnectionDetails& current, TcpStatus tcp,
    ConnectionCheckAge age, const ConnectionCheck& check, bool includePersonal);

struct TrafficReading {
    ADDRESS_FAMILY family = AF_UNSPEC;
    ULONG64 luid = 0;
    GUID guid{};
    std::wstring alias;
    ULONG64 tickMs = 0;
    ULONG64 receivedBytes = 0;
    ULONG64 sentBytes = 0;
    ULONG64 receiveLink = 0;
    ULONG64 transmitLink = 0;
    bool physical = false;
};
constexpr UINT kTrafficSampleMs = 5000;
TrafficReading ReadTraffic();
std::wstring DescribeTraffic(const TrafficReading& start, const TrafficReading& end);

struct DhcpTarget {
    unsigned long long luid = 0;
    std::wstring alias;
};
DhcpTarget ReadDhcpTarget();
struct DhcpRenewalResult {
    bool requested = false;
    DWORD error = ERROR_NOT_FOUND;
};
DhcpRenewalResult RenewDhcpLease(unsigned long long confirmedLuid);
