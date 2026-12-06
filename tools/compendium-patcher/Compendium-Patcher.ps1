#requires -Version 5.1
<#
.SYNOPSIS
  Compendium Patcher for ZGW - rebuild the ZGW companion app from an older portable exe.

.DESCRIPTION
  The older portable exe supplies the Electron runtime. Its old app.asar is removed, and the
  current ZGW companion app.asar is packed into a new portable exe with electron-builder.
  The result is a complete new portable build, not a delta patch.

.PARAMETER OldExe
  The ZGW portable exe, 1.0.7 or 1.0.8, e.g. Zelda-Gone-Wild-1.0.8-portable-x64.exe.
  Both ship Electron 44.11.5 and give the same result.

.PARAMETER AppAsar
  The current companion app's app.asar, e.g.
  zgw-complete-map\dist-out\win-unpacked\resources\app.asar.

.PARAMETER OutDir
  Directory for the finished portable exe. Defaults to out\ next to this script.

.PARAMETER WorkDir
  Scratch directory. A unique run folder is created inside it. Defaults to %TEMP%.

.PARAMETER BuildTools
  Folder containing electron-builder's node_modules\.bin\electron-builder.cmd, or the
  electron-builder.cmd itself. Defaults to searching PATH.

.PARAMETER ProductName
  Product name written into the new exe.

.PARAMETER AppId
  Windows application id written into the new exe.

.PARAMETER NameSuffix
  Text appended to the old exe's base name for the finished file.
  Defaults to -plus-map-features.

.PARAMETER Icon
  .ico for the new exe. Defaults to dist\favicon.ico read from AppAsar.

.PARAMETER ElectronVersion
  Electron version used by the old runtime. Defaults to 44.11.5.

.PARAMETER KeepWork
  Keep the extracted runtime and generated electron-builder config for inspection.

