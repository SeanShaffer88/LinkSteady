#include "../src/maintenance.h"
#include <array>
#include <cstdio>

int main() {
    constexpr std::array<HRESULT, 5> lookups{HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
        HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND), E_ACCESSDENIED, E_PENDING, S_OK};
    constexpr std::array<HRESULT, 4> enumerations{S_OK, E_ACCESSDENIED, E_PENDING, E_BOUNDS};
    unsigned checked = 0;
    for (const auto exact : lookups) for (const auto enumeration : enumerations) for (const bool conflict : {false, true}) {
        const auto result = ConfirmTaskAbsence(exact, enumeration, conflict);
        const bool absent = MissingTask(exact) && enumeration == S_OK && !conflict;
        if ((result.state == SettingState::Off) != absent || result.exactLookup != exact ||
            result.rootEnumeration != (conflict ? HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS) : enumeration)) return 1;
        ++checked;
    }
    const TaskObservation unknown;
    if (unknown.state != SettingState::Unavailable || unknown.exactLookup != E_PENDING) return 2;
    if (!VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::Off) ||
        VerifiedOptimizerChange(OptimizerOperation::Remove, 0, SettingState::Disabled) ||
        VerifiedOptimizerChange(OptimizerOperation::Remove, 31, SettingState::Off) ||
        !VerifiedOptimizerChange(OptimizerOperation::Install, 0, SettingState::On) ||
        VerifiedOptimizerChange(OptimizerOperation::Install, 0, SettingState::Off)) return 3;
    TaskScheduleEvidence healthy{true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true, true};
    if (!ExpectedTaskSchedule(healthy)) return 4;
    constexpr std::array members{&TaskScheduleEvidence::twoTriggers, &TaskScheduleEvidence::logonTriggerEnabled,
        &TaskScheduleEvidence::timeTriggerEnabled, &TaskScheduleEvidence::startPresent,
        &TaskScheduleEvidence::noEndBoundary, &TaskScheduleEvidence::expectedInterval,
        &TaskScheduleEvidence::noRepetitionDuration, &TaskScheduleEvidence::settingsEnabled,
        &TaskScheduleEvidence::startWhenAvailable, &TaskScheduleEvidence::batteryAllowed,
        &TaskScheduleEvidence::noIdleRequirement, &TaskScheduleEvidence::noNetworkRequirement,
        &TaskScheduleEvidence::boundedRuntime, &TaskScheduleEvidence::ignoreOverlappingRuns,
        &TaskScheduleEvidence::noWake, &TaskScheduleEvidence::noDemandStart, &TaskScheduleEvidence::noStopAtDurationEnd};
    for (const auto member : members) {
        auto altered = healthy;
        altered.*member = false;
        if (ExpectedTaskSchedule(altered)) return 5;
    }
    if (ExpectedTaskSchedule(TaskScheduleEvidence{})) return 6;
    std::printf("PASS: %u missing-task evidence combinations; unknown observation, install/remove boundaries, 17 altered schedules.\n", checked);
    return 0;
}
