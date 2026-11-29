#requires -Version 7.0
param([string]$VcVarsPath, [switch]$TestStartup, [switch]$TestIp, [switch]$TestTraffic, [switch]$TestDiagnostics, [switch]$TestCli)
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
$build = Join-Path $PSScriptRoot 'build'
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
    $compiler = (Get-Command cl.exe -CommandType Application).Source
    $resourceCompiler = (Get-Command rc.exe -CommandType Application).Source
    & $resourceCompiler /nologo "/fo$build\resources.res" resources.rc
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Push-Location -LiteralPath $build
    try {
        $networkLibraries = @('iphlpapi.lib', 'wbemuuid.lib', 'ole32.lib', 'oleaut32.lib', 'ws2_32.lib',
            'winhttp.lib', 'windowsapp.lib', 'wlanapi.lib')
        & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
            "$src\main.cpp" "$src\network.cpp" "$src\maintenance.cpp" "$src\dns_compare.cpp" "$src\adapter_tuning.cpp" "$src\tcp_tuning.cpp" "$src\vpn_advice.cpp" "$build\resources.res" /Fe:LinkSteady.exe /link `
            /SUBSYSTEM:WINDOWS /MACHINE:X64 /MANIFEST:NO /INCREMENTAL:NO /OPT:REF /OPT:ICF `
            user32.lib shell32.lib crypt32.lib taskschd.lib advapi32.lib dnsapi.lib @networkLibraries
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
            "$src\cli.cpp" "$src\network.cpp" /Fe:LinkSteadyCli.exe /link `
            /SUBSYSTEM:CONSOLE /MACHINE:X64 /INCREMENTAL:NO /OPT:REF /OPT:ICF @networkLibraries
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        if ($TestCli) {
            & "$PSScriptRoot\tests\Test-LinkSteadyCli.ps1" -ExePath "$build\LinkSteadyCli.exe"
        }
        if ($TestStartup) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\startup-fixture.cpp" "$src\maintenance.cpp" /Fe:LinkSteadyStartupFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /INCREMENTAL:NO user32.lib shell32.lib ole32.lib oleaut32.lib crypt32.lib taskschd.lib advapi32.lib
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyStartupFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestIp) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\ip-address-fixture.cpp" "$src\network.cpp" /Fe:LinkSteadyIpFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /INCREMENTAL:NO @networkLibraries
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyIpFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestTraffic) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\traffic-fixture.cpp" "$src\network.cpp" /Fe:LinkSteadyTrafficFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /INCREMENTAL:NO @networkLibraries
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyTrafficFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        if ($TestDiagnostics) {
            & $compiler /nologo /std:c++20 /W4 /WX /O1 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN `
                "$PSScriptRoot\tests\diagnostics-fixture.cpp" "$src\network.cpp" /Fe:LinkSteadyDiagnosticsFixture.exe /link `
                /SUBSYSTEM:CONSOLE /MACHINE:X64 /INCREMENTAL:NO @networkLibraries
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
            & .\LinkSteadyDiagnosticsFixture.exe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        }
        exit 0
    } finally { Pop-Location }
} finally { Pop-Location }
