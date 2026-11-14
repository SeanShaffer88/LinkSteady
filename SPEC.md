# LinkSteady specification

Deliver a portable native Windows x64 tray utility using MSVC, Windows SDK and the static C++ runtime. Offer monitoring at normal user privilege. Keep optional Windows registrations off until selected explicitly.

- Use the native taskbar menu, with pointer and keyboard activation. Show the Internet TCP template and the negotiated local link rates for the active default routes. Never label either rate as achieved internet throughput.
- Observe the default routes via IP Helper notifications. Read the TCP template through Windows WMI at launch and when opening the menu or requesting a new check. The tray process sleeps between events.
- Offer one explicit Internet TCP template repair when local auto-tuning is Disabled and no policy owns it. Explain the change before handing a fixed operation to trusted Windows PowerShell via UAC. Revalidate the input state immediately before the write, and report success only after structured readback. Never change policy, other TCP templates, or other settings.
- Keep a per-user sign-in registration only when **Start with Windows** is selected. Use one exact quoted current executable path in HKCU Run and refuse colliding or oversized commands.
- Let **Automatically repair TCP auto-tuning** register or remove one machine-wide task after administrator approval. Use the exact fixed system PowerShell action and the same guarded repair payload as manual restoration. Schedule the task at about one minute from setup and every five minutes thereafter, permit battery execution, keep wake disabled, and bound runtime to 30 seconds. Use distinct ownership markers plus an exact action and SYSTEM context match before removal.
- Confirm the requested task state with a fresh native lookup of the exact root task path after the elevated process exits. Report removal only when the helper succeeded, the exact task lookup reports it missing, and the root listing including hidden tasks also shows it missing. A disabled registration stays visible. A versioned result dialog and the read-only `--status` diagnostic report the task path and lookup results.
- Recover the tray icon after Explorer restarts. A second launch exits and leaves the existing instance in place. Exit removes the tray icon and subscriptions. A user-approved repair task remains active until removed.

Run `pwsh -NoProfile -File ./build.ps1` to build, or add `-TestStartup` for a registry write/read/removal fixture using a process-local override. Run `build/LinkSteady.exe --check` as a read-only provider diagnostic. Run `tests/Test-LinkSteadyEnrollment.ps1 -Source src/maintenance.cpp` to validate the actual task schema without registering it. See README for exit codes and verification boundaries.

`src/network.cpp` owns the Windows observer reads. `src/main.cpp` owns the tray and confirmations. `src/maintenance.cpp` owns the startup registration and privileged operation boundary. `src/resources.rc` supplies the manifest and executable metadata.
