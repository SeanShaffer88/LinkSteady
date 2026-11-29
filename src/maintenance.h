#pragma once
#include <windows.h>
#include <string>
#include <array>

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


// Ownership is separate: an owned but altered/disabled schedule stays removable.
struct TaskScheduleEvidence {
    bool singleTimeTrigger = false;
    bool triggerEnabled = false;
    bool startPresent = false;
    bool noEndBoundary = false;
    bool expectedInterval = false;
    bool noRepetitionDuration = false;
    bool settingsEnabled = false;
    bool startWhenAvailable = false;
    bool batteryAllowed = false;
    bool noIdleRequirement = false;
    bool noNetworkRequirement = false;
    bool boundedRuntime = false;
    bool ignoreOverlappingRuns = false;
    bool noWake = false;
    bool noDemandStart = false;
    bool noStopAtDurationEnd = false;
};
constexpr bool ExpectedTaskSchedule(const TaskScheduleEvidence& value) noexcept {
    return value.singleTimeTrigger && value.triggerEnabled && value.startPresent && value.noEndBoundary &&
        value.expectedInterval && value.noRepetitionDuration && value.settingsEnabled && value.startWhenAvailable &&
        value.batteryAllowed && value.noIdleRequirement && value.noNetworkRequirement && value.boundedRuntime &&
        value.ignoreOverlappingRuns && value.noWake && value.noDemandStart && value.noStopAtDurationEnd;
}
struct TaskSettingsSnapshot {
    std::array<AutoRepairObservation, 5> tasks{}; // TCP, RSS, RSC, Offload, ECN
};
TaskSettingsSnapshot ReadTaskSettingsSnapshot();
constexpr bool MissingTask(HRESULT result) noexcept {
    return result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
        result == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}
constexpr AutoRepairObservation ConfirmTaskAbsence(HRESULT exact, HRESULT enumeration, bool conflict) noexcept {
    return {MissingTask(exact) && enumeration == S_OK && !conflict ? SettingState::Off : SettingState::Unavailable,
        exact, conflict ? HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) : enumeration};
}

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
