#pragma once
#include <windows.h>
#include <string>

enum class SettingState { Off, On, Disabled, Foreign, Unavailable };

SettingState ReadStartup();
bool SetStartup(bool enabled);

struct AutoRepairObservation {
    SettingState state = SettingState::Unavailable;
    HRESULT exactLookup = E_PENDING;
    HRESULT rootEnumeration = E_PENDING;
};
AutoRepairObservation ObserveAutoRepair();
SettingState ReadAutoRepair();

enum class PassiveOptimization { Rss, Rsc, TaskOffload, Ecn };
AutoRepairObservation ObservePassiveOptimization(PassiveOptimization optimization);

enum class RepairOperation {
    Manual, Enable, Disable, FlushDns, EnableRss,
    EnableAutoRss, DisableAutoRss, EnableAutoRsc, DisableAutoRsc,
    EnableAutoOffload, DisableAutoOffload, EnableAutoEcn, DisableAutoEcn
};
constexpr bool VerifiedAutoRepairChange(RepairOperation operation, DWORD helperExit, SettingState observed) {
    const bool enabling = operation == RepairOperation::Enable || operation == RepairOperation::EnableAutoRss ||
        operation == RepairOperation::EnableAutoRsc || operation == RepairOperation::EnableAutoOffload ||
        operation == RepairOperation::EnableAutoEcn;
    const bool disabling = operation == RepairOperation::Disable || operation == RepairOperation::DisableAutoRss ||
        operation == RepairOperation::DisableAutoRsc || operation == RepairOperation::DisableAutoOffload ||
        operation == RepairOperation::DisableAutoEcn;
    return helperExit == 0 &&
        ((enabling && observed == SettingState::On) || (disabling && observed == SettingState::Off));
}

// Returns a process handle on launch and a Win32 error on failure.
DWORD LaunchRepairOperation(HWND window, RepairOperation operation, HANDLE& process);
