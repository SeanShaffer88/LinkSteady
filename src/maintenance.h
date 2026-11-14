#pragma once
#include <windows.h>
#include <string>

enum class SettingState { Off, On, Disabled, Foreign, Unavailable };

SettingState ReadStartup();
bool SetStartup(bool enabled);
SettingState ReadAutoRepair();

enum class RepairOperation { Manual, Enable, Disable };
constexpr bool VerifiedAutoRepairChange(RepairOperation operation, DWORD helperExit, SettingState observed) {
    return helperExit == 0 &&
        ((operation == RepairOperation::Enable && observed == SettingState::On) ||
         (operation == RepairOperation::Disable && observed == SettingState::Off));
}

// Returns a process handle on launch and a Win32 error on failure.
DWORD LaunchRepairOperation(HWND window, RepairOperation operation, HANDLE& process);
