param([Parameter(Mandatory)][string]$ExePath)
$ErrorActionPreference = 'Stop'
$version = & $ExePath --version
if ($LASTEXITCODE -ne 0 -or $version -notmatch '^LinkSteady \d+\.\d+\.\d+(?:-beta\.\d+)?$') {
    throw 'The console version command failed.'
}
$statusOutput = & $ExePath status --json
if ($LASTEXITCODE -ne 0 -or @($statusOutput).Count -ne 1) { throw 'Expected one status JSON record.' }
$status = $statusOutput | ConvertFrom-Json -AsHashtable
if ($status.schema_version -ne 1 -or -not $status.Contains('tcp_auto_tuning')) {
    throw 'The status report is incomplete.'
}
foreach ($route in @($status.ipv4, $status.ipv6)) {
    if ($route.state -notin 'found','none','ambiguous','unavailable') { throw 'Invalid route state.' }
    if ($route.state -eq 'found' -and $route.medium -notin 'ethernet','wifi','virtual','other') {
        throw 'Invalid route medium.'
    }
}
$wifiOutput = & $ExePath wifi --json
if ($LASTEXITCODE -ne 0 -or @($wifiOutput).Count -ne 1) { throw 'Expected one Wi-Fi JSON record.' }
$wifi = $wifiOutput | ConvertFrom-Json -AsHashtable
if ($wifi.schema_version -ne 1 -or $wifi.default_route_family -notin $null,'ipv4','ipv6') {
    throw 'The Wi-Fi report is incomplete.'
}
foreach ($report in @($statusOutput, $wifiOutput)) {
    if ($report -match '"(?:ssid|wifi_name|address|local_ip|public_ip|alias|guid)"\s*:') {
        throw 'A personal identifier appeared in the JSON report.'
    }
}
$invalid = & $ExePath repair 2>$null
if ($LASTEXITCODE -ne 2 -or $invalid) { throw 'An unsupported command did not fail closed.' }
Write-Host 'LinkSteady console checks passed.'
exit 0
