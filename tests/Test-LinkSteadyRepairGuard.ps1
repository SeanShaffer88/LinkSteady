#requires -Version 7.0
param([Parameter(Mandatory)][string] $Source)
$ErrorActionPreference = 'Stop'
$scriptText = [regex]::Match((Get-Content -LiteralPath $Source -Raw), '(?s)LR"PS\((.*?)\)PS";').Groups[1].Value
if (!$scriptText) { throw 'Embedded repair payload not found.' }
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseInput($scriptText, [ref]$tokens, [ref]$errors)
if ($errors) { throw ($errors | Out-String) }
$write = '(?m)^\s*CimCmdlets\\Set-CimInstance -InputObject \$before\[0\] -Property @\{AutoTuningLevelLocal=\[byte\]3\}(?: -OperationTimeoutSec \d+)?\s*$'
if ([regex]::Matches($scriptText, $write).Count -ne 1 -or
    [regex]::Matches($scriptText, 'Set-CimInstance').Count -ne 1) { throw 'Unexpected write boundary.' }
$test = ([regex]::Replace($scriptText, $write, "    throw 'Write sentinel reached'")).Replace(
    'catch { exit 21 }', 'catch { [Console]::Error.WriteLine($_.ToString()); exit 21 }')
$filter = "SettingName = 'Internet'"
$state = Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetTCPSetting -Filter $filter
if ($state.AutoTuningLevelLocal -ne 3 -or $state.AutoTuningLevelGroupPolicy -ne 254 -or
    $state.AutoTuningLevelEffective -ne 0) { throw 'Expected a healthy live profile; no payload executed.' }
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($test))
$sys = [Environment]::SystemDirectory
& "$sys/WindowsPowerShell/v1.0/powershell.exe" -NoLogo -NoProfile -NonInteractive -EncodedCommand $encoded
$code = $LASTEXITCODE
$after = Get-CimInstance -Namespace root/StandardCimv2 -ClassName MSFT_NetTCPSetting -Filter $filter
$unchanged = $after.AutoTuningLevelLocal -eq 3 -and
    $after.AutoTuningLevelGroupPolicy -eq 254 -and $after.AutoTuningLevelEffective -eq 0
[pscustomobject]@{guardedPayloadExit=$code;expectedExit=20;hostUnchanged=$unchanged} | ConvertTo-Json
if ($code -ne 20 -or !$unchanged) { exit 1 }
exit 0
