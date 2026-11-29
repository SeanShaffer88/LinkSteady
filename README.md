# LinkSteady

LinkSteady is a small Windows app that stays beside the clock. It helps you check your connection, find problems, adjust supported network settings, and keep selected settings enabled.

Your internet speed also depends on your provider, router, signal, and the website you use. Changes can help some connections and workloads more than others.

## Download and start

Get the latest release from [GitHub Releases](https://github.com/SeanShaffer88/LinkSteady/releases/latest). Each release has two Windows downloads.

- **Installer EXE** installs LinkSteady for your Windows account and adds a Start menu shortcut.
- **Portable ZIP** lets you extract the files to a folder and run `LinkSteady.exe` directly.

LinkSteady supports 64-bit Windows 10 and Windows 11. The installer uses `%LOCALAPPDATA%\Programs\LinkSteady`. The downloads are unsigned.

Open LinkSteady, then select its pulse icon beside the clock. Check the hidden icons if needed. Choose **Exit LinkSteady** to close it. Opening the app again keeps the existing copy running. The icon returns if Windows restarts the taskbar.

When you exit, the icon closes and new background work stops. Windows reads already running may need to finish before the process fully exits. Wait for that process to finish before opening another copy.

## Check your connection

| Menu item | What it does |
| --- | --- |
| **Check now** | Refreshes the Windows setting that lets downloads adjust to the connection. The menu shows the last reading and the connection rates reported by your adapter. |
| **Check Connection** | Checks whether your router replies, Windows can find a website by name, and a secure request reaches Microsoft. Results show each step separately. |
| **Wi-Fi Details** | Shows signal strength, the radio band, channel, and reported send/receive connection rates when your driver provides them. Reading these details requires no location access. |
| **Check Latency** | Sends up to five small checks each to your router and Cloudflare. Shows the middle, fastest, and slowest reply times, plus missing replies. |
| **Measure adapter traffic (5 sec)** | Measures how much data passed through your active adapter during five seconds. |

The reported connection rate describes the link between your PC and network equipment. The five-second sample shows traffic already using that link. Neither reading is an internet speed test. A router can ignore a check while other internet traffic works. LinkSteady asks you to repeat a measurement if Windows reports a connection change during it.

## Copy information for help

- **Copy local IP address** copies the address Windows uses for your active connection.
- **Copy public IP address** asks before contacting ipify, then copies the internet address seen by that service.
- **Copy Diagnostics** copies the current connection summary, the last Windows download-setting reading, and your latest connection check. Choose **No** to leave out IP addresses and your Wi-Fi name. Choose **Yes** to include available addresses and the Wi-Fi name for that copy. An address assigned to your PC can sometimes be visible on the internet.

Copy Diagnostics uses the latest saved check. Run Check Connection again if you need a fresh result. If another app changes your clipboard during a lookup, LinkSteady leaves that newer content in place.

## Repair a connection

These actions ask before making a change. Windows may also ask for administrator approval.

- **Restore TCP auto-tuning to Normal** turns Windows' automatic adjustment of how much data it accepts at once back on when it is disabled. LinkSteady checks the setting before and after changing it. Settings controlled by your organization stay under its control.
- **Flush Windows DNS cache** clears saved website-address lookups when you need Windows to look them up again.
- **Renew IPv4 DHCP lease** asks your router to renew the address for the active adapter. LinkSteady checks that the adapter still matches your selection. Your connection may drop briefly.
- **Open Windows proxy settings** opens the Windows page for connections that pass through a work or other network service.
- **Open Windows network settings** opens Windows' main network page.

## Adjust network settings

Open **Network Optimization** in the tray menu.

**Adapter Advanced Settings** opens an editor for your active network adapter. It offers values supported by the installed driver and asks before applying a change. The editor checks the selected adapter and value again, then reads back the saved setting.

| Available option | What to consider |
| --- | --- |
| Energy Efficient Ethernet | Saves power when a wired connection is quiet. Turning it off can reduce power-saving delays and increase power use. |
| Interrupt moderation | Groups incoming work before asking the processor to handle it. Turning it off may reduce delay and increase processor use. |
| Receive and transmit buffers | Hold incoming and outgoing data briefly. Larger values use more memory and can add waiting time. |
| Speed and duplex | Choose a supported wired connection mode. Automatic negotiation is the usual choice. Forced settings must match your router or switch. |
| Roaming | Controls how readily Wi-Fi moves between access points. A low setting can keep a weak connection for longer. |
| Preferred band | Chooses which Wi-Fi radio band the driver prefers, when the driver offers this setting. Signal and router support still matter. |

The editor shows only supported choices. **Restore Opening Value** returns a selected setting to the value it had when you opened that editor. Windows or your driver may need an adapter restart before a saved change takes effect. You choose when to restart it.

**TCP Options (ECN and Heuristics)** opens two Windows connection controls. ECN lets compatible network equipment signal congestion. Scaling heuristics let Windows adapt its automatic receiving adjustment for compatibility. Choose a control, select Enabled or Disabled, and confirm. LinkSteady checks that your organization does not control the profile and reads back the new value. Record the old value so you can return to it in the same editor.

**Enable Receive Side Scaling** lets compatible adapters share incoming network work across processor cores. LinkSteady enables it only when Windows reports it disabled, then confirms the setting.

**Compare DNS Response Times** compares how quickly your current website-address service, Cloudflare, and Google answer the same three public website names. It shows the number of answers and the middle response time. You can then use Windows settings to choose a service.

## Maintain settings automatically

These options start off. Each requires your confirmation and administrator approval.

| Menu option | What Windows maintains | Check schedule |
| --- | --- | --- |
| **Automatically repair TCP auto-tuning** | Re-enables automatic receiving adjustment when it is disabled and your organization does not control it. | About one minute after enabling, then every five minutes. |
| **Maintain Receive Side Scaling** | Re-enables sharing incoming network work across processor cores when Windows reports it disabled. | About one minute after enabling, then every 15 minutes. |
| **Maintain Receive Segment Coalescing** | Re-enables grouping incoming data to reduce processing work. This can help large downloads but may increase delay. | About one minute after enabling, then every 15 minutes. |
| **Maintain Hardware Offload** | Re-enables letting compatible network hardware handle some work. Effects depend on the adapter and VPN driver; a saved change may need an adapter or PC restart. | About one minute after enabling, then every 15 minutes. |
| **Maintain Congestion Signaling (ECN)** | Re-enables congestion signals on the Windows Internet profile when your organization does not control it. Benefits depend on support along the connection path, including a VPN. | About one minute after enabling, then every 15 minutes. |

Each option creates its own Windows scheduled task. The checks use local Windows settings and briefly start Windows PowerShell. They keep working after you close LinkSteady. Turning an option off removes its task after Windows confirms removal. The current Windows setting stays in place, and a check already running may finish.

The tray reads maintenance status in the background and shows the latest completed result. You may see a checking message at first; reopen the menu for the updated result. A disabled task or an altered schedule is marked as needing attention and can still be removed. Before changing a task, LinkSteady checks it again.

## Manage Windows bandwidth and apps

The **Windows Bandwidth and Device Settings** menu opens the Windows pages for limiting update downloads, managing background and startup apps, choosing DNS and metered-connection settings, and finding optional driver updates. The controls you see depend on your Windows version, apps, and driver.

**Start with Windows** starts the tray app for your account when you sign in. Windows' Startup Apps page can also allow or block it. Turn this option off before moving a portable copy, then turn it back on from the new location.

## Privacy

Connection checks ask before sending requests. Check Connection contacts `www.microsoft.com`. Check Latency contacts Cloudflare at `1.1.1.1`. DNS comparison looks up `www.microsoft.com`, `www.cloudflare.com`, and `www.iana.org` through your configured service, Cloudflare (`1.1.1.1`), and Google (`8.8.8.8`). Public-IP copying contacts `api64.ipify.org`. Those services can see the connecting public IP address; address-lookup services also receive the names being checked.

The Wi-Fi details, local-IP copy, saved diagnostics, and scheduled maintenance use local Windows information. Secure connection checks and public-IP lookups connect directly, so a network that requires a proxy may block them.

## Update, move, or remove

Exit LinkSteady before installing, updating, or uninstalling. Remove an installed copy from Windows **Installed apps**. The uninstaller clears the startup entry when it points to that installed copy.

Before removing a copy, turn off its automatic repair and maintenance options to remove their scheduled tasks. Portable and installed copies share these machine-wide tasks. If the app is already gone, open Task Scheduler as administrator, inspect the description and Windows PowerShell action, and remove the matching LinkSteady task.

The task names are `LinkSteady-AutoRepair`, `LinkSteady-AutoRSS`, `LinkSteady-AutoRSC`, `LinkSteady-AutoOffload`, and `LinkSteady-AutoECN`. If a future release changes a task's saved instructions, turn that option off with the old app before enabling it in the new app.

After turning off **Maintain Congestion Signaling (ECN)** and confirming task removal, use **TCP Options (ECN and Heuristics)** to return ECN to Disabled if that was your previous choice. Turning maintenance off alone keeps the current value.

After turning off **Maintain Hardware Offload** and confirming task removal, an administrator can return that setting to Disabled with the following Windows PowerShell command. A restart may be needed before the saved change takes effect.

```powershell
Set-NetOffloadGlobalSetting -TaskOffload Disabled
```

## VPN connection advice

Open **VPN Connection Advice** and choose General or your provider. LinkSteady reads which network adapter Windows would use for two example destinations, including routes that send only part of your traffic through a VPN. It also shows the packet size limit and the adapter's interface preference. The report sends no connection checks and reads no IP addresses or Wi-Fi names.

Windows routing information alone cannot establish whether a VPN protects every app. Some providers use filtering that this view cannot show. Confirm protection and split-tunnel choices inside the VPN app.

- **NordVPN** explains where to review NordLynx.
- **Proton VPN** points to WireGuard and VPN Accelerator.
- **ExpressVPN** explains Automatic/Lightway choices and the split-tunneling restrictions of Lightway Turbo.
- **Mullvad** suggests nearby servers and checking packet-size changes with support.
- **Surfshark** points to WireGuard and nearby server choices.

The provider views offer to open official help after you choose Yes. They do not change the provider's configuration. Keep protection features and provider DNS choices managed in the VPN app. Check Latency now uses Windows' selected path to its public destination, including a selected VPN adapter, and stops if that selected adapter changes. DNS comparison explicitly contacts the selected public resolvers and can be blocked by provider rules; it does not change your VPN's DNS settings.

## Release verification

Six regression fixtures, seven embedded-script checks, read-only Windows status checks, and Windows CI passed for the reliability improvements. The 0.8.1 build and package contents are checked before publication. Live VPN behavior, administrator-approved repairs, sign-in startup, and installer installation, updates, and removal were not reverified for this release. Sign-out was skipped.

## Build from source

For development checks, run `pwsh -NoProfile -File ./verify.ps1`. It builds in a temporary folder, runs isolated regression fixtures, and saves logs. Live Windows status checks require `-ReadOnlyHost`; network repairs and sign-out are excluded. See [Verification](https://github.com/SeanShaffer88/LinkSteady/blob/main/docs/verification.md) for options and limits, and the [technical audit](https://github.com/SeanShaffer88/LinkSteady/blob/main/docs/technical-audit.md) for architecture changes and remaining limits.

You need PowerShell 7, Microsoft's 64-bit C++ build tools, and Windows SDK 10.0.26100.0 or newer. Run this from the source folder.

```powershell
pwsh -NoProfile -File ./build.ps1
```

The build also creates `build/LinkSteadyCli.exe`, a command-line tool for reading connection and Wi-Fi status as JSON. Its commands are `status --json` and `wifi --json`. It reads local information without sending connection checks or changing settings. The portable ZIP includes the tray app and README. The installer installs the tray app. The command-line tool is available from a source build.

To create the two release downloads, use Inno Setup 7 and a new output folder.

```powershell
pwsh -NoProfile -File ./package.ps1 -Version 0.8.1 -IsccPath 'C:\Program Files\Inno Setup 7\ISCC.exe' -OutputDirectory ./out/0.8.1
```
