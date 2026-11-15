#requires -Version 7.0
param(
    [Parameter(Mandatory)]
    [string]$Version,
    [Parameter(Mandatory)]
    [string]$IsccPath,
    [Parameter(Mandatory)]
    [string]$OutputDirectory
)
$ErrorActionPreference = 'Stop'

if ($Version -cnotmatch '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-beta\.([1-9]\d*))?$') {
    throw 'Specify a release version such as 0.4.0 or 0.4.0-beta.2.'
}
$revision = if ($Matches[4]) { $Matches[4] } else { '0' }
$numericVersion = '{0}.{1}.{2}.{3}' -f $Matches[1], $Matches[2], $Matches[3], $revision
$exe = Get-Item -LiteralPath (Join-Path $PSScriptRoot 'build/LinkSteady.exe')
$readme = Join-Path $PSScriptRoot 'README.md'
$iscc = Get-Item -LiteralPath $IsccPath
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)

if ($iscc.Name -ine 'ISCC.exe') {
    throw 'Use a verified Inno Setup 7 ISCC.exe.'
}
$isccVersion = & $iscc.FullName --version
if ($LASTEXITCODE -ne 0 -or "$isccVersion" -notmatch '^7\.\d+\.\d+$') {
    throw 'Use a verified Inno Setup 7 ISCC.exe.'
}
if (Test-Path -LiteralPath $outputPath) {
    throw "The output directory already exists: $outputPath"
}

$versionInfo = $exe.VersionInfo
$fileVersion = '{0}.{1}.{2}.{3}' -f $versionInfo.FileMajorPart, $versionInfo.FileMinorPart,
    $versionInfo.FileBuildPart, $versionInfo.FilePrivatePart
if ($versionInfo.OriginalFilename -cne 'LinkSteady.exe' -or
    $versionInfo.FileVersion -cne $Version -or $versionInfo.ProductVersion -cne $Version -or
    $fileVersion -cne $numericVersion -or $versionInfo.IsPreRelease -ne ($Version -clike '*-beta.*')) {
    throw "LinkSteady.exe version metadata does not match $Version. Rebuild from the matching source."
}

function Assert-X64Executable([byte[]]$Image, [string]$Name) {
    if ($Image.Length -lt 64 -or [BitConverter]::ToUInt16($Image, 0) -ne 0x5A4D) {
        throw "$Name is not a Windows executable."
    }
    $peOffset = [BitConverter]::ToInt32($Image, 0x3c)
    if ($peOffset -lt 64 -or $peOffset -gt ($Image.Length - 26) -or
        [BitConverter]::ToUInt32($Image, $peOffset) -ne 0x4550 -or
        [BitConverter]::ToUInt16($Image, $peOffset + 4) -ne 0x8664 -or
        [BitConverter]::ToUInt16($Image, $peOffset + 24) -ne 0x20B) {
        throw "$Name is not a Windows x64 executable."
    }
}

$image = [IO.File]::ReadAllBytes($exe.FullName)
Assert-X64Executable $image $exe.Name
$staging = [IO.Directory]::CreateTempSubdirectory('LinkSteady-Packaging-')
$payloadExe = Join-Path $staging.FullName 'LinkSteady.exe'
$payloadReadme = Join-Path $staging.FullName 'README.md'
$artifactBase = "LinkSteady-$Version-windows-x64"
$installerPath = Join-Path $outputPath "$artifactBase-Setup.exe"
$portablePath = Join-Path $outputPath "$artifactBase-Portable.zip"
$outputCreated = $false
try {
    [IO.File]::WriteAllBytes($payloadExe, $image)
    Copy-Item -LiteralPath $readme -Destination $payloadReadme
    $payloadHash = (Get-FileHash -LiteralPath $payloadExe).Hash
    $null = New-Item -ItemType Directory -Path $outputPath
    $outputCreated = $true
    $compilerArguments = @(
        "--output-dir=$outputPath"
        "--output-filename=$artifactBase-Setup"
        "--define=PayloadDir=$($staging.FullName)"
        "--define=PayloadHash=$payloadHash"
        "--define=ReleaseVersion=$Version"
        "--define=NumericVersion=$numericVersion"
        '--no-ide-signtools'
        (Join-Path $PSScriptRoot 'installer/LinkSteady.iss')
    )
    & $iscc.FullName @compilerArguments
    $isccExit = $LASTEXITCODE
    if ($isccExit -ne 0) {
        throw "Inno Setup compiler exited with code $isccExit."
    }
    $setup = Get-Item -LiteralPath $installerPath
    Assert-X64Executable ([IO.File]::ReadAllBytes($setup.FullName)) $setup.Name
    if ($setup.VersionInfo.ProductVersion.TrimEnd() -cne $Version) {
        throw "Installer product version '$($setup.VersionInfo.ProductVersion)' does not match $Version."
    }
    [IO.Compression.ZipFile]::CreateFromDirectory($staging.FullName, $portablePath)
    $zip = [IO.Compression.ZipFile]::OpenRead($portablePath)
    try {
        if ($zip.Entries.Count -ne 2 -or -not $zip.GetEntry('README.md') -or -not $zip.GetEntry('LinkSteady.exe')) {
            throw 'Portable ZIP content does not match the staged payload.'
        }
        $entry = $zip.GetEntry('LinkSteady.exe').Open()
        try {
            if ((Get-FileHash -InputStream $entry).Hash -ne $payloadHash) {
                throw 'The portable executable differs from the staged installer payload.'
            }
        }
        finally { $entry.Dispose() }
    }
    finally { $zip.Dispose() }
    Get-FileHash -LiteralPath $installerPath, $portablePath
}
catch {
    if ($outputCreated) {
        [IO.File]::Delete($installerPath)
        [IO.File]::Delete($portablePath)
        [IO.Directory]::Delete($outputPath)
    }
    throw
}
finally {
    [IO.File]::Delete($payloadExe)
    [IO.File]::Delete($payloadReadme)
    $staging.Delete()
}
