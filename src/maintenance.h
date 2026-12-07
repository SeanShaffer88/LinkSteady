#pragma once
#include <windows.h>
#include <string>

enum class SettingState { Off, On, Disabled, Foreign, Unavailable };

SettingState ReadStartup();
bool SetStartup(bool enabled);

// Observation of the one unified optimizer task, \LinkSteady-AutoOptimize.
struct TaskObservation {
    SettingState state = SettingState::Unavailable;
    HRESULT exactLookup = E_PENDING;
    HRESULT rootEnumeration = E_PENDING;
};
TaskObservation ObserveOptimizer();

// The unified task runs as SYSTEM at logon and every five minutes, with a
// 60-second runtime cap. Ownership is checked separately from this schedule
// shape: an owned but altered or disabled schedule stays removable.
struct TaskScheduleEvidence {
    bool twoTriggers = false;
    bool logonTriggerEnabled = false;
    bool timeTriggerEnabled = false;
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
    return value.twoTriggers && value.logonTriggerEnabled && value.timeTriggerEnabled && value.startPresent &&
        value.noEndBoundary && value.expectedInterval && value.noRepetitionDuration && value.settingsEnabled &&
        value.startWhenAvailable && value.batteryAllowed && value.noIdleRequirement && value.noNetworkRequirement &&
        value.boundedRuntime && value.ignoreOverlappingRuns && value.noWake && value.noDemandStart &&
        value.noStopAtDurationEnd;
}
constexpr bool MissingTask(HRESULT result) noexcept {
    return result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
        result == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}
constexpr TaskObservation ConfirmTaskAbsence(HRESULT exact, HRESULT enumeration, bool conflict) noexcept {
    return {MissingTask(exact) && enumeration == S_OK && !conflict ? SettingState::Off : SettingState::Unavailable,
        exact, conflict ? HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) : enumeration};
}

enum class OptimizerOperation { Install, Remove };
constexpr bool VerifiedOptimizerChange(OptimizerOperation operation, DWORD helperExit, SettingState observed) {
    return helperExit == 0 &&
        ((operation == OptimizerOperation::Install && observed == SettingState::On) ||
         (operation == OptimizerOperation::Remove && observed == SettingState::Off));
}

// Returns a process handle on launch and a Win32 error on failure. The Remove
// operation also restores the DNS servers the optimizer recorded before it
// changed them, then deletes the optimizer state file.
DWORD LaunchOptimizerOperation(HWND window, OptimizerOperation operation, HANDLE& process);

// Runs the built-in optimizer payload through the fixed system PowerShell and
// returns its exit code. The scheduled task starts LinkSteady.exe with the
// --run-optimizer switch, which lands here: the payload is too large to store
// as a task action argument, so the task runs this executable and this
// function hands the payload to PowerShell directly.
int RunOptimizerPayload();

// Asks Task Scheduler to run the installed optimizer task now. Used by the
// tray watchdog's repair ladder; failure is reported, never hidden.
bool RunOptimizerTaskNow();

// The per-copy data folder beside the executable: <exe folder>\data.
std::wstring OptimizerDataDirectory();
// Pause is remembered with a marker file in the data folder so the tray does
// not reinstall the task on the next sign-in after the user paused it.
bool OptimizerPaused();
bool SetOptimizerPaused(bool paused);
// First run is remembered with a marker file in the data folder, like the
// pause marker, so first-run defaults never override later tray choices.
bool FirstRunPending();
void MarkFirstRunSeen();
// The installer records its finish-screen startup choice in the data folder;
// the first run consumes (reads and deletes) it. Returns false when absent.
bool ConsumeInstallerStartupChoice(bool& enabled);
