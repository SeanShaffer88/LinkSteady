#requires -Version 7.0
param([Parameter(Mandatory)][string] $Source)
$ErrorActionPreference = 'Stop'
$content = Get-Content -LiteralPath $Source -Raw
$enrollment = [regex]::Match($content, '(?s)LR"ENROLL\((.*?)\)ENROLL";').Groups[1].Value.Replace("`r", '')
$repair = [regex]::Match($content, '(?s)LR"PS\((.*?)\)PS";').Groups[1].Value.Replace("`r", '')
$tokens = $null
$errors = $null
$null = [System.Management.Automation.Language.Parser]::ParseInput($enrollment, [ref]$tokens, [ref]$errors)
if ($errors -or !$enrollment -or !$repair) { throw 'Could not read the embedded scripts.' }
$registration = '(?m)^ *\$null = \$folder\.RegisterTaskDefinition\(\$name, \$task, 18, ''S-1-5-18'', \$null, 5, \$sddl\)$'
$disable = '(?m)^ *\$existing\.Enabled = \$false$'
$deletion = '(?m)^ *\$folder\.DeleteTask\(\$name, 0\)$'
if ([regex]::Matches($enrollment, $registration).Count -ne 1 -or
    [regex]::Matches($enrollment, $disable).Count -ne 1 -or
    [regex]::Matches($enrollment, $deletion).Count -ne 1) { throw 'Unexpected task write boundary.' }
$replacement = @'
    [xml]$xml = $task.XmlText
    if ($xml.Task.Principals.Principal.UserId -ne 'S-1-5-18' -or
        $xml.Task.Triggers.TimeTrigger.Repetition.Interval -ne 'PT5M' -or
        $null -ne $xml.Task.Triggers.TimeTrigger.Repetition.Duration -or
        $xml.Task.Triggers.TimeTrigger.StartBoundary -notlike '*Z' -or
        $xml.Task.Settings.ExecutionTimeLimit -ne 'PT30S' -or
        $xml.Task.Settings.MultipleInstancesPolicy -ne 'IgnoreNew' -or
        $xml.Task.Settings.StartWhenAvailable -ne 'true' -or
        ($xml.Task.Settings.WakeToRun -and $xml.Task.Settings.WakeToRun -ne 'false') -or
        $xml.Task.Settings.DisallowStartIfOnBatteries -ne 'false' -or
        $xml.Task.Settings.StopIfGoingOnBatteries -ne 'false' -or
        $xml.Task.Settings.AllowStartOnDemand -ne 'false' -or
        $xml.Task.Actions.Exec.Command -ne $psPath -or
        $xml.Task.Actions.Exec.Arguments -cne $repairArguments -or
        $xml.Task.Actions.Exec.WorkingDirectory -ne $system) { exit 41 }
    $null = $folder.RegisterTaskDefinition($name, $task, 1, 'S-1-5-18', $null, 5, $sddl)
    if ($null -eq (Find-ExactName)) { exit 0 }
    exit 42
'@
$validation = [regex]::Replace($enrollment, $registration, [Text.RegularExpressions.MatchEvaluator]{ param($match) $replacement })
$validation = [regex]::Replace($validation, $disable, "    throw 'Disable sentinel reached'")
$validation = [regex]::Replace($validation, $deletion, "    throw 'Delete sentinel reached'")
$validation = $validation.Replace('catch { exit 31 }','catch { [Console]::Error.WriteLine($_.ToString()); exit 31 }')
$taskName = 'LinkSteady-Validation-' + [Guid]::NewGuid().ToString('N')
$guard = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($repair))
$validation = @"
`$name = '$taskName'
`$uri = '\$taskName'
`$description = 'LinkSteady inert validation'
`$source = 'LinkSteady'
`$enable = `$true
`$repairArguments = '-NoLogo -NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand $guard'
$validation
"@
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($validation))
$system = [Environment]::SystemDirectory
& "$system/WindowsPowerShell/v1.0/powershell.exe" -NoLogo -NoProfile -NonInteractive -EncodedCommand $encoded
$code = $LASTEXITCODE
if ($code -ne 0) { throw "Windows Task Scheduler validation-only operation exited $code." }
[pscustomobject]@{validationOnlyExit=$code;taskPersisted=$false;repairExecuted=$false} | ConvertTo-Json
