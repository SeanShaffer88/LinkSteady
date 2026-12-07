#include "../src/network.h"
#include <cstdio>

namespace {
bool Contains(const std::wstring& text, const wchar_t* value) {
    return text.find(value) != std::wstring::npos;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring_view(argv[1]) == L"--live") {
        const auto start = GetTickCount64();
        const auto check = ReadConnectionCheck();
        const auto elapsed = GetTickCount64() - start;
        std::wprintf(L"%ls\nElapsed: %llu ms\n", DescribeConnectionCheck(check).c_str(), elapsed);
        return !check.nameError && check.httpStatus ? 0 : 1;
    }
    if (argc != 1) return 64;
    const ConnectionDetails sample{{DefaultRoute::Found, LinkMedium::WiFi, 1200000000, 600000000},
                                   {DefaultRoute::None}, L"192.0.2.19", L"2001:db8::4",
                                   L"Private\r\nInjected\u202E"};
    ConnectionCheck check{sample.ipv4, sample.ipv6, GatewayCheck::NoReply, 0, 0, 403, 0};
    const auto report = DescribeConnectionCheck(check);
    if (!Contains(report, L"Ping May Be Blocked") || !Contains(report, L"HTTP 403") ||
        !Contains(report, L"Wi-Fi") || !Contains(report, L"1.2 Gbps")) return 1;
    const auto redacted = DescribeDiagnostics(sample, {3, 254, 0}, ConnectionCheckAge::Current, check, false);
    if (Contains(redacted, L"192.0.2.19") || Contains(redacted, L"2001:db8::4") ||
        Contains(redacted, L"Private") || !Contains(redacted, L"Normal") || !Contains(redacted, L"HTTP 403")) return 2;
    const auto personal = DescribeDiagnostics(sample, {}, ConnectionCheckAge::Stale, check, true);
    if (!Contains(personal, L"192.0.2.19") || !Contains(personal, L"2001:db8::4") ||
        !Contains(personal, L"Private\\u000D\\u000AInjected\\u202E") ||
        !Contains(personal, L"Stale") || Contains(personal, L"HTTP 403") ||
        Contains(personal, L"\r\nInjected")) return 3;
    const auto pending = DescribeDiagnostics(sample, {}, ConnectionCheckAge::Pending, check, false);
    const auto empty = DescribeDiagnostics(sample, {}, ConnectionCheckAge::None, check, false);
    if (!Contains(pending, L"In Progress") || !Contains(empty, L"Not Run") ||
        Contains(pending, L"HTTP 403") || Contains(empty, L"HTTP 403")) return 4;
    check.gateway = GatewayCheck::Ambiguous;
    check.nameError = 11001;
    check.httpStatus = 0;
    check.httpsError = 12002;
    const auto failed = DescribeConnectionCheck(check);
    if (!Contains(failed, L"Multiple Equal-Cost Routes") || !Contains(failed, L"11001") ||
        !Contains(failed, L"12002") || !Contains(failed, L"automatic repairs")) return 5;
    check.gateway = GatewayCheck::NoRoute;
    const auto ipv6 = DescribeConnectionCheck(check);
    if (!Contains(ipv6, L"Skipped (No IPv4 Default Route)")) return 6;
    std::puts("Diagnostics result and redaction fixture passed.");
    return 0;
}
