#requires -Version 7.0
param([Parameter(Mandatory)][string] $Source)
$ErrorActionPreference = 'Stop'
$scriptText = [regex]::Match((Get-Content -LiteralPath $Source -Raw), '(?s)L?R"OPT\((.*?)\)OPT";').Groups[1].Value
if (!$scriptText) { throw 'Embedded optimizer payload not found.' }
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseInput($scriptText, [ref]$tokens, [ref]$errors)
if ($errors) { throw ($errors | Out-String) }
# Every system write goes through one guarded helper or one named call site,
# each followed by a readback in the same section.
$boundaries = @{
    'Set-CimInstance' = 1
    'Set-NetAdapterAdvancedProperty' = 1
    'Set-DnsClientServerAddress' = 1
    'Set-ItemProperty' = 2
}
foreach ($name in $boundaries.Keys) {
    $count = [regex]::Matches($scriptText, [regex]::Escape($name)).Count
    if ($count -ne $boundaries[$name]) { throw "Unexpected $name write boundary: $count." }
}
foreach ($required in @('AutoTuningLevelGroupPolicy', 'Readback failed', 'exit 22',
        'NetworkThrottlingIndex', 'SystemResponsiveness', 'TcpNoDelay', 'TcpAckFrequency',
        'ReceiveSideScaling', 'ReceiveSegmentCoalescing', 'TaskOffload', 'EcnCapability',
        'ScalingHeuristics', 'Timestamps', '0.8')) {
    if ($scriptText -notmatch [regex]::Escape($required)) { throw "Optimizer payload is missing: $required" }
}
[pscustomobject]@{payloadParsed=$true;writeBoundaries=$boundaries} | ConvertTo-Json
