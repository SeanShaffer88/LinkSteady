#pragma once
#include <windows.h>
#include <string>

enum class SettingState { Off, On, Disabled, Foreign, Unavailable };

SettingState ReadStartup();
bool SetStartup(bool enabled);
SettingState ReadAutoRepair();

enum class RepairOperation { Manual, Enable, Disable };
// Returns a process handle on launch and a Win32 error on failure.
DWORD LaunchRepairOperation(HWND window, RepairOperation operation, HANDLE& process);
