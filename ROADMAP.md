# LinkSteady roadmap

## Current state

LinkSteady is a Windows tray utility that checks connectivity and can change selected network settings. Its scheduled task can keep running after the tray app closes. The [verification guide](docs/verification.md) separates offline checks and read-only host checks from operations that still need Windows testing.

## Next checks

- In a disposable Windows test environment, verify what happens when the user declines enrollment, pauses the task, removes it, or uninstalls. Check Windows settings before and after each operation.
- Verify that the status display distinguishes a closed tray from a still-running task and tells users when a connection check contacts Microsoft.
- Measure before and after with the same connection and workload. Report no improvement or slower results as plainly as faster ones.
