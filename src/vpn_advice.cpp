#include "vpn_advice.h"
#include "network.h"
#include <iphlpapi.h>

namespace {
std::wstring EndpointPath(ADDRESS_FAMILY family, const wchar_t* address, const wchar_t* label) {
    SOCKADDR_INET endpoint{};
    endpoint.si_family = family;
    const auto raw = family == AF_INET ? static_cast<void*>(&endpoint.Ipv4.sin_addr)
        : static_cast<void*>(&endpoint.Ipv6.sin6_addr);
    std::wstring result = std::wstring(label) + L": ";
    if (InetPtonW(family, address, raw) != 1) return result + L"Unavailable";
    DWORD index = 0;
    if (GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&endpoint), &index) != NO_ERROR)
        return result + L"No Route Available";
    MIB_IF_ROW2 adapter{};
    adapter.InterfaceIndex = index;
    if (GetIfEntry2(&adapter) != NO_ERROR || adapter.OperStatus != IfOperStatusUp) return result + L"Unavailable";
    const bool physical = adapter.InterfaceAndOperStatusFlags.HardwareInterface != 0;
    result += physical ? L"Physical Network Adapter" : L"Virtual/Tunnel Adapter (VPN Possible)";
    MIB_IPINTERFACE_ROW ip{};
    InitializeIpInterfaceEntry(&ip);
    ip.Family = family;
    ip.InterfaceLuid = adapter.InterfaceLuid;
    if (GetIpInterfaceEntry(&ip) == NO_ERROR)
        result += L"\r\n  Packet Size Limit (MTU): " + std::to_wstring(ip.NlMtu) +
            L" Bytes | Interface Preference: " + std::to_wstring(ip.Metric);
    return result;
}
}

const wchar_t* VpnProviderGuide(VpnProvider provider) {
    switch (provider) {
    case VpnProvider::NordVpn: return L"https://support.nordvpn.com/hc/en-us/articles/19919637268625-How-to-use-the-NordLynx-protocol-on-the-Windows-NordVPN-app";
    case VpnProvider::ProtonVpn: return L"https://protonvpn.com/support/increase-vpn-speeds";
    case VpnProvider::ExpressVpn: return L"https://www.expressvpn.com/support/vpn-setup/app-for-windows/";
    case VpnProvider::Mullvad: return L"https://mullvad.net/en/help/connection-speed-why-it-so-slow";
    case VpnProvider::Surfshark: return L"https://support.surfshark.com/hc/en-us/articles/360012328620-How-to-fix-slow-connection-issues-on-Windows";
    default: return nullptr;
    }
}

std::wstring ReadVpnAdvice(VpnProvider provider) {
    auto report = EndpointPath(AF_INET, L"1.1.1.1", L"Selected IPv4 Path") + L"\r\n\r\n" +
        EndpointPath(AF_INET6, L"2606:4700:4700::1111", L"Selected IPv6 Path");
    report += L"\r\n\r\nWindows selected these paths for the two example destinations. Other destinations and apps may use other paths. "
        L"Some VPNs use filtering that is hidden from this view. Confirm protection and split-tunnel choices in your VPN app.\r\n\r\n";
    switch (provider) {
    case VpnProvider::NordVpn:
        report += L"NordVPN: Review NordLynx in Connection and Security > VPN Protocol. Choose a nearby server in the VPN app."; break;
    case VpnProvider::ProtonVpn:
        report += L"Proton VPN: Review WireGuard and VPN Accelerator in the VPN app. Accelerator is normally enabled by default. Choose a nearby, less busy server."; break;
    case VpnProvider::ExpressVpn:
        report += L"ExpressVPN: Start with Automatic protocol selection. Lightway UDP can offer good speed. Review Lightway Turbo where offered; "
            L"Turbo cannot be combined with split tunneling or Lightway TCP."; break;
    case VpnProvider::Mullvad:
        report += L"Mullvad: Try a nearby city or another server hosting provider. Review packet-size settings with Mullvad support before changing them."; break;
    case VpnProvider::Surfshark:
        report += L"Surfshark: Review WireGuard in VPN Settings > Protocol. Try a nearby server and consult the provider's current Windows speed guide."; break;
    case VpnProvider::General:
        report += L"Choose a nearby VPN server and review the provider's recommended connection method. "
            L"Keep protection, automatic blocking on disconnect, and provider DNS choices configured in the VPN app."; break;
    }
    report += L"\r\n\r\nLinkSteady read local Windows routing information. It sent no checks and made no changes. "
        L"Provider settings are controlled from the provider's app. Hardware offload and congestion signaling benefits depend on the tunnel driver and path.";
    return report;
}
