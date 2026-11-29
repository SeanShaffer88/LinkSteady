# Technical Audit And Improvements

This development audit covered every application source and header, the embedded Windows PowerShell operations, existing fixtures, build and packaging scripts, installer, metadata, and user documentation. New implementation code uses Windows APIs and the C++ standard library; no external runtime dependency was added.

## Changes

| Finding | Improvement |
| --- | --- |
| Opening the menu made five blocking Task Scheduler connections and could repeatedly enumerate its root. | One background snapshot shares the connection and enumeration. The menu uses the latest completed snapshot; it shows a checking state before the first result. Explicit changes still perform fresh ownership and removal checks. |
| A network change could be lost while the TCP query was running. | Refresh requests coalesce, obsolete results are rejected, and one replacement query reads the current connection state. |
| Background callbacks could outlive the tray window and callback-visible state. | Application-owned work and a synchronized completion gate prevent delivery after shutdown and drain running work before state destruction. Exceptions become unavailable results at operation boundaries. |
| An enabled task could have an unusable or altered schedule. | Ownership and schedule health are checked separately. Altered owned tasks remain removable. Unreadable information remains unavailable. |
| Verification required selecting separate switches and shared build output. | A single verification command uses an isolated scratch folder, bounded child execution, retained logs, and explicit opt-in for live local status reads. |
| No repository CI or explicit compiler security policy existed. | Windows CI runs offline fixtures. Builds enable supported Windows memory and control-flow protections and reject an insufficient SDK with an actionable message. |
| The older supported compiler rejected the large embedded adapter editor script. | Adjacent smaller literals preserve the original script while avoiding the compiler's per-literal size limit. |

The native work owner, completion gate, and refresh state are application support code with small interfaces. They do not form a new separately distributed library. The menu mockup is in [menu-status-mockup.svg](menu-status-mockup.svg).

## Preserved Boundaries

The audit found existing bounds and identity checks around IP responses, DHCP targets, adapter edits, and clipboard replacement. DNS comparison retains query state until its asynchronous completion. Provider help links are fixed HTTPS addresses, and VPN advice remains local guidance rather than a claim that every app is protected.

The five saved maintenance payloads remain unchanged. Their exact contents are part of the ownership checks used to recognize existing installations. Strengthening older TCP/RSS payloads requires an explicit compatibility design that still recognizes and removes known older tasks.

## Verification Limits

See [Verification](verification.md) for the commands, fixture boundaries, and retained evidence format. Offline success does not establish real VPN behavior, privileged repair, task execution, sign-in startup, installer lifecycle, or every driver/Windows version. The installed tray process is left running during development checks.

Closing the tray stops new work and closes result delivery immediately. Already-running Windows provider calls must finish before their state can be safely destroyed; an unresponsive provider can delay final process exit. Threads are never forcibly terminated.

## Sources For Platform Contracts

- [Windows thread-pool callback waiting](https://learn.microsoft.com/en-us/windows/win32/api/threadpoolapiset/nf-threadpoolapiset-waitforthreadpoolworkcallbacks)
- [Microsoft control-flow protection](https://learn.microsoft.com/en-us/cpp/build/reference/guard-enable-control-flow-guard)
- [Microsoft shadow-stack compatibility](https://learn.microsoft.com/en-us/cpp/build/reference/cetcompat)
- [Microsoft per-literal size limit](https://learn.microsoft.com/en-us/cpp/error-messages/compiler-errors-1/compiler-error-c2026)
- [GitHub Windows runner toolchain inventory](https://github.com/actions/runner-images/blob/main/images/windows/Windows2022-Readme.md)

These sources establish API and toolchain contracts. The implementation and fixtures were written for this repository rather than copied from their examples.
