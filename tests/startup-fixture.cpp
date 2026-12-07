#include "../src/maintenance.h"
#include <objbase.h>

static_assert(VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::Off));
static_assert(!VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::On));
static_assert(!VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::Disabled));
static_assert(!VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::Foreign));
static_assert(!VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::Unavailable));
static_assert(!VerifiedOptimizerChange(OptimizerOperation::Remove, 31, SettingState::Off));
static_assert(VerifiedOptimizerChange(OptimizerOperation::Install, 0, SettingState::On));
static_assert(!VerifiedOptimizerChange(OptimizerOperation::Install, 0, SettingState::Off));

int main() {
    GUID id{};
    wchar_t name[100]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 100)) return 1;
    const auto path = std::wstring(L"Software\\LinkSteady-Startup-Test-") + name;
    constexpr wchar_t run[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t value[] = L"LinkSteady";
    HKEY fixture = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, REG_OPTION_VOLATILE,
                       KEY_ALL_ACCESS, nullptr, &fixture, nullptr) != ERROR_SUCCESS) return 2;
    int result = 0;
    if (RegOverridePredefKey(HKEY_CURRENT_USER, fixture) != ERROR_SUCCESS) result = 3;
    else {
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, run, 0, nullptr, REG_OPTION_VOLATILE,
                           KEY_ALL_ACCESS, nullptr, &key, nullptr) != ERROR_SUCCESS) result = 4;
        else {
            constexpr wchar_t foreign[] = L"\"C:\\Foreign App\\Foreign.exe\"";
            if (ReadStartup() != SettingState::Off || !SetStartup(true) || ReadStartup() != SettingState::On ||
                !SetStartup(false) || ReadStartup() != SettingState::Off) result = 5;
            else if (RegSetValueExW(key, value, 0, REG_SZ, reinterpret_cast<const BYTE*>(foreign),
                                    sizeof(foreign)) != ERROR_SUCCESS) result = 6;
            else if (ReadStartup() != SettingState::Foreign || SetStartup(true) || SetStartup(false) ||
                     ReadStartup() != SettingState::Foreign) result = 7;
            else {
                wchar_t executable[MAX_PATH]{};
                const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
                if (!length || length == MAX_PATH) result = 10;
                else {
                    const auto matching = std::wstring(L"\"") + executable + L"\"";
                    if (RegSetValueExW(key, value, 0, REG_EXPAND_SZ,
                                       reinterpret_cast<const BYTE*>(matching.c_str()),
                                       static_cast<DWORD>((matching.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS) {
                        result = 11;
                    } else if (ReadStartup() != SettingState::Foreign || SetStartup(true) || SetStartup(false) ||
                               ReadStartup() != SettingState::Foreign) result = 12;
                }
            }
            RegCloseKey(key);
        }
        if (RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) != ERROR_SUCCESS) return 8;
    }
    RegCloseKey(fixture);
    const LSTATUS cleaned = RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    return result ? result : cleaned == ERROR_SUCCESS ? 0 : 9;
}
