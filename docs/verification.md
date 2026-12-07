# Verification

Run the regression suite with PowerShell 7 and installed Microsoft x64 C++ build tools plus Windows SDK 10.0.26100.0 or newer:

```powershell
pwsh -NoProfile -File ./verify.ps1
```

The default suite checks PowerShell files and the three embedded scripts (optimizer payload, DNS restore, task enrollment) for syntax, builds the tray app, and runs four deterministic fixtures: startup registration, diagnostic privacy, background-worker shutdown, and task-state decisions. The startup fixture creates a unique temporary registry key, redirects its own process's registry view to it, then removes it. The suite does not edit your real startup registration, register scheduled tasks, change network settings, send network probes, launch the tray app, or sign you out.

Each run gets a fresh scratch folder under the Windows temporary directory. It is removed after success or failure. Use `-ScratchParent` to select an existing ordinary parent folder, or `-KeepArtifacts` to retain that run's compiled files for inspection. The script never removes the chosen parent. `build.ps1 -OutputDirectory <folder>` also supports a separate build destination; omitting it preserves the normal `build` folder.

Logs and a machine-readable `result.json` remain in the ignored `runs/verify-<unique-id>` folder. Use `-ReportDirectory <new-folder>` to choose a new evidence location. The report records commands, exit codes, timing, logs, failures, and whether scratch files were retained. Each child command has a timeout; `-TimeoutSeconds` changes the default ten-minute limit. A failed check returns its nonzero exit code, including 124 for a timeout. Output streams share the command deadline; logs already written remain available if a process or inherited pipe stalls. Stopping a timed-out child and closing its streams can take up to ten additional seconds.

To also read real Windows status through the app's `--status` and `--check` console modes, explicitly add `-ReadOnlyHost`. These checks exercise local Windows providers without changing settings or contacting public services. They are separate from the default offline fixtures because results depend on the PC.

Two more checks run by hand on a Windows PC:

```powershell
pwsh -NoProfile -File ./tests/Test-LinkSteadyEnrollment.ps1 -Source src/maintenance.cpp
pwsh -NoProfile -File ./tests/Test-LinkSteadyOptimizerGuard.ps1 -Source src/maintenance.cpp
```

The enrollment check builds the unified `LinkSteady-AutoOptimize` task definition (SYSTEM principal, logon plus five-minute triggers, 60-second limit, exact executable action) under a throwaway name and confirms nothing persists. The guard check parses the optimizer payload and confirms every system write goes through the guarded helper or a named call site.

GitHub Actions runs the default suite for pull requests and changes to `main`, with a manual option as well. It uses the hosted Windows C++ toolchain, requires no additional runtime dependencies, and preserves logs for seven days. Action revisions are pinned. Compilation treats warnings as errors and enables address randomization, non-executable data pages, control-flow protection, and compatible hardware shadow-stack protection.

Offline fixtures and successful compilation do not prove live optimizer payload execution, scheduled-task execution, administrator-approved enrollment or removal, DNS switching, automatic repairs, sign-in startup, or installer installation, upgrade, and removal. Those require separately recorded Windows checks.
