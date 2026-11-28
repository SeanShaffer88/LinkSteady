# LinkSteady

Windows x64 tray utility that checks Windows TCP receive auto-tuning and shows local link rates. Install with the **Setup.exe** release asset to add a Start menu shortcut, or extract **Portable.zip** and run `LinkSteady.exe` directly. Select its pulse icon in the Windows notification area or under hidden icons. Select **Check now** for a fresh reading or **Exit LinkSteady** to quit.

Setup installs for the current user in `%LOCALAPPDATA%\Programs\LinkSteady` on x64 Windows 10 or later. Exit any running LinkSteady copy before installing, updating, or uninstalling. Uninstall from Windows **Installed apps**. The uninstaller clears **Start with Windows** when it points to the installed executable. Turn off **Automatically repair TCP auto-tuning**, **Maintain Receive Side Scaling**, and **Maintain Receive Segment Coalescing** from the tray before uninstalling to remove their shared Task Scheduler registrations.

- **TCP auto-tuning** is the last completed read of the Windows Internet TCP profile. Opening the menu or changing route/interface state prompts a fresh read. Windows manages the receive window automatically when the setting is **Normal**. This is a throughput-related baseline; the app does not measure internet speed or diagnose every possible bottleneck.
- **IPv4/IPv6 local link** shows the negotiated rates of each family’s lowest metric active default route when it is physical and unambiguous. Actual internet throughput also depends on the ISP, Wi-Fi conditions, VPN, destination, and congestion. Application traffic may use other routes.
- **Check Connection** identifies the default-route adapters and, after confirmation, checks the IPv4 gateway with one ICMP echo, resolves `www.microsoft.com` through Windows, then sends that host a direct HTTPS HEAD request. Microsoft sees the connecting public IP address. A gateway may ignore pings even when the website replies. An HTTP response confirms reachability to this host over HTTPS. Networks that require a proxy can block the direct check. LinkSteady marks the result stale if Windows reports a route or interface change.
- **Wi-Fi Details** shows the selected default-route Wi-Fi adapter’s signal, band, channel, and negotiated receive and transmit link rates when Windows and the driver supply them. It requests no location access and performs no scan. On a multi-link connection, the reported channel is separate from the strongest link’s band.
- **Check Latency** sends up to five IPv4 echo requests each to the current gateway and Cloudflare (`1.1.1.1`) after confirmation. It shows median and range for replies, and counts probes without replies separately from local errors. Cloudflare can see the connection’s public IP address. The public probe is skipped if Windows selects a different adapter. Networks can ignore echo requests even when other traffic works.
- **Copy Diagnostics** copies the current route and link summary, last-read TCP auto-tuning, and latest connection check. The default choice leaves out addresses and the Wi-Fi name. To include them for one copy, choose **Yes**. A local adapter address may be publicly routable. The Wi-Fi name comes from the connected profile on the selected adapter and requires no location access. The report shows unavailable fields when Windows cannot supply them. Copying diagnostics uses local information and the cached result without running a new connection check.
- **Measure adapter traffic (5 sec)** displays average receive and transmit Mbps from Windows interface counters, alongside the adapter's reported negotiated link rates. The sample uses a single default-route adapter, preferring IPv4. LinkSteady sends no test traffic. An idle adapter can show zero traffic. The sample is discarded when Windows reports a route or interface change, the counters decrease, or the timing is unsuitable. If change notifications are unavailable, the sample cannot start.
- **Copy local IP address** copies the Windows-selected source address on the lowest-metric active default route, preferring IPv4 and falling back to IPv6. This lookup is local.
- **Copy public IP address** asks before contacting [ipify](https://www.ipify.org/) over HTTPS, then copies the single IPv4 or IPv6 address returned for that connection. The service sees the connection's public address. LinkSteady uses a direct request, so a network that requires a proxy may prevent the lookup. The app skips copying if the clipboard changed while it waited.
- **Restore TCP auto-tuning to Normal** is offered only when the local Internet profile is Disabled and no group policy controls it. Confirm the prompt and Windows UAC to proceed. LinkSteady rechecks the original state immediately before changing it and reports success only after reading back Normal. Other settings and profiles are left alone. If you exit while a repair is pending, Windows may finish the operation independently.
- **Start with Windows** registers this executable for your account’s next sign-in. Windows Startup Apps can independently suppress a registered item. Turn this setting off before moving or removing the executable, then turn it back on from the new location. If already moved, put it back temporarily to clear the stale entry, or remove the `LinkSteady` value under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` after confirming it points to your old copy.
- **Automatically repair TCP auto-tuning** enables the machine-wide `\LinkSteady-AutoRepair` scheduled task after administrator approval. It runs independently of the tray. Windows schedules the first check about one minute after enabling, then every five minutes. The task restores only the Disabled, unmanaged Internet profile. Turn it off from the same menu before removing the app. An in-flight repair may finish after removal. To remove the task if the app is gone, identify `LinkSteady-AutoRepair` in Task Scheduler, verify its description and action, then delete it as administrator.

The **Network Optimization** submenu provides independent maintenance preferences and manual actions.

- **Maintain Receive Side Scaling** registers `\LinkSteady-AutoRSS` after administrator approval. Windows checks global RSS in about one minute and every 15 minutes, enabling it only when the provider explicitly reports Disabled. RSS can distribute receive processing across CPU cores on compatible adapters. Benefits depend on hardware and workload.
- **Maintain Receive Segment Coalescing** independently registers `\LinkSteady-AutoRSC` with the same schedule and disabled-only guard. RSC can improve receive throughput by combining received packets, but it can increase latency. Review that tradeoff before enabling this preference. [Microsoft RSC guidance](https://learn.microsoft.com/en-us/windows-server/networking/technologies/network-subsystem/net-sub-choose-nic)

Each maintenance preference starts off. Enabling it creates a machine-wide SYSTEM task with a fixed Windows PowerShell action, no app executable dependency, and a 60-second runtime limit. The tasks make local provider checks and send no probes. Each 15-minute check briefly starts PowerShell and consumes CPU and memory. The tray adds no polling timer. The tasks keep running after the tray exits. Removing one preference stops its future checks and leaves the resulting Windows setting in place. An in-flight check may finish. The other maintenance preference and TCP task have separate lifetimes. Windows must confirm exact task absence before LinkSteady reports removal. [Windows offload schema](https://learn.microsoft.com/en-us/windows/win32/fwp/wmi/nettcpipprov/msft-netoffloadglobalsetting)

- **Enable Receive Side Scaling** asks for administrator approval to enable RSS when Windows reports it disabled. It is a system-wide setting that distributes receive processing across CPU cores on compatible adapters. LinkSteady reports success after Windows confirms the new state. The effect depends on the adapter and workload.
- **Compare DNS Response Times** compares three fixed public hostnames through Windows-configured DNS, Cloudflare (`1.1.1.1`), and Google (`8.8.8.8`). The feature asks before sending queries and reports the received responses. DNS settings stay unchanged. Both public providers can see the connecting public IP address.

- **Adapter Advanced Settings** opens an administrator editor for the selected active physical adapter. It offers supported driver-advertised Energy Efficient Ethernet, interrupt moderation, receive/transmit buffer, speed/duplex, roaming, and preferred-band properties. Review each option's tradeoff and current value before Apply. LinkSteady verifies the configured value without restarting the adapter. Windows or the driver may require a restart before it takes effect. Previous values remain available for restoration while the editor is open.
- **TCP Options (ECN and Heuristics)** opens an administrator editor for the unmanaged Windows Internet profile. Select ECN or scaling heuristics, choose Enabled or Disabled, and confirm the individual change. LinkSteady revalidates the profile before writing and reads back the configured value. Record the previous value and use the same editor to return to it.

The **Windows Bandwidth and Device Settings** submenu opens Windows pages for Delivery Optimization bandwidth, installed-app background permissions, startup apps, Wi-Fi/Ethernet DNS and metered settings, and optional driver updates. Windows determines which controls are available on your edition and for each app or driver.

### Coverage of the supplied Windows suggestions

| Suggestion | LinkSteady support |
| --- | --- |
| Receive/transmit buffers, EEE, interrupt moderation | Individual driver-advertised values in Adapter Advanced Settings |
| Speed and duplex | Driver-advertised choices with a link-compatibility warning |
| Wi-Fi roaming and preferred band | Supported driver-advertised choices; channel and signal remain in Wi-Fi Details |
| TCP auto-tuning and RSS | Existing manual repair and optional scheduled maintenance |
| ECN and scaling heuristics | Explicit Enabled/Disabled controls with revalidation and readback |
| DNS provider choice | Compare Windows, Cloudflare, and Google, then open Windows DNS settings |
| DNS cache flush | Existing manual repair; the cache normally accelerates repeated lookups |
| Metered connection, updates, background/startup apps, drivers | Windows settings shortcuts |
| NetworkThrottlingIndex preset | Deferred pending workload and multimedia-responsiveness evaluation |
| Universal Nagle/delayed-ACK registry preset | Deferred; TCP_NODELAY is an application/socket decision and delayed ACK needs environmental validation |
| Disable QoS Packet Scheduler | Deferred; a general bandwidth improvement is unestablished |
| Third-party TCP Optimizer | External software is not bundled or invoked |

Microsoft documents [driver-advertised values](https://learn.microsoft.com/en-us/powershell/module/netadapter/get-netadapteradvancedproperty), [TCP option properties](https://learn.microsoft.com/en-us/windows/win32/fwp/wmi/nettcpipprov/msft-nettcpsetting), and [TCP_NODELAY](https://learn.microsoft.com/en-us/windows/win32/winsock/ipproto-tcp-socket-options). Effects depend on the driver, workload and network. Runtime tests and sign-out were skipped for this beta.

The **Network repairs** submenu provides three manual troubleshooting actions.

- **Flush Windows DNS cache** clears cached Windows resolver answers after your confirmation and administrator approval.
- **Renew IPv4 DHCP lease** asks Windows to renew the active lease for one connected physical Ethernet or Wi-Fi adapter. LinkSteady displays the adapter name for confirmation and rechecks the adapter and default route before making the renewal request. The connection can briefly drop. If Windows denies the request, reopen LinkSteady as administrator and retry. This action is intended for hosts with exactly one eligible connected IPv4 default-route adapter.
- **Open Windows proxy settings** opens the Windows page where you can inspect or change your proxy configuration.

Rizonesoft's [Complete Internet Repair](https://rizonesoft.com/downloads/complete-internet-repair/) inspired this grouping. LinkSteady uses [Windows DNS cache flushing](https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/ipconfig), [Windows IP Helper lease renewal](https://learn.microsoft.com/en-us/windows/win32/api/iphlpapi/nf-iphlpapi-iprenewaddress), and the [Windows proxy settings link](https://learn.microsoft.com/windows/uwp/launch-resume/launch-settings-app).

Startup and all automatic maintenance preferences start off. The startup value and three optional scheduled tasks are the persistent app registrations. Status reads run with normal user privileges. The trusted system Windows PowerShell handles elevated operations. Each scheduled task keeps its fixed maintenance code in its definition and uses no project or executable paths. The public IP lookup runs only after confirmation. A second launch leaves the tray instance in place.

For the TCP and passive offload maintenance payloads, the Task Scheduler last result is `0x0` after verified repair, `0x14` for an expected skip, `0x15` if the settings provider could not be read, or `0x16` if a change could not be verified. The embedded repair code identifies the installed task. Before upgrading to a version with a new task payload, turn the old task off in the current version and re-enable it in the new version.

LinkSteady queries Task Scheduler again after you enable or remove a task. It confirms removal only when the exact lookup reports it missing and the root folder listing, including hidden tasks, agrees. The confirmation and result dialogs include the running app version. If the task is still registered or the outcome is unverified, refresh the root **Task Scheduler Library** to inspect the reported task. If the app has already been removed, verify the description and Windows PowerShell action for each app-owned task before deleting it as administrator. The optional task names are `LinkSteady-AutoRepair`, `LinkSteady-AutoRSS`, and `LinkSteady-AutoRSC`.

To revert a successful repair manually, first turn automatic repair off and verify that the Internet profile is still Normal and unmanaged. Run the following in **Windows PowerShell as Administrator**.

```powershell
$row = @(Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetTCPSetting -Filter "SettingName='Internet'")
if ($row.Count -eq 1 -and $row[0].AutoTuningLevelLocal -eq 3 -and
    $row[0].AutoTuningLevelGroupPolicy -eq 254 -and $row[0].AutoTuningLevelEffective -eq 0) {
    Set-CimInstance -InputObject $row[0] -Property @{AutoTuningLevelLocal=[byte]0} -ErrorAction Stop
    Get-NetTCPSetting -Setting Internet | Select-Object SettingName,AutoTuningLevelLocal
}
```

To return RSS or RSC to Disabled after enabling maintenance, first turn off its matching preference and confirm the task was removed. Then run only the relevant command below in **Windows PowerShell as Administrator**. These commands retain the single-instance and current-state guard.

```powershell
$row = @(Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetOffloadGlobalSetting)
if ($row.Count -eq 1 -and $row[0].ReceiveSideScaling -is [byte] -and $row[0].ReceiveSideScaling -eq 1) {
    Set-CimInstance -InputObject $row[0] -Property @{ReceiveSideScaling=[byte]0} -ErrorAction Stop
}
```

```powershell
$row = @(Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetOffloadGlobalSetting)
if ($row.Count -eq 1 -and $row[0].ReceiveSegmentCoalescing -is [byte] -and $row[0].ReceiveSegmentCoalescing -eq 1) {
    Set-CimInstance -InputObject $row[0] -Property @{ReceiveSegmentCoalescing=[byte]0} -ErrorAction Stop
}
```

The user reported the 0.5.0 tools and sign-in startup verified. The 0.6.0 passive maintenance behavior and the new 0.7.0 adapter/TCP editors, Google DNS comparison, and settings shortcuts have not been runtime verified. Tests and sign-out were skipped for this development build.

Build with x64 MSVC tools, the Windows SDK, and PowerShell 7.

```powershell
pwsh -NoProfile -File ./build.ps1
Start-Process ./build/LinkSteady.exe -ArgumentList '--check' -Wait -PassThru -RedirectStandardOutput ./build/status.txt |
    Select-Object ExitCode
Get-Content ./build/status.txt
```

To package an existing x64 build, use Inno Setup 7 and a new output directory. The version must match the built executable.

```powershell
pwsh -NoProfile -File ./package.ps1 -Version 0.7.0-beta.1 -IsccPath 'C:\Program Files\Inno Setup 7\ISCC.exe' -OutputDirectory ./out/0.7.0-beta.1
```

Run the same build with `-TestIp` to check public response parsing offline.
Use `-TestTraffic` to build and run the offline traffic fixture. To check the Windows counter reader on a connected PC, run `./build/LinkSteadyTrafficFixture.exe --live`. The live fixture checks the endpoints of the sample. The tray also invalidates samples when it receives Windows network-change notifications.

Use `-TestDiagnostics` to check result formatting, stale results, and clipboard report redaction offline. Run `./build/LinkSteadyDiagnosticsFixture.exe --live` to explicitly perform the gateway, name resolution, and HTTPS probes on this PC. The live fixture prints the redacted result and returns 0 when name resolution and HTTPS both succeed.

Use `--status` in place of `--check` to include the executable version, diagnostic process ID, scheduled-task lookup and listing results, startup registration, and DHCP renewal eligibility. The read-only command returns 2 if it cannot determine TCP, scheduled-task, or startup status. `0x8000000A` means that check did not run. For example, the root listing is unnecessary when the exact lookup finds the task.

The diagnostic returns 0 if the provider furnished a valid tuple, 2 if unavailable, or 64 for unknown arguments. A typical tuple is `local=3 policy=254 effective=0` (Normal, policy unconfigured, local value in effect). The executable is unsigned. The menu window class is `LinkSteady.TrayWindow`, its native tray callback is `WM_APP+1`, and the icon ID is 1.

Windows documents [TCP tuning](https://learn.microsoft.com/en-us/windows-server/networking/technologies/network-subsystem/net-sub-performance-tuning-nics), [TCP profile data](https://learn.microsoft.com/en-us/windows/win32/fwp/wmi/nettcpipprov/msft-nettcpsetting), [taskbar integration](https://learn.microsoft.com/en-us/windows/win32/shell/taskbar), [startup registration](https://learn.microsoft.com/en-us/windows/win32/setupapi/run-and-runonce-registry-keys), and [scheduled task security](https://learn.microsoft.com/en-us/windows/win32/taskschd/security-contexts-for-running-tasks).

## Read network status from the command line

Run `pwsh -File build.ps1 -TestCli` to build the app and check the console tool.
From the checkout, run:

```powershell
.\build\LinkSteadyCli.exe status --json
.\build\LinkSteadyCli.exe wifi --json
```

Each command prints one JSON object. `status` reads the default routes and TCP
auto-tuning through Windows. The local tuning levels are 0 (Disabled), 1
(Highly restricted), 2 (Restricted), 3 (Normal), and 4 (Experimental).
`wifi` reads the current default-route Wi-Fi adapter if Windows identifies one.
Missing readings are reported as `null`; they don't mean the connection is down.
Link speeds are negotiated rates, not a speed test.

These commands do not send probes, read IP addresses or Wi-Fi names, or change
settings. Ping, DNS and HTTPS checks, public IP, traffic sampling, repairs,
startup, and scheduled maintenance remain in the tray app. The console tool
currently builds from source; the installer and portable release still contain
the tray app only.