.EXAMPLE
  .\Compendium-Patcher.ps1 `
    -OldExe "C:\Users\Ryan\Downloads\Zelda-Gone-Wild-1.0.8-portable-x64.exe" `
    -AppAsar "C:\Users\Ryan\.gemini\antigravity\scratch\zgw-complete-map\dist-out\win-unpacked\resources\app.asar" `
    -BuildTools "C:\Users\Ryan\.gemini\antigravity\scratch\zgw-complete-map\build-tools"
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $OldExe,

    [Parameter(Mandatory = $true)]
    [string] $AppAsar,

    [string] $OutDir,
    [string] $WorkDir,
    [string] $BuildTools,
    [string] $ProductName = "Zelda Gone Wild - Complete Map",
    [string] $AppId = "com.zgw.completemap",
    [string] $NameSuffix = "-plus-map-features",
    [string] $Icon,
    [string] $ElectronVersion = "44.11.5",
    [switch] $KeepWork
)

$ErrorActionPreference = "Stop"
$ScriptRoot = $PSScriptRoot

if (-not $OutDir) { $OutDir = Join-Path $ScriptRoot "out" }
elseif (-not [IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path (Get-Location) $OutDir }
if (-not $WorkDir) { $WorkDir = Join-Path $env:TEMP "zgw-compendium-patcher" }

function Read-AsarEntry {
    param(
        [Parameter(Mandatory = $true)][string] $Path,
        [Parameter(Mandatory = $true)][string] $EntryPath
    )
    $fs = [IO.File]::OpenRead($Path)
    try {
        $reader = New-Object IO.BinaryReader($fs)
        $null = $reader.ReadUInt32()
        $headerSize = $reader.ReadUInt32()
        $null = $reader.ReadUInt32()
        $jsonSize = $reader.ReadUInt32()
        $header = [Text.Encoding]::UTF8.GetString($reader.ReadBytes([int] $jsonSize)) | ConvertFrom-Json
        $node = $header
        foreach ($segment in $EntryPath.Split("/")) {
            if (-not $segment) { continue }
            $property = $node.files.PSObject.Properties[$segment]
            if (-not $property) { throw "The app.asar has no $EntryPath entry (missing $segment)." }
            $node = $property.Value
        }
        if ($node.unpacked) { throw "The app.asar entry $EntryPath is unpacked; this tool expects a packed file." }
        $fs.Position = 8 + [int64] $headerSize + [int64] $node.offset
        return ,$reader.ReadBytes([int] $node.size)
    }
    finally {
        $fs.Dispose()
    }
}

function Find-SevenZip {
    $command = Get-Command 7z.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    foreach ($candidate in @("C:\Program Files\7-Zip\7z.exe", "C:\Program Files (x86)\7-Zip\7z.exe")) {
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    throw "7-Zip (7z.exe) is required to unpack the old portable exe. Install 7-Zip or put 7z.exe on PATH."
}

function Find-ElectronBuilder {
    param([string] $BuildTools)
    $candidates = New-Object System.Collections.Generic.List[string]
    if ($BuildTools) {
        if (Test-Path -LiteralPath $BuildTools -PathType Leaf) {
            $candidates.Add((Resolve-Path -LiteralPath $BuildTools).Path)
        }
        else {
            $candidates.Add((Join-Path $BuildTools "node_modules\.bin\electron-builder.cmd"))
            $candidates.Add((Join-Path $BuildTools "electron-builder.cmd"))
            $candidates.Add((Join-Path $BuildTools "node_modules\.bin\electron-builder"))
        }
    }
    foreach ($name in @("electron-builder.cmd", "electron-builder")) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if ($command) { $candidates.Add($command.Source) }
    }
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    throw "electron-builder was not found. Pass -BuildTools with the folder that contains node_modules\.bin\electron-builder.cmd (for example the zgw-complete-map build-tools folder)."
}

foreach ($required in @($OldExe, $AppAsar)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Required file not found: $required" }
}
$OldExe = (Resolve-Path -LiteralPath $OldExe).Path
$AppAsar = (Resolve-Path -LiteralPath $AppAsar).Path
if ($Icon) {
    if (-not (Test-Path -LiteralPath $Icon)) { throw "Icon not found: $Icon" }
    $Icon = (Resolve-Path -LiteralPath $Icon).Path
}

if (-not $NameSuffix) { throw "-NameSuffix cannot be empty." }
if (-not $NameSuffix.StartsWith("-")) { $NameSuffix = "-$NameSuffix" }
$oldBaseName = [IO.Path]::GetFileNameWithoutExtension($OldExe)
if ($oldBaseName -match "(?i)-portable-x64$") {
    $artifactName = ($oldBaseName -replace "(?i)-portable-x64$", "") + $NameSuffix + "-portable-x64.exe"
}
else {
    $artifactName = $oldBaseName + $NameSuffix + ".exe"
}
if ([string]::Equals($artifactName, [IO.Path]::GetFileName($OldExe), [StringComparison]::OrdinalIgnoreCase)) {
    throw "The output name would be the same as the input exe. Choose a different -NameSuffix."
}

$sevenZip = Find-SevenZip
$builder = Find-ElectronBuilder -BuildTools $BuildTools

New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null
$runName = "run-" + (Get-Date -Format "yyyyMMdd-HHmmss") + "-" + ([guid]::NewGuid().ToString("N").Substring(0, 6))
$runDir = Join-Path $WorkDir $runName
New-Item -ItemType Directory -Force -Path $runDir | Out-Null
$success = $false

try {
    Write-Host "ZGW Compendium Patcher" -ForegroundColor Cyan
    Write-Host "Reading $AppAsar ..." -ForegroundColor Cyan
    $packageBytes = Read-AsarEntry -Path $AppAsar -EntryPath "package.json"
    $package = [Text.Encoding]::UTF8.GetString($packageBytes) | ConvertFrom-Json
    $version = [string] $package.version
    if (-not $version) { throw "The app.asar package.json has no version." }

    $iconPath = $Icon
    if (-not $iconPath) {
        foreach ($candidate in @("dist/favicon.ico", "favicon.ico")) {
            try {
                $iconBytes = Read-AsarEntry -Path $AppAsar -EntryPath $candidate
                if ($iconBytes -and $iconBytes.Length -gt 6) {
                    $iconPath = Join-Path $runDir "app.ico"
                    [IO.File]::WriteAllBytes($iconPath, $iconBytes)
                    break
                }
            }
            catch { }
        }
    }

    Write-Host "Unpacking $OldExe ..." -ForegroundColor Cyan
    $sfxDir = Join-Path $runDir "sfx"
    & $sevenZip x $OldExe "-o$sfxDir" -y | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "7-Zip could not unpack the old portable exe (exit $LASTEXITCODE)." }

    $appArchive = Get-ChildItem -LiteralPath $sfxDir -Recurse -File -Filter "app-64.7z" |
        Sort-Object Length -Descending | Select-Object -First 1
    if (-not $appArchive) {
        throw "No app-64.7z payload found inside the old exe. Is it an electron-builder portable build?"
    }

    $runtimeDir = Join-Path $runDir "electron-old"
    & $sevenZip x $appArchive.FullName "-o$runtimeDir" -y | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "7-Zip could not unpack the app-64.7z payload (exit $LASTEXITCODE)." }

    # The old runtime carries its own app.asar; the new payload replaces it.
    $oldAsar = Join-Path $runtimeDir "resources\app.asar"
    if (Test-Path -LiteralPath $oldAsar) { Remove-Item -LiteralPath $oldAsar -Force }
    $oldAsarUnpacked = Join-Path $runtimeDir "resources\app.asar.unpacked"
    if (Test-Path -LiteralPath $oldAsarUnpacked) { Remove-Item -LiteralPath $oldAsarUnpacked -Recurse -Force }

    # electron-builder expects the stock runtime's electron.exe name.
    $rootExes = @(Get-ChildItem -LiteralPath $runtimeDir -File -Filter "*.exe" |
        Where-Object { $_.Length -gt 100MB })
    if ($rootExes.Count -ne 1) {
        throw "Expected exactly one Electron executable in the old payload, found $($rootExes.Count)."
    }
    Rename-Item -LiteralPath $rootExes[0].FullName -NewName "electron.exe"

    $projectDir = Join-Path $runDir "project"
    New-Item -ItemType Directory -Force -Path $projectDir | Out-Null
    Copy-Item -LiteralPath $AppAsar -Destination (Join-Path $projectDir "app.asar") -Force

    $win = [ordered]@{
        target = @(@{ target = "portable"; arch = @("x64") })
    }
    if ($iconPath) { $win["icon"] = $iconPath }

    $config = [ordered]@{
        directories = @{ output = (Join-Path $runDir "out") }
        electronVersion = $ElectronVersion
        electronDist = $runtimeDir
        npmRebuild = $false
        asar = $true
        win = $win
        portable = @{
            artifactName = $artifactName
        }
        productName = $ProductName
        copyright = "Copyright © 2026 ZGW"
        appId = $AppId
    }
    $configPath = Join-Path $runDir "electron-builder-from-old.json"
    $config | ConvertTo-Json -Depth 10 | Set-Content -LiteralPath $configPath -Encoding UTF8

    Write-Host "Packing $version from the old runtime ..." -ForegroundColor Cyan
    Push-Location (Split-Path -Parent $builder)
    try {
        & $builder --win portable --x64 --projectDir $projectDir --config $configPath
        if ($LASTEXITCODE -ne 0) { throw "electron-builder failed (exit $LASTEXITCODE)." }
    }
    finally { Pop-Location }

    $builtExe = Get-ChildItem -LiteralPath (Join-Path $runDir "out") -File -Filter "*.exe" |
        Where-Object { $_.Length -gt 100MB } | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $builtExe) { throw "electron-builder finished without producing a portable exe." }

    $builtAsar = Join-Path $runDir "out\win-unpacked\resources\app.asar"
    if (Test-Path -LiteralPath $builtAsar) {
        $sourceHash = (Get-FileHash -LiteralPath $AppAsar -Algorithm SHA256).Hash
        $builtHash = (Get-FileHash -LiteralPath $builtAsar -Algorithm SHA256).Hash
        if ($sourceHash -ne $builtHash) { throw "Packaged app.asar does not match the input app.asar." }
    }

    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    $destination = Join-Path $OutDir $builtExe.Name
    Copy-Item -LiteralPath $builtExe.FullName -Destination $destination -Force
    $sha256 = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash
    $builtVersion = [string] (Get-Item -LiteralPath $destination).VersionInfo.FileVersion
    if ($builtVersion -and $builtVersion -ne $version) {
        Write-Warning "Built executable reports version $builtVersion, expected $version."
    }

    $success = $true
    Write-Host ""
    Write-Host "Built $destination" -ForegroundColor Green
    [pscustomobject]@{
        File = $destination
        Name = $artifactName
        Version = $version
        SizeMB = [math]::Round((Get-Item -LiteralPath $destination).Length / 1MB, 2)
        SHA256 = $sha256
        OldExe = $OldExe
        Runtime = "Electron $ElectronVersion (from the old exe)"
        AppAsar = $AppAsar
    } | Format-List
}
finally {
    if ($success -and -not $KeepWork) {
        Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    else {
        Write-Host "Work files kept at: $runDir" -ForegroundColor Yellow
    }
}
