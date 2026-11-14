#include "../src/network.h"
#include <cstdio>
#include <cwchar>

int wmain(int argc, wchar_t* argv[]) {
    if (argc == 2 && wcscmp(argv[1], L"--live") == 0) {
        const auto start = ReadTraffic();
        if (!start.luid) return 9;
        Sleep(kTrafficSampleMs);
        const auto report = DescribeTraffic(start, ReadTraffic());
        if (report.empty()) return 10;
        std::wprintf(L"%ls\n", report.c_str());
        return 0;
    }
    if (argc != 1) return 11;
    const TrafficReading start{AF_INET, 1, {}, L"Test adapter", 10, 10'500'000'000, 9'100'000'000,
                               1'000'000'000, 1'000'000'000, true};
    auto end = start;
    end.tickMs += kTrafficSampleMs;
    end.receivedBytes += 5'000'000;
    end.sentBytes += 1'250'000;
    const auto report = DescribeTraffic(start, end);
    if (report.find(L"Test adapter (IPv4 route)") == std::wstring::npos ||
        report.find(L"Sample: 5.000 seconds\nReceived: 8 Mbps\nSent: 2 Mbps") == std::wstring::npos ||
        report.find(L"Negotiated link: 1 Gbps down / 1 Gbps up") == std::wstring::npos) return 1;
    auto changed = end;
    changed.luid++;
    if (!DescribeTraffic(start, changed).empty()) return 2;
    changed = end;
    changed.guid.Data1++;
    if (!DescribeTraffic(start, changed).empty()) return 3;
    changed = end;
    changed.receivedBytes = 0;
    if (!DescribeTraffic(start, changed).empty()) return 4;
    changed = end;
    changed.tickMs += kTrafficSampleMs;
    if (!DescribeTraffic(start, changed).empty()) return 5;
    changed = end;
    changed.family = AF_INET6;
    if (!DescribeTraffic(start, changed).empty()) return 6;
    changed = end;
    changed.physical = false;
    if (DescribeTraffic(start, changed).find(L"Negotiated link: virtual or tunnel adapter") ==
        std::wstring::npos) return 7;
    changed = end;
    changed.receiveLink = 0;
    if (DescribeTraffic(start, changed).find(L"Negotiated link: unknown down / 1 Gbps up") ==
        std::wstring::npos) return 8;
    changed = end;
    changed.tickMs += 500;
    changed.receivedBytes += 500'000;
    changed.sentBytes += 125'000;
    if (DescribeTraffic(start, changed).find(L"Sample: 5.500 seconds\nReceived: 8 Mbps\nSent: 2 Mbps") ==
        std::wstring::npos) return 12;
    changed = start;
    changed.tickMs += kTrafficSampleMs;
    if (DescribeTraffic(start, changed).find(L"Received: 0 Mbps\nSent: 0 Mbps") == std::wstring::npos) return 13;
    return 0;
}
