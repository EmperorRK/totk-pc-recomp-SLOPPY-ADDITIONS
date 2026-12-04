# One action: builds <TotK Recomp folder>\mods\ZGW from TKMM's export of ZGW, patches TotK Recomp's two build files so it
# accepts ZGW's code, and clears the cache files that would stop the rebuild. Then start the game once.
#
#   powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Source "<TKMM export folder>" -Game "<TotK Recomp folder>"
#
# -Source is the folder TKMM exported to. It may be the title folder itself (the one holding RomfsLiteEX or romfs and
# exefs) or a folder above it: <Source>\atmosphere\contents\0100F2C0115B6000, <Source>\contents\0100F2C0115B6000 and
# <Source>\0100F2C0115B6000 are searched too, so any emulator's layout works.
#
# Check one install without changing anything (this is the one command that says whether that install can run ZGW):
#
#   powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Check "<TotK Recomp folder>"
#   powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Check -Game "<TotK Recomp folder>"
#
# Only say which game update the merge is for, then stop:
#
#   powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Source "<TKMM export folder>" -DetectOnly
#
# What it does:
#   - mods\ZGW is replaced in one step: the new copy is built next to the old one and swapped in only when it is complete,
#     so a failed run leaves the old mod working.
#   - romfs: TKMM's RomfsLiteEX export (split folders TKMM001, TKMM002, ...) is merged into one romfs folder, which is
#     what TotK Recomp reads. A plain romfs or romfslite export is copied as it is.
#   - exefs: copied, except UltraCam's and WiiXLaunch's plugins, which TotK Recomp refuses (and that would keep the whole
#     mod off).
#   - build files: the two files TotK Recomp builds its plugin support from are patched (the files the install had are
#     kept as .orig). An older ZGW patch is upgraded; a build file this tool does not know stops it without changing it.
#   - build-cache: plugins.status and rebuild.skip are cleared only when the code the build reads actually changed, so a
#     romfs-only update does not cost a rebuild and a run that changes nothing cannot disable a working mod.
# Nothing in the source folder is changed.

param(
    [string]$Source,
    [string]$Game,
    [switch]$Check,        # report whether that install can run ZGW, then stop
    [switch]$DetectOnly,   # only say which game update the merge is for, then stop
    [string]$Name = 'ZGW'
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'ZGW-Core.ps1')

function Write-ZgwConsoleMessage {
    param($Message)
    if (-not $Message) { return }
    switch ([string]$Message.Kind) {
        'error' { Write-Host ('x ' + $Message.Text) -ForegroundColor Red }
        'warn' { Write-Host ('! ' + $Message.Text) -ForegroundColor Yellow }
        'step' { Write-Host ('> ' + $Message.Text) -ForegroundColor Cyan }
        'progress' { }
        default { Write-Host ('  ' + $Message.Text) }
    }
}
$log = { param($Message) Write-ZgwConsoleMessage $Message }

if ($Check) {
    # "-Check <folder>" puts the folder in the first argument, so either spelling works.
    $target = $Game
    if (-not $target) { $target = $Source }
    if (-not $target) {
        Write-Host 'Usage: 1-Build-ZGW-Mod.ps1 -Check "<TotK Recomp folder>"'
        exit 2
    }
    $state = Get-ZgwInstallState -Game $target -Name $Name -ScriptRoot $PSScriptRoot
    foreach ($line in @(Format-ZgwInstallState -State $state)) { Write-Host $line }
    if ($state.Ok) { exit 0 }
    exit 1
}

if (-not $Source) {
    Write-Host 'Usage: 1-Build-ZGW-Mod.ps1 -Source "<TKMM export folder>" -Game "<TotK Recomp folder>"'
    Write-Host '       1-Build-ZGW-Mod.ps1 -Source "<TKMM export folder>" -DetectOnly'
    Write-Host '       1-Build-ZGW-Mod.ps1 -Check "<TotK Recomp folder>"'
    exit 2
}
if (-not (Test-Path -LiteralPath $Source)) { Write-Host "Not found: $Source"; exit 1 }
if (-not $DetectOnly -and -not $Game) {
    Write-Host 'Add -Game "<TotK Recomp folder>" (the one with totk.exe in it).'
    exit 2
}

try {
    if ($DetectOnly) {
        $inventory = Get-ZgwSourceInventory -Path $Source -Log $log
        $merge = $inventory.Merge
        $bits = @()
        if ($merge.BuildId) { $bits += ("build id '" + $merge.BuildId + "'") }
        if ($merge.Product) { $bits += ("product number '" + $merge.Product + "'") }
        if ($bits.Count -eq 0) { $bits += 'nothing in it names a game update' }
        $evidence = ($bits -join ', ')
        if ($merge.GameVersion) {
            Write-Host ('This merge is for game update ' + $merge.GameVersion + ' (' + $evidence + ').')
        } else {
            Write-Host ('This merge does not name a game update this tool knows (' + $evidence + '); ZGW''s files are made per update, so check what you merged for in TKMM.')
        }
        exit 0
    }

    $result = Invoke-ZgwInstall -Source $Source -Game $Game -Name $Name -Log $log -ScriptRoot $PSScriptRoot
    Write-Host ''
    Write-Host $result.Message -ForegroundColor Green
    foreach ($warning in $result.Warnings) { Write-Host ('! ' + $warning) -ForegroundColor Yellow }
    foreach ($skipped in $result.Skipped) {
        Write-Host ('  Left out ' + $skipped.Name + ': ' + $skipped.Reason)
    }

    # Then say what the install looks like now and what is left to do, so one command plus one game launch is the job.
    Write-Host ''
    $state = Get-ZgwInstallState -Game $Game -Name $Name -ScriptRoot $PSScriptRoot
    foreach ($line in @(Format-ZgwInstallState -State $state)) { Write-Host $line }
    if ($state.NextKind -eq 'fail') { exit 1 }
    exit 0
} catch {
    Write-Host ''
    Write-Host ('x ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
