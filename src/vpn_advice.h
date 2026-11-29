#pragma once
#include <string>

enum class VpnProvider { General, NordVpn, ProtonVpn, ExpressVpn, Mullvad, Surfshark };
std::wstring ReadVpnAdvice(VpnProvider provider);
const wchar_t* VpnProviderGuide(VpnProvider provider);
