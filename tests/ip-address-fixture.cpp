#include "../src/network.h"

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--local") {
        const auto local = ReadLocalIp();
        if (local.empty()) return 6;
        IN_ADDR ipv4{};
        IN6_ADDR ipv6{};
        return InetPtonW(AF_INET, local.c_str(), &ipv4) == 1 ||
               InetPtonW(AF_INET6, local.c_str(), &ipv6) == 1 ? 0 : 7;
    }
    if (argc != 1) return 8;
    if (ParsePublicIpResponse(" 198.51.100.1\r\n") != L"198.51.100.1") return 1;
    if (ParsePublicIpResponse("\t2001:db8::1\n") != L"2001:db8::1") return 2;
    for (const auto input : {"", "x", "198.51.100.1 198.51.100.2", "127.0.0.1",
                             "169.254.1.1", "::1", "fe80::1", "::ffff:127.0.0.1",
                             "2001:db8::1%2", "198.51.100.1,198.51.100.2", "<html>1.1.1.1</html>"}) {
        if (!ParsePublicIpResponse(input).empty()) return 3;
    }
    constexpr char embeddedNul[] = "198.51.100.1\0extra";
    if (!ParsePublicIpResponse({embeddedNul, sizeof(embeddedNul) - 1}).empty()) return 4;
    if (!ParsePublicIpResponse(std::string(64, ' ') + "198.51.100.1").empty()) return 5;
    return 0;
}
