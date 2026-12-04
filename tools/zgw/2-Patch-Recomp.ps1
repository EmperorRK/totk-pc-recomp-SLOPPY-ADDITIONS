# Step 2 on its own: patches TotK Recomp so it accepts ZGW's code plugin, and makes the game rebuild itself at its next
# start. 1-Build-ZGW-Mod.ps1 already does this; run this when the build files need patching or restoring on their own.
#
#   powershell -ExecutionPolicy Bypass -File .\2-Patch-Recomp.ps1 -Game "<TotK Recomp folder>"
#   powershell -ExecutionPolicy Bypass -File .\2-Patch-Recomp.ps1 -Game "<TotK Recomp folder>" -Restore
#
# It replaces two files in <Game>\build-kit (runtime\plugin_init.c and tools\exefs_plugins.py), keeps the files the install
# had as .orig next to them, and clears the two cache files that would stop the rebuild. -Restore puts them back.
# Nothing else in the game folder is changed.
#
# Supported releases: stock 0.5.1+889da4e7, and the SLOPPY ADDITIONS fork (1.x-custom+<commit>). Both carry the same two
# build files, so the same patch applies.
#
# ToTK Recomp 0.5.2 and newer are NOT supported: 0.5.2 changed the two build files this patch replaces, so ZGW support covers the 0.5.1 line only (stock 0.5.1+889da4e7 and the SLOPPY ADDITIONS 1.x-custom builds made from it).
#
# The files are recognised in four states:
#   Original  the untouched release file                                -> kept as .orig, then patched
#   Outdated  the older ZGW patch the 1.3 line ships (the 1.2.1 checker) -> kept as .orig, then upgraded
#   Patched   the file this tool writes                                 -> nothing to do
#   Other     anything else                                             -> stops without changing a file

param(
    [Parameter(Mandatory = $true)][string]$Game,
    [switch]$Restore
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

$gamePath = ConvertTo-ZgwFullPath $Game
if (-not $gamePath -or -not (Test-Path -LiteralPath $gamePath -PathType Container)) { Write-Host "Not found: $Game"; exit 1 }
$kit = Join-Path $gamePath 'build-kit'
$verFile = Join-Path $kit 'VERSION'
if (-not (Test-Path -LiteralPath $verFile)) {
    Write-Host "No build-kit\VERSION in $gamePath. -Game must be the TotK Recomp folder (Windows)."
    exit 1
}
$ver = (Get-Content -LiteralPath $verFile -Raw).Trim()
if (-not (Test-ZgwRelease $ver)) {
    Write-Host ('This patch is for TotK Recomp ' + $script:ZgwSupportedText + '; this install is ' + $ver + '. Nothing was changed.')
    exit 1
}

$spec = Get-ZgwPatchSpec -ScriptRoot $PSScriptRoot

if ($Restore) {
    try {
        $result = Invoke-ZgwBuildPatch -Game $gamePath -Spec $spec -Log $log -Restore
    } catch {
        Write-Host ('x ' + $_.Exception.Message) -ForegroundColor Red
        exit 1
    }
    Write-Host ''
    if ($result -eq 'Restored') {
        Clear-ZgwBuildCache -Game $gamePath -Log $log
        Write-Host 'Done. The next start rebuilds the game; ZGW''s plugin will be refused again.' -ForegroundColor Green
    } else {
        Write-Host 'TotK Recomp''s build files were already the ones this install came with. Nothing was changed.' -ForegroundColor Green
    }
    exit 0
}

$state = Test-ZgwPatchState -Game $gamePath -Spec $spec
if ($state.Overall -eq 'Patched') {
    Write-Host 'TotK Recomp''s build files are already patched. Nothing was written, so build-cache\plugins.status was left alone: the last rebuild''s verdict still stands.'
    Write-Host 'Start totk.exe: it rebuilds the game, then ZGW''s plugin should be accepted.'
    exit 0
}
if ($state.Overall -eq 'Missing' -or $state.Overall -eq 'Unsupported') {
    Write-Host ('x ' + $state.Reason) -ForegroundColor Red
    exit 1
}

try {
    $result = Invoke-ZgwBuildPatch -Game $gamePath -Spec $spec -Log $log
} catch {
    Write-Host ('x ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
}
if ($result -eq 'AlreadyPatched') {
    Write-Host 'Nothing was written, so build-cache\plugins.status was left alone: the last rebuild''s verdict still stands.'
    exit 0
}

Clear-ZgwBuildCache -Game $gamePath -Log $log
Write-Host ''
if ($result -eq 'Upgraded') {
    Write-Host 'Done. The build files were upgraded from the older ZGW patch. Start totk.exe: it rebuilds itself (several minutes), then ZGW''s plugin should be accepted.' -ForegroundColor Green
} else {
    Write-Host 'Done. Start totk.exe: it rebuilds itself (several minutes), then ZGW''s plugin should be accepted.' -ForegroundColor Green
}
exit 0
