# LinkSteady specification

LinkSteady 0.9.0 is a zero-configuration Windows x64 tray utility built with MSVC, the Windows SDK, and the static C++ runtime. It runs at normal user privilege. There is no settings file and nothing for the user to configure. All network tuning is applied and maintained automatically by one scheduled task.

## The one scheduled task

- On first run, after one UAC approval, the tray app registers one machine-wide task, `\LinkSteady-AutoOptimize`. It runs as SYSTEM (S-1-5-18, service-account logon, highest privilege), at logon and every five minutes, with a 60-second execution limit, StartWhenAvailable, battery execution allowed, no idle or network requirement, no wake, no demand start, and overlapping runs ignored.
- The task's single action is the installed `LinkSteady.exe` with the `--run-optimizer` switch, started in the executable's folder. The optimizer payload is compiled into the executable because it is too large to store as a task argument. In `--run-optimizer` mode the executable hands the built-in payload to the fixed system PowerShell (`%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe`) as an encoded command, waits for it, and exits with its exit code.
- Task ownership is exact: URI, source, description, SYSTEM principal, one action whose path, working directory, and arguments match this build at this location. A foreign task with the same name blocks changes and is reported, never overwritten. An owned task with an altered or disabled schedule is reported as needing attention and stays removable.
- Turning the optimizer off runs one elevated helper that first restores recorded DNS servers, then deletes the task. Removal is reported only when the helper succeeded and a fresh exact lookup plus a hidden-inclusive root enumeration both show the task missing.

## The optimizer payload

Every run applies the full set below. Every write uses the same guard pattern: singleton and type checks, policy check where one exists, a fresh revalidation read immediately before the write, and a readback after the write. A failed section is reported through the payload exit code and does not block the other sections.

- Internet TCP profile (MSFT_NetTCPSetting, SettingName 'Internet'), skipped entirely when group policy owns the profile (AutoTuningLevelGroupPolicy is not 254 or the policy is effective): AutoTuningLevelLocal = Normal (3), EcnCapability = Enabled (1), ScalingHeuristics = Disabled (0), Timestamps = Enabled (1). A property the profile does not expose, or whose value is outside the known byte domain, is left alone.
- Global offload settings (MSFT_NetOffloadGlobalSetting): ReceiveSideScaling = Enabled, ReceiveSegmentCoalescing = Enabled, TaskOffload = Enabled, each only from an explicitly Disabled value.
- `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Multimedia\SystemProfile`: NetworkThrottlingIndex = 0xFFFFFFFF, SystemResponsiveness = 0, each written as a DWORD and read back.
- Nagle off per active default-route interface: TcpNoDelay = 1 and TcpAckFrequency = 1 under `HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces\{guid}` for each connected physical adapter that carries an IPv4 default route, each read back.
- Adapter power and latency properties on those same adapters, only when the driver advertises the property with an enumerated off value (a display label of Disabled, Disable, or Off): Energy Efficient Ethernet (`*EEE` family), Green Ethernet, power saving mode / selective suspend, and Interrupt Moderation. The property and its current value are re-read and revalidated before the write with NoRestart, and the configured value is read back after it. No adapter restart is forced.
- Automatic DNS, at most once per 24 hours (timestamp kept in the state file): measure the median A-record lookup time for `www.microsoft.com`, `www.cloudflare.com`, and `www.iana.org` through the current DNS server, Cloudflare (1.1.1.1), and Google (8.8.8.8), using the same measurement the removed DNS comparison view used. If the fastest public median is more than 20 percent faster than the current median and the adapter is not already using it, record the current servers in the state file (first change only), set the active adapter's DNS to the fastest server, and read back. The state file is `data\linksteady-state.json` beside the executable; it stores the original servers, the applied server, the adapter GUID, and the last check time.

## Pause

- The tray menu's single Optimizer toggle is the only control. Default is On.
- Pausing writes a marker file (`data\paused` beside the executable), removes the task, and restores the recorded DNS servers. Other tweaks stay as they are. The marker stops the first-run auto-install from firing again at the next sign-in.
- Resuming clears the marker and installs the task again with one approval prompt.
- An owned task whose schedule was altered or disabled shows as needing attention; the toggle removes it so it can be installed cleanly.

## Tray app

- The menu shows read-only status (TCP auto-tuning state, IPv4 and IPv6 local link rates — never labeled as internet speed, optimizer state, and the last automatic repair result), Check now, Check Connection, Wi-Fi Details, Check Latency, Copy Diagnostics, the Optimizer toggle, Start with Windows (per-user HKCU Run, exact quoted current executable path, on by default), and Exit.
- Check Connection reports separate default-route, IPv4 gateway, name resolution, and direct HTTPS observations against `www.microsoft.com`, using one gateway echo, a bounded resolver request, and a certificate-validated HTTPS HEAD request with timeouts and redirects, cookies, and authentication disabled. Wi-Fi Details and Check Latency are read-only views carried over from earlier versions. None of the views changes a setting and none asks for confirmation first.
- Copy Diagnostics copies the route summary, last TCP reading, latest connection check, optimizer state, and last repair result, including local adapter addresses and the current Wi-Fi name. It never starts probes.
- Watchdog: about every two minutes the tray runs the connection check silently. A failed check (name resolution failed and no HTTPS response) climbs a repair ladder, one step per further failed check: (1) flush the DNS resolver cache with the fixed system `ipconfig.exe /flushdns`; (2) renew the IPv4 DHCP lease for the single unambiguous connected physical default-route adapter with an active DHCP lease, revalidating the target immediately before the request through the IP Helper API; (3) run the installed optimizer task on demand through Task Scheduler after an exact ownership check. A successful check resets the ladder. Results appear only in the menu status text and in Copy Diagnostics. No prompts are shown.
- The tray icon is recovered after Explorer restarts. A second launch exits and leaves the existing instance running. Exit removes the icon and subscriptions; the scheduled task keeps running.
- Console modes for support: `--check` prints the TCP profile values, `--status` prints the version, optimizer task state and lookup results, paused state, startup state, and TCP values, and `--run-optimizer` runs the payload. Any other argument exits with code 64.

## Packaging

- Each release is one x64 installer executable and one portable ZIP built from the same application. The installer adds a per-user Start menu shortcut. Uninstall clears only a startup entry that points at the installed copy. The scheduled task stays under the tray application's control; the README tells users how to remove it by hand if the app is already gone.

## Verification

Run `pwsh -NoProfile -File ./verify.ps1` for the offline suite: script and embedded-payload syntax, a scratch build, and fixtures for startup registration, diagnostic privacy, background-worker shutdown, and task-state decisions. `tests/Test-LinkSteadyEnrollment.ps1 -Source src/maintenance.cpp` validates the unified task schema (SYSTEM principal, logon plus five-minute triggers, 60-second limit, exact action) against a throwaway task without persisting it. `tests/Test-LinkSteadyOptimizerGuard.ps1 -Source src/maintenance.cpp` checks the payload's write boundaries statically. Windows CI (`.github/workflows/build.yml`) is the build gate. Offline success does not establish live task execution, repairs, sign-in startup, or installer behavior; Windows runtime is Unverified.
