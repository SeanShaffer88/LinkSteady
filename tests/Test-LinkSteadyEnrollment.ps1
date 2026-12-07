#requires -Version 7.0
param([Parameter(Mandatory)][string] $Source)
$ErrorActionPreference = 'Stop'
$content = Get-Content -LiteralPath $Source -Raw
$enrollment = [regex]::Match($content, '(?s)L?R"ENROLL\((.*?)\)ENROLL";').Groups[1].Value.Replace("`r", '')
$optimizer = [regex]::Match($content, '(?s)L?R"OPT\((.*?)\)OPT";').Groups[1].Value.Replace("`r", '')
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseInput($enrollment, [ref]$tokens, [ref]$errors)
if ($errors -or !$enrollment -or !$optimizer) { throw 'Could not read the embedded scripts.' }
$registration = '(?m)^ *\$null = \$folder\.RegisterTaskDefinition\(\$name, \$task, 18, ''S-1-5-18'', \$null, 5, \$sddl\)$'
$deletion = '(?m)^ *try \{ \$folder\.DeleteTask\(\$name, 0\) \}$'
if ([regex]::Matches($enrollment, $registration).Count -ne 1 -or
    [regex]::Matches($enrollment, $deletion).Count -ne 1 -or
    [regex]::Matches($enrollment, 'DeleteTask').Count -ne 1 -or
    [regex]::Matches($enrollment, '\$existing\.Enabled\s*=').Count -ne 0) { throw 'Unexpected task write boundary.' }
$replacement = @'
    [xml]$xml = $task.XmlText
    if ($xml.Task.Principals.Principal.UserId -ne 'S-1-5-18' -or
        $null -eq $xml.Task.Triggers.LogonTrigger -or
        $xml.Task.Triggers.TimeTrigger.Repetition.Interval -ne 'PT5M' -or
        $null -ne $xml.Task.Triggers.TimeTrigger.Repetition.Duration -or
        $xml.Task.Triggers.TimeTrigger.StartBoundary -notlike '*Z' -or
        $xml.Task.Settings.ExecutionTimeLimit -ne 'PT60S' -or
        $xml.Task.Settings.MultipleInstancesPolicy -ne 'IgnoreNew' -or
        $xml.Task.Settings.StartWhenAvailable -ne 'true' -or
        ($xml.Task.Settings.WakeToRun -and $xml.Task.Settings.WakeToRun -ne 'false') -or
        $xml.Task.Settings.DisallowStartIfOnBatteries -ne 'false' -or
        $xml.Task.Settings.StopIfGoingOnBatteries -ne 'false' -or
        $xml.Task.Settings.AllowStartOnDemand -ne 'false' -or
        $xml.Task.Actions.Exec.Command -ne $exePath -or
        $xml.Task.Actions.Exec.Arguments -cne $repairArguments -or
        $xml.Task.Actions.Exec.WorkingDirectory -ne $exeDir) { exit 41 }
    $null = $folder.RegisterTaskDefinition($name, $task, 1, 'S-1-5-18', $null, 5, $sddl)
    if ($null -eq (Find-ExactName)) { exit 0 }
    exit 42
'@
$validation = [regex]::Replace($enrollment, $registration, [Text.RegularExpressions.MatchEvaluator]{ param($match) $replacement })
$validation = [regex]::Replace($validation, $deletion, "    try { throw 'Delete sentinel reached' }")
$validation = $validation.Replace('catch { exit 31 }','catch { [Console]::Error.WriteLine($_.ToString()); exit 31 }')
$taskName = 'LinkSteady-Validation-' + [Guid]::NewGuid().ToString('N')
$validation = @"
`$name = '$taskName'
`$uri = '\$taskName'
`$description = 'LinkSteady inert validation'
`$source = 'LinkSteady'
`$exePath = 'C:\LinkSteadyValidation\LinkSteady.exe'
`$exeDir = 'C:\LinkSteadyValidation'
`$enable = `$true
`$repairArguments = '--run-optimizer'
$validation
"@
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($validation))
$system = [Environment]::SystemDirectory
& "$system/WindowsPowerShell/v1.0/powershell.exe" -NoLogo -NoProfile -NonInteractive -EncodedCommand $encoded
$code = $LASTEXITCODE
if ($code -ne 0) { throw "Windows Task Scheduler validation-only operation exited $code." }
[pscustomobject]@{validationOnlyExit=$code;taskPersisted=$false;optimizerExecuted=$false} | ConvertTo-Json
