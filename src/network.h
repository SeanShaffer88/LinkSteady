#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>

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
