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
