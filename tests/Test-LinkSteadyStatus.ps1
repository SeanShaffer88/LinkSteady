param([Parameter(Mandatory)][string]$ExePath)
$ErrorActionPreference = 'Stop'
$statusOutput = & $ExePath --status
if ($LASTEXITCODE -ne 0) { throw "The status command exited $LASTEXITCODE." }
$status = @{}
foreach ($line in $statusOutput) {
    if ($line -match '^([^=]+)=(.*)$') { $status[$Matches[1]] = $Matches[2] }
}
if ($status['version'] -notmatch '^\d+\.\d+\.\d+(?:-beta\.\d+)?$') { throw 'The status version is missing.' }
if ($status['optimizerTask'] -ne '\LinkSteady-AutoOptimize') { throw 'The status report names the wrong task.' }
if ($status['optimizerState'] -notin 'absent','on','disabled','foreign') { throw 'Invalid optimizer state.' }
if ($status['optimizerPaused'] -notin 'yes','no') { throw 'Invalid optimizer paused value.' }
if ($status['startup'] -notin 'off','on','foreign') { throw 'Invalid startup state.' }
foreach ($line in $statusOutput) {
    if ($line -match 'AutoRepair|AutoRSS|AutoRSC|AutoOffload|AutoECN') {
        throw 'A removed per-setting task appeared in the status report.'
    }
}
$checkOutput = & $ExePath --check
if ($LASTEXITCODE -notin 0, 2 -or @($checkOutput).Count -ne 1 -or
    $checkOutput -notmatch '^local=-?\d+ policy=-?\d+ effective=-?\d+$') {
    throw 'The read-only check command failed.'
}
Write-Host 'LinkSteady status checks passed.'
exit 0
