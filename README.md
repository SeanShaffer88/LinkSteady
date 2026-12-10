# LinkSteady

A Windows tray tool that checks connectivity and adjusts selected network settings.

**On this page:** [Start here](#start-here) · [Guide](#help-and-reference)

## Start here

First run may request administrator approval for a recurring Windows task. It can change adapter settings, and performance gains are not guaranteed. See Pause and resume before trying it.

[Download and release notes](https://github.com/SeanShaffer88/LinkSteady/releases/tag/v0.10.0)

The Windows task can keep running after you close the tray app. The connection check contacts Microsoft. Read the pause and removal steps if you want to stop it.

## Help and reference

<details>
<summary>Usage and troubleshooting</summary>

LinkSteady is a small Windows app that lives beside the clock. It sets up and maintains a set of proven Windows network tweaks on its own. It works to keep your download and upload speeds as good as this PC and connection allow.

There is nothing to configure. You install it, approve one Windows prompt, and it does the rest.

Your internet speed also depends on your provider, router, signal, and the site you use. These tweaks help some connections more than others.

## Download and start

Get the latest release from [GitHub Releases](https://github.com/SeanShaffer88/LinkSteady/releases/latest). Each release has two Windows downloads.

- **Installer EXE** installs LinkSteady for your Windows account and adds a Start menu shortcut. If LinkSteady is already running, the installer closes it silently and updates it in place. The last setup screen offers three choices: a desktop shortcut, start at sign-in, and launch now.
- **Portable ZIP** lets you extract the files to a folder and run `LinkSteady.exe` directly.

LinkSteady supports 64-bit Windows 10 and Windows 11. The installer uses `%LOCALAPPDATA%\Programs\LinkSteady`. The downloads are unsigned.

## What happens on first run

LinkSteady turns on **Start with Windows** for your account, unless you turned that choice off on the installer's last screen — the installer choice is respected, and you can change it later in the tray menu. Then Windows asks once for administrator approval. Approving installs one scheduled task named `LinkSteady-AutoOptimize`.

That task runs as SYSTEM when you sign in, and again every five minutes. Each run takes at most 60 seconds. It applies the tweaks below and puts back any that Windows or another program changed. It keeps working even when the tray app is closed.

If you cancel the approval prompt, nothing is installed. Open the tray menu and turn the optimizer on to try again.

## The tweaks

The task applies and maintains all of these. A setting your organization controls through policy is skipped and left alone.

| Tweak | Why |
| --- | --- |
| TCP auto-tuning set to Normal | Lets Windows adjust how much data it accepts at once, which keeps downloads fast. |
| Receive Side Scaling on | Shares incoming network work across processor cores. |
| Receive Segment Coalescing on | Groups incoming data so the processor does less work per download. |
| Task Offload on | Lets the network adapter handle some processing work itself. |
| ECN on | Lets compatible network equipment signal congestion early, which can cut delay. |
| TCP heuristics off | Stops Windows from second-guessing the auto-tuning setting above. |
| TCP timestamps on | Helps Windows measure round-trip time and spot lost data sooner. |
| Nagle's algorithm off on the active connection | Sends small pieces of data right away instead of waiting to group them. This cuts delay for games and calls. |
| Network throttling index removed | Stops Windows from holding back network traffic while it plays media. |
| System responsiveness set to full network priority | Gives network traffic the processor time it needs during games and calls. |
| Energy Efficient Ethernet off | Stops the wired adapter from sleeping between bursts, which can add delay. |
| Green Ethernet off | Turns off an adapter power-saving feature that can slow a wired link. |
| Adapter power saving off | Keeps the adapter fully awake while it is in use. |
| Interrupt moderation off | Makes the adapter hand work to the processor right away instead of batching it. This can raise processor use a little. |

The four adapter tweaks apply only when your driver offers the setting. Only the off value is used, and each change is read back to confirm it saved. An adapter restart or a PC restart may be needed before a saved adapter value takes effect. Windows handles that on its own schedule; LinkSteady never restarts your adapter.

## DNS

LinkSteady never changes your DNS servers. Automatic DNS switching is off and stays off.

## Automatic repairs

The tray app checks the connection about every two minutes. The check pings your router, looks up a website name, and makes a secure request to Microsoft.

If a check fails, LinkSteady repairs on its own, one step at a time:

1. Clear the DNS cache, so Windows looks up names fresh.
2. Renew the DHCP lease, so the router hands this PC a fresh address.
3. Run the optimizer task again, so every tweak is re-applied.

It climbs one step only when a later check still fails. It never asks you anything. The tray menu shows what the last repair did, and **Copy Diagnostics** includes it too.

## The tray menu

The menu is short on purpose.

- **Status lines** show the TCP setting, your local link rates, and whether the optimizer is on. Local link rates are the speed between your PC and your router or switch. They are not your internet speed.
- **Check now** re-reads the TCP setting and link rates.
- **Check Connection**, **Wi-Fi Details**, and **Check Latency** are read-only reports. They change nothing.
- **Copy Diagnostics** copies a summary for a support person. It includes your local IP addresses and Wi-Fi network name.
- **Optimizer** is one switch. On is the default. Turn it off to pause.
- **Start with Windows** is on by default.
- **Exit LinkSteady** closes the tray app. The scheduled task keeps running.

## Pause and resume

Turn **Optimizer** off in the tray menu and approve the Windows prompt. LinkSteady removes the scheduled task and puts back any DNS servers an earlier version recorded. The other tweaks stay as they are. A small marker file in the `data` folder remembers the pause, so LinkSteady does not reinstall the task at the next sign-in.

Turn **Optimizer** back on to resume. One approval prompt installs the task again.

## Privacy

The connection check contacts `www.microsoft.com`. The latency check contacts Cloudflare at `1.1.1.1`. Those services can see the public IP address of your connection.

Everything else uses local Windows information only.

## Remove LinkSteady

Pause the optimizer first, so its scheduled task is removed. Then remove the installed copy from Windows **Installed apps**, or delete the portable folder. Updating never needs this: running the newer installer closes a running copy on its own and updates it in place.

If the app is already gone, open Task Scheduler as administrator, find `LinkSteady-AutoOptimize`, check that its action runs `LinkSteady.exe --run-optimizer`, and delete it. Older versions used the task names `LinkSteady-AutoRepair`, `LinkSteady-AutoRSS`, `LinkSteady-AutoRSC`, `LinkSteady-AutoOffload`, and `LinkSteady-AutoECN`. Remove those too if they are still there.

## Release verification

Windows CI builds the app and runs the offline test suite for every change. The build on a real Windows PC, the one-time approval prompt, the scheduled task runs, and the repairs have not been verified on a live machine for this release. Windows runtime is Unverified.

</details>

<details>
<summary>Build, tests and automation</summary>

## Build from source

You need PowerShell 7, Microsoft's 64-bit C++ build tools, and Windows SDK 10.0.26100.0 or newer. Run this from the source folder.

```powershell
pwsh -NoProfile -File ./build.ps1
```

For development checks, run `pwsh -NoProfile -File ./verify.ps1`. It builds in a temporary folder and runs isolated tests. See [Verification](https://github.com/SeanShaffer88/LinkSteady/blob/main/docs/verification.md) for options and limits.

To create the two release downloads, use Inno Setup 7 and a new output folder.

```powershell
pwsh -NoProfile -File ./package.ps1 -Version 0.9.0 -IsccPath 'C:\Program Files\Inno Setup 7\ISCC.exe' -OutputDirectory ./out/0.9.0
```

</details>
