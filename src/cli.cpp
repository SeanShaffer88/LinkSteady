#include "network.h"
#include "version.h"

#include <iostream>
#include <string_view>

namespace {
const char* RouteChoiceName(DefaultRoute choice) {
    switch (choice) {
    case DefaultRoute::None: return "none";
    case DefaultRoute::Ambiguous: return "ambiguous";
    case DefaultRoute::Found: return "found";
    default: return "unavailable";
    }
}

const char* MediumName(LinkMedium medium) {
    switch (medium) {
    case LinkMedium::Ethernet: return "ethernet";
    case LinkMedium::WiFi: return "wifi";
    case LinkMedium::Virtual: return "virtual";
    default: return "other";
    }
}

void OptionalRate(std::ostream& out, ULONG64 value) {
    if (value == 0 || value == ~ULONG64{0}) out << "null";
    else out << value;
}

void OptionalNumber(std::ostream& out, long value, bool available) {
    if (available) out << value;
    else out << "null";
}

void WriteRoute(std::ostream& out, const RouteSummary& route) {
    out << "{\"state\":\"" << RouteChoiceName(route.choice) << "\",\"medium\":";
    if (route.choice == DefaultRoute::Found) out << '"' << MediumName(route.medium) << '"';
    else out << "null";
    out << ",\"receive_link_bps\":";
    OptionalRate(out, route.receiveLink);
    out << ",\"transmit_link_bps\":";
    OptionalRate(out, route.transmitLink);
    out << '}';
}

void WriteStatus(std::ostream& out) {
    const auto details = ReadConnectionDetails(false);
    const auto tcp = ReadTcpStatus();
    out << "{\"schema_version\":1,\"ipv4\":";
    WriteRoute(out, details.ipv4);
    out << ",\"ipv6\":";
    WriteRoute(out, details.ipv6);
    out << ",\"tcp_auto_tuning\":{\"available\":" << (tcp.available() ? "true" : "false")
        << ",\"local_level\":";
    OptionalNumber(out, tcp.local, tcp.local >= 0);
    out << ",\"policy_level\":";
    OptionalNumber(out, tcp.policy, tcp.policy >= 0 && tcp.policy <= 4);
    out << ",\"policy_effective\":";
    if (tcp.effective == 0) out << "false";
    else if (tcp.effective == 1) out << "true";
    else out << "null";
    out << "}}\n";
}

void WriteWifi(std::ostream& out) {
    const auto wifi = ReadWifiDetails();
    const auto family = wifi.family == AF_INET ? "ipv4" : wifi.family == AF_INET6 ? "ipv6" : nullptr;
    out << "{\"schema_version\":1,\"default_route_family\":";
    if (family) out << '"' << family << '"';
    else out << "null";
    out << ",\"receive_link_bps\":";
    OptionalRate(out, wifi.receiveLink);
    out << ",\"transmit_link_bps\":";
    OptionalRate(out, wifi.transmitLink);
    out << ",\"channel\":";
    OptionalNumber(out, static_cast<long>(wifi.channel), wifi.channel != 0);
    out << ",\"frequency_mhz\":";
    OptionalNumber(out, static_cast<long>(wifi.frequencyMhz), wifi.frequencyMhz != 0);
    out << ",\"rssi_dbm\":";
    OptionalNumber(out, wifi.rssi, wifi.rssi != 0);
    out << ",\"quality_percent\":";
    OptionalNumber(out, wifi.quality, wifi.quality >= 0);
    out << ",\"multilink\":";
    if (family) out << (wifi.multilink ? "true" : "false");
    else out << "null";
    out << "}\n";
}
}

int wmain(int argc, wchar_t** argv) {
    const auto command = argc >= 2 ? std::wstring_view(argv[1]) : L"--help";
    if (argc <= 2 && (command == L"--help" || command == L"-h")) {
        std::cout << "Usage: LinkSteadyCli.exe status|wifi [--json]\n"
                     "       LinkSteadyCli.exe --version\n"
                     "Reads local Windows network status only. No traffic or settings changes.\n";
    } else if (argc == 2 && command == L"--version") {
        std::cout << "LinkSteady " LINKSTEADY_VERSION "\n";
    } else if ((argc == 2 || (argc == 3 && std::wstring_view(argv[2]) == L"--json")) &&
               (command == L"status" || command == L"wifi")) {
        if (command == L"status") WriteStatus(std::cout);
        else WriteWifi(std::cout);
    } else {
        std::cerr << "Unknown command or option. Run LinkSteadyCli.exe --help.\n";
        return 2;
    }
    return std::cout.flush() ? 0 : 1;
}
