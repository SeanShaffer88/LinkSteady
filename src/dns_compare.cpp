#include "dns_compare.h"
#include <winsock2.h>
#include <windows.h>
#include <windns.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <new>
#include <optional>

namespace {
using Clock = std::chrono::steady_clock;
constexpr DWORD kQueryTimeoutMs = 1200;
constexpr std::array kPublicNames{L"www.microsoft.com.", L"www.cloudflare.com.", L"www.iana.org."};

struct Query {
    HANDLE complete = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DNS_QUERY_REQUEST request{};
    DNS_QUERY_RESULT result{};
    DNS_QUERY_CANCEL cancel{};
    DNS_ADDR_ARRAY servers{};
    Clock::time_point completedAt{};
    std::atomic<unsigned> references{1};

    ~Query() {
        if (result.pQueryRecords) DnsRecordListFree(result.pQueryRecords, DnsFreeRecordList);
        if (complete) CloseHandle(complete);
    }
    void Release() {
        if (references.fetch_sub(1) == 1) delete this;
    }
};

void WINAPI FinishQuery(void* context, DNS_QUERY_RESULT*) {
    const auto query = static_cast<Query*>(context);
    query->completedAt = Clock::now();
    SetEvent(query->complete);
    query->Release();
}

std::optional<ULONGLONG> Resolve(const wchar_t* name, bool compareCloudflare) {
    const auto release = [](Query* query) { query->Release(); };
    const std::unique_ptr<Query, decltype(release)> query(new (std::nothrow) Query, release);
    if (!query || !query->complete) return std::nullopt;
    query->request.Version = DNS_QUERY_REQUEST_VERSION1;
    query->request.QueryName = name;
    query->request.QueryType = DNS_TYPE_A;
    query->request.QueryOptions = DNS_QUERY_BYPASS_CACHE | DNS_QUERY_NO_HOSTS_FILE | DNS_QUERY_NO_MULTICAST;
    query->request.pQueryCompletionCallback = FinishQuery;
    query->request.pQueryContext = query.get();
    query->result.Version = DNS_QUERY_RESULTS_VERSION1;
    if (compareCloudflare) {
        SOCKADDR_IN endpoint{};
        endpoint.sin_family = AF_INET;
        endpoint.sin_addr.s_addr = htonl(0x01010101UL);
        query->servers.MaxCount = 1;
        query->servers.AddrCount = 1;
        query->servers.Family = AF_INET;
        static_assert(sizeof(endpoint) <= sizeof(query->servers.AddrArray[0].MaxSa));
        std::memcpy(query->servers.AddrArray[0].MaxSa, &endpoint, sizeof(endpoint));
        query->request.pDnsServerList = &query->servers;
    }

    // The worker and callback each own a reference until their last use of the query.
    query->references.fetch_add(1);
    const auto started = Clock::now();
    const auto status = DnsQueryEx(&query->request, &query->result, &query->cancel);
    if (status == DNS_REQUEST_PENDING) {
        if (WaitForSingleObject(query->complete, kQueryTimeoutMs) != WAIT_OBJECT_0) {
            DnsCancelQuery(&query->cancel);
            return std::nullopt;
        }
    } else {
        query->Release();  // Synchronous completion does not invoke the callback.
        if (status != ERROR_SUCCESS) return std::nullopt;
        query->completedAt = Clock::now();
    }
    if (query->result.QueryStatus != ERROR_SUCCESS) return std::nullopt;
    for (auto record = query->result.pQueryRecords; record; record = record->pNext) {
        if (record->wType == DNS_TYPE_A && record->Flags.S.Section == DNSREC_ANSWER) {
            const auto elapsed = query->completedAt - started;
            return static_cast<ULONGLONG>(std::chrono::round<std::chrono::milliseconds>(elapsed).count());
        }
    }
    return std::nullopt;
}

struct Samples {
    std::array<ULONGLONG, kPublicNames.size()> milliseconds{};
    size_t resolved = 0;

    void Add(std::optional<ULONGLONG> time) {
        if (time) milliseconds[resolved++] = *time;
    }

    std::wstring Format(const wchar_t* label) {
        auto output = std::wstring(label) + L"\r\n" + std::to_wstring(resolved) + L"/" +
            std::to_wstring(kPublicNames.size()) + L" resolved";
        if (!resolved) return output + L".";
        std::sort(milliseconds.begin(), milliseconds.begin() + resolved);
        const auto middle = milliseconds[(resolved - 1) / 2] + milliseconds[resolved / 2];
        return output + L", median " + std::to_wstring(middle / 2) + (middle % 2 ? L".5 ms." : L" ms.");
    }
};
}

std::wstring CompareDnsResponseTimes() {
    Samples configured, cloudflare;
    for (size_t index = 0; index < kPublicNames.size(); ++index) {
        const auto name = kPublicNames[index];
        // Alternate order so the same resolver does not always query first.
        if (index % 2) cloudflare.Add(Resolve(name, true));
        configured.Add(Resolve(name, false));
        if (!(index % 2)) cloudflare.Add(Resolve(name, true));
    }
    return configured.Format(L"Windows-Configured Resolver") + L"\r\n\r\n" +
        cloudflare.Format(L"Cloudflare (1.1.1.1)") +
        L"\r\n\r\nThese timings reflect this small sample. DNS settings were not changed.";
}
