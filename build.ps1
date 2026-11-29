#requires -Version 7.0
param([string]$VcVarsPath, [string]$OutputDirectory, [switch]$TestStartup, [switch]$TestIp, [switch]$TestTraffic, [switch]$TestDiagnostics, [switch]$TestCli, [switch]$TestBackground, [switch]$TestTaskSnapshot)
$ErrorActionPreference = 'Stop'
if (-not $VcVarsPath) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $install) { throw 'MSVC x64 tools were not found.' }
    $VcVarsPath = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
}
$VcVarsPath = (Get-Item -LiteralPath $VcVarsPath).FullName
if ([IO.Path]::GetExtension($VcVarsPath) -ne '.bat' -or $VcVarsPath -match '["%&^|<>\r\n]') {
    throw 'Use a trusted vcvars64.bat path without cmd metacharacters.'
}
$build = if ($OutputDirectory) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory) } else { Join-Path $PSScriptRoot 'build' }
$src = Join-Path $PSScriptRoot 'src'
$null = New-Item -Path $build -ItemType Directory -Force
Push-Location -LiteralPath $src
try {
    $envSetup = & "$env:SystemRoot\System32\cmd.exe" /d /c "call `"$VcVarsPath`" >nul && set"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    foreach ($line in $envSetup) {
        if ($line -match '^([^=]+)=(.*)$') {
            [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
        }
    }
    if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64' -or -not $env:WindowsSdkDir) {
        throw 'The setup did not select the x64 MSVC and Windows SDK environment.'
    }
    $sdkVersion = $null
    if (-not $env:WindowsSDKVersion -or -not [version]::TryParse($env:WindowsSDKVersion.TrimEnd('\'), [ref]$sdkVersion) -or
        $sdkVersion -lt [version]'10.0.26100.0') {
        throw 'LinkSteady requires Windows SDK 10.0.26100.0 or newer for Wi-Fi detail declarations. Select newer installed build tools with -VcVarsPath.'
    }
    $compiler = (Get-Command cl.exe -CommandType Application).Source
    $resourceCompiler = (Get-Command rc.exe -CommandType Application).Source
    & $resourceCompiler /nologo "/fo$build\resources.res" resources.rc
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Push-Location -LiteralPath $build
    try {
        $networkLibraries = @('iphlpapi.lib', 'wbemuuid.lib', 'ole32.lib', 'oleaut32.lib', 'ws2_32.lib',
            'winhttp.lib', 'windowsapp.lib', 'wlanapi.lib')
        # Compile common observer code once per invocation, with no persistent cache.
        & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
            /c "$src\network.cpp" "/Fo$build\network.obj"
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
            "$src\main.cpp" "$src\background_work.cpp" "$build\network.obj" "$src\maintenance.cpp" "$src\dns_compare.cpp" "$src\adapter_tuning.cpp" "$src\tcp_tuning.cpp" "$src\vpn_advice.cpp" "$build\resources.res" /Fe:LinkSteady.exe /link `
            /SUBSYSTEM:WINDOWS /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /MANIFEST:NO /INCREMENTAL:NO /OPT:REF /OPT:ICF `
            user32.lib shell32.lib crypt32.lib taskschd.lib advapi32.lib dnsapi.lib @networkLibraries
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
            "$src\cli.cpp" "$build\network.obj" /Fe:LinkSteadyCli.exe /link `
            /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO /OPT:REF /OPT:ICF @networkLibraries
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        if ($TestCli) {
            & "$PSScriptRoot\tests\Test-LinkSteadyCli.ps1" -ExePath "$build\LinkSteadyCli.exe"
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestStartup) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\startup-fixture.cpp" "$src\maintenance.cpp" /Fe:LinkSteadyStartupFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO user32.lib shell32.lib ole32.lib oleaut32.lib crypt32.lib taskschd.lib advapi32.lib
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyStartupFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestIp) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\ip-address-fixture.cpp" "$build\network.obj" /Fe:LinkSteadyIpFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO @networkLibraries
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyIpFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestTraffic) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\traffic-fixture.cpp" "$build\network.obj" /Fe:LinkSteadyTrafficFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO @networkLibraries
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyTrafficFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestDiagnostics) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\diagnostics-fixture.cpp" "$build\network.obj" /Fe:LinkSteadyDiagnosticsFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO @networkLibraries
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyDiagnosticsFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestBackground) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\background-fixture.cpp" "$src\background_work.cpp" /Fe:LinkSteadyBackgroundFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO user32.lib
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyBackgroundFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestTaskSnapshot) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /guard:cf /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\task-snapshot-fixture.cpp" "$src\maintenance.cpp" /Fe:LinkSteadyTaskSnapshotFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /guard:cf /CETCOMPAT /INCREMENTAL:NO user32.lib shell32.lib ole32.lib oleaut32.lib crypt32.lib taskschd.lib advapi32.lib
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyTaskSnapshotFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        exit 0
    } finally { Pop-Location }
} finally { Pop-Location }
