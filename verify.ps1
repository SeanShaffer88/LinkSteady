#requires -Version 7.0
<#
.SYNOPSIS
Build and run isolated regression fixtures, retaining logs without changing network settings.
.PARAMETER ReadOnlyHost
Also exercise the console status commands against local Windows providers. Sends no probes.
.PARAMETER KeepArtifacts
Keep the unique scratch directory containing compiled applications and fixtures.
#>
[CmdletBinding()]
param(
    [string]$VcVarsPath,
    [string]$ScratchParent = [IO.Path]::GetTempPath(),
    [string]$ReportDirectory,
    [switch]$ReadOnlyHost,
    [switch]$KeepArtifacts,
    [ValidateRange(30,3600)][int]$TimeoutSeconds = 600
)
$ErrorActionPreference = 'Stop'
$runId = [Guid]::NewGuid().ToString('N')
$scratch = $null
$scratchCreated = $false
$checks = [Collections.Generic.List[object]]::new()
$exitCode = 1
$failure = $null
$report = $null
$reportCreated = $false
$started = [DateTime]::UtcNow.ToString('o')

function Invoke-Check([string]$Name, [string[]]$Arguments) {
    $stdoutPath = Join-Path $report "$Name.stdout.log"
    $stderrPath = Join-Path $report "$Name.stderr.log"
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = (Get-Process -Id $PID).Path
    $start.WorkingDirectory = $PSScriptRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    foreach ($argument in $Arguments) { $start.ArgumentList.Add($argument) }
    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $start
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $code = 125
    $outputComplete = $false
    $processStarted = $false
    $stdout = $null; $stderr = $null; $copies = $null
    $cancel = [Threading.CancellationTokenSource]::new()
    try {
        $stdout = [IO.File]::Create($stdoutPath)
        $stderr = [IO.File]::Create($stderrPath)
        if (-not $process.Start()) { throw "Could not start $Name." }
        $processStarted = $true
        # Stream directly to disk so timeout evidence survives an unfinished pipe.
        $copies = [Threading.Tasks.Task]::WhenAll([Threading.Tasks.Task[]]@(
            $process.StandardOutput.BaseStream.CopyToAsync($stdout, $cancel.Token),
            $process.StandardError.BaseStream.CopyToAsync($stderr, $cancel.Token)))
        if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
            $code = 124
        } else {
            $code = $process.ExitCode
            $remaining = [Math]::Max(1, $TimeoutSeconds * 1000 - [int]$watch.ElapsedMilliseconds)
            $outputComplete = $copies.Wait($remaining)
            if (-not $outputComplete) { $code = 124 }
        }
        if ($code -eq 124) {
            if (-not $process.HasExited) {
                try { $process.Kill($true) } catch { Write-Warning "Could not stop $Name immediately." }
                $null = $process.WaitForExit(5000)
            }
            $cancel.Cancel()
            $process.StandardOutput.Dispose()
            $process.StandardError.Dispose()
        }
    } finally {
        if ($processStarted -and -not $process.HasExited) {
            try { $process.Kill($true); $null = $process.WaitForExit(5000) } catch { }
        }
        $cancel.Cancel()
        if ($copies -and -not $copies.IsCompleted) {
            # A descendant may outlive its parent and keep inherited pipes open.
            $process.StandardOutput.Dispose()
            $process.StandardError.Dispose()
            try { $null = $copies.Wait(5000) } catch { }
        }
        if ($stdout) { $stdout.Dispose() }
        if ($stderr) { $stderr.Dispose() }
        $cancel.Dispose()
        $watch.Stop()
        $process.Dispose()
        $checks.Add([ordered]@{
            name = $Name; executable = $start.FileName; arguments = $Arguments
            exitCode = $code; elapsedMs = $watch.ElapsedMilliseconds; outputComplete = $outputComplete
            stdout = $stdoutPath; stderr = $stderrPath
        })
    }
    Write-Host "$Name exited $code."
    if ($code -ne 0) { throw "$Name failed with exit code $code. See $report." }
}
try {
    $parent = Get-Item -LiteralPath $ScratchParent
    if (-not $parent.PSIsContainer -or $parent.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'ScratchParent must be an existing ordinary directory.'
    }
    $parentPath = [IO.Path]::TrimEndingDirectorySeparator($parent.FullName)
    $scratch = Join-Path $parentPath "LinkSteady-Verify-$runId"
    if (Test-Path -LiteralPath $scratch) { throw 'The unique scratch directory already exists.' }
    $null = New-Item -ItemType Directory -Path $scratch
    $scratchCreated = $true
    if (-not $ReportDirectory) { $ReportDirectory = Join-Path $PSScriptRoot "runs/verify-$runId" }
    $report = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($ReportDirectory)
    if ($report.Equals($scratch, [StringComparison]::OrdinalIgnoreCase) -or
        $report.StartsWith($scratch + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'ReportDirectory must be outside the disposable scratch directory.'
    }
    if (Test-Path -LiteralPath $report) { throw 'Use a new ReportDirectory so previous evidence is preserved.' }
    $ancestor = [IO.Directory]::GetParent($report)
    while ($ancestor) {
        if ($ancestor.Exists -and $ancestor.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw 'ReportDirectory must not pass through a linked directory.'
        }
        $ancestor = $ancestor.Parent
    }
    $null = New-Item -ItemType Directory -Path $report
    $reportCreated = $true

    # Parse every tracked script before executing the explicitly selected suite.
    $parseErrors = @()
    foreach ($script in @('build.ps1','package.ps1','verify.ps1') + @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot 'tests') -Filter '*.ps1' -File | ForEach-Object FullName)) {
        $scriptPath = if ([IO.Path]::IsPathRooted($script)) { $script } else { Join-Path $PSScriptRoot $script }
        $tokens = $null; $errors = $null
        $null = [Management.Automation.Language.Parser]::ParseFile($scriptPath, [ref]$tokens, [ref]$errors)
        $parseErrors += $errors
    }
    if ($parseErrors.Count) { throw ($parseErrors | Out-String) }
    $checks.Add([ordered]@{name='powershell_syntax'; exitCode=0})

    $payloads = @{
        'maintenance.cpp' = @('PS','RSS','OFFLOAD','ECN','ENROLL')
        'adapter_tuning.cpp' = @('EDITOR')
        'tcp_tuning.cpp' = @('TCP')
    }
    $payloadCount = 0
    foreach ($file in $payloads.Keys) {
        $source = Get-Content -LiteralPath (Join-Path $PSScriptRoot "src/$file") -Raw
        foreach ($delimiter in $payloads[$file]) {
            $literal = 'LR"' + $delimiter + '\(((?:(?!\)' + $delimiter + '"' + ').)*)\)' + $delimiter + '"'
            if ($delimiter -eq 'EDITOR') {
                # Adjacent C++ literals form one script; validate the declaration
                # before joining so a missing or unrelated fragment fails closed.
                $definition = [regex]::Matches($source,
                    '(?s)constexpr\s+wchar_t\s+kEditor\[\]\s*=\s*((?:' + $literal + '\s*)+);')
                if ($definition.Count -ne 1) { throw "Expected one adjacent $delimiter script definition in $file." }
                $matches = [regex]::Matches($definition[0].Groups[1].Value, '(?s)' + $literal)
                if ($matches.Count -ne 3) { throw 'Expected all three adapter editor script fragments.' }
            } else {
                $matches = [regex]::Matches($source, '(?s)' + $literal + ';')
                if ($matches.Count -ne 1) { throw "Expected exactly one $delimiter payload in $file." }
            }
            $scriptText = ($matches | ForEach-Object { $_.Groups[1].Value }) -join ''
            $tokens = $null; $errors = $null
            $null = [Management.Automation.Language.Parser]::ParseInput($scriptText, [ref]$tokens, [ref]$errors)
            if ($errors) { throw "Invalid embedded PowerShell in ${file}/${delimiter}: $($errors | Out-String)" }
            $payloadCount++
        }
    }
    $checks.Add([ordered]@{name='embedded_powershell_syntax'; exitCode=0; payloadCount=$payloadCount})
    $arguments = @('-NoLogo','-NoProfile','-File',(Join-Path $PSScriptRoot 'build.ps1'),
        '-OutputDirectory',(Join-Path $scratch 'build'),'-TestStartup','-TestIp','-TestTraffic',
        '-TestDiagnostics','-TestBackground','-TestTaskSnapshot')
    if ($VcVarsPath) { $arguments += @('-VcVarsPath',$VcVarsPath) }
    Invoke-Check 'offline_build_and_fixtures' $arguments
    if ($ReadOnlyHost) {
        Invoke-Check 'readonly_host_cli' @('-NoLogo','-NoProfile','-File',
            (Join-Path $PSScriptRoot 'tests/Test-LinkSteadyCli.ps1'),
            '-ExePath',(Join-Path $scratch 'build/LinkSteadyCli.exe'))
    }
    $exitCode = 0
} catch {
    $failure = $_.Exception.Message
    if ($checks.Count -and $checks[-1].exitCode -ne 0) { $exitCode = $checks[-1].exitCode }
    Write-Warning $failure
} finally {
    if ($scratchCreated -and -not $KeepArtifacts -and (Test-Path -LiteralPath $scratch)) {
        try {
            $target = Get-Item -LiteralPath $scratch
            $expected = [IO.Path]::GetFullPath((Join-Path $parentPath "LinkSteady-Verify-$runId"))
            if ($target.FullName -cne $expected -or $target.Parent.FullName -ine $parentPath -or
                $target.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Scratch cleanup boundary mismatch.' }
            Remove-Item -LiteralPath $target.FullName -Recurse -Force
        } catch {
            $exitCode = 1
            $failure = "Scratch cleanup failed: $($_.Exception.Message)"
            Write-Warning $failure
        }
    }
    if ($reportCreated) {
        [ordered]@{
            schemaVersion=1; startedUtc=$started; finishedUtc=[DateTime]::UtcNow.ToString('o')
            exitCode=$exitCode; error=$failure; checks=@($checks.ToArray())
            scratchDirectory=$scratch; artifactsRetained=[bool]$KeepArtifacts
            readOnlyHostChecks=[bool]$ReadOnlyHost
            networkSettingsChanged=$false; signOutPerformed=$false
        } | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $report 'result.json') -Encoding utf8
        Write-Host "Evidence: $report"
    }
}
exit $exitCode
