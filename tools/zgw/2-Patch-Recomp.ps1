# Step 2: patches TotK Recomp so it accepts ZGW's code plugin, and makes the game rebuild itself at its next start.
#
#   powershell -ExecutionPolicy Bypass -File .\2-Patch-Recomp.ps1 -Game "<TotK Recomp folder>"
#   powershell -ExecutionPolicy Bypass -File .\2-Patch-Recomp.ps1 -Game "<TotK Recomp folder>" -Restore
#
# It replaces two files in <Game>\build-kit (runtime\plugin_init.c and tools\exefs_plugins.py), keeps the previous ones as
# .orig next to them, and clears the two cache files that would stop the rebuild. -Restore puts the original files back.
# Nothing else in the game folder is changed.
#
# Supported releases: stock 0.5.1+889da4e7, and the SLOPPY ADDITIONS fork (1.x-custom+<commit>). Both carry the same two
# build files, so the same patch applies.
#
# ToTK Recomp 0.5.2 and newer are NOT supported: 0.5.2 changed the two build files this patch replaces, so ZGW support covers the 0.5.1 line only (stock 0.5.1+889da4e7 and the SLOPPY ADDITIONS 1.x-custom builds made from it).
#
# The files are recognised in three states:
#   Orig  the untouched release file            -> backed up as .orig, then patched
#   Old   the file an earlier version of this tool wrote (1.2.1-era ZGW support) -> upgraded in place
#   New   the file this tool writes             -> nothing to do
# Anything else stops the script without changing a file.

param(
    [Parameter(Mandatory = $true)][string]$Game,
    [switch]$Restore
)
$ErrorActionPreference = 'Stop'
$Release = '0.5.1+889da4e7'
$ReleasePattern = '^\d+(\.\d+)+-custom(\+[0-9A-Fa-f]{7,})?$'
$ReleaseText = '0.5.1+889da4e7, or any SLOPPY ADDITIONS build (...-custom+...)'
$here = $PSScriptRoot
$files = @(
    @{ Rel = 'runtime\plugin_init.c';  Orig = 'c397268c9127f7d0192d126e272e04fce56dc5f6b1c528f038c31b01e313b452';
       Old  = 'b10d0f928fa4413e7f0efefb639a371968b4852f56060ddf09f2d6b24e249534';
       New  = 'b10d0f928fa4413e7f0efefb639a371968b4852f56060ddf09f2d6b24e249534';
       V13  = '4827ce1e0e72babbc058d9b9701109e0c08756af25f4d605654ca0ae41d647b1' },
    @{ Rel = 'tools\exefs_plugins.py'; Orig = '9a6f9df202ab7df77cc61f2a953b32eabaac895e1d6cf98955aad3456d60cc9c';
       Old  = 'b5971a3e759754b783482a2a647bd999544600e99777e3ea0c3adb92dea06e59';
       New  = '0d665cacaf4d86d6e507d18c96308bcd2586932df3100dc9a9438d51e1452df3';
       V13  = 'f4e18aa25e73b3012e8cbdd59016f63995e688bf996f37804b87b4e5386fd8c5' }
)
function Hash($p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }

$kit = Join-Path $Game 'build-kit'
$verFile = Join-Path $kit 'VERSION'
if (-not (Test-Path $verFile)) { Write-Host "No build-kit\VERSION in $Game. -Game must be the TotK Recomp folder (Windows)."; exit 1 }
$ver = (Get-Content $verFile -Raw).Trim()
if ($ver -ne $Release -and $ver -notmatch $ReleasePattern) {
    Write-Host "This patch is for TotK Recomp $ReleaseText; this install is $ver. Nothing was changed."
    exit 1
}

# SLOPPY ADDITIONS 1.3 is the 0.5.2 rebase: it already ships ZGW's plugin support for game 1.2.1, so nothing here is
# needed there. Its files are recognised and the script stops without touching them.
$shipped = 0
foreach ($f in $files) {
    if ($f.V13 -and (Hash (Join-Path $kit $f.Rel)) -eq $f.V13) { $shipped++ }
}
if ($shipped -eq $files.Count) {
    Write-Host 'This is SLOPPY ADDITIONS 1.3 (the 0.5.2 line): it already ships ZGW''s plugin support for game 1.2.1, so nothing was changed.'
    Write-Host 'ZGW on game 1.4.3 needs the 1.4.3 relocation support, which 1.3 does not carry yet.'
    exit 0
}

# Check every file first, change nothing until all are as expected
foreach ($f in $files) {
    $target = Join-Path $kit $f.Rel
    $h = Hash $target
    if ($Restore) {
        if ($h -eq $f.Orig) { $f.Skip = $true; continue }
        $bak = "$target.orig"
        if (-not (Test-Path $bak) -or (Hash $bak) -ne $f.Orig) { Write-Host "No original backup for $($f.Rel). Nothing was changed."; exit 1 }
    } else {
        if ($h -eq $f.New) { $f.Skip = $true; continue }
        if ($h -ne $f.Orig -and $h -ne $f.Old) {
            Write-Host "$($f.Rel) is neither the original $Release file nor the file this tool writes. If this install is 0.5.2 or newer, that is why: 0.5.2 changed these build files, and ZGW support covers the 0.5.1 line only. Nothing was changed."
            exit 1
        }
        if ((Hash (Join-Path $here "patch\$($f.Rel)")) -ne $f.New) { Write-Host "The patch copy of $($f.Rel) is damaged. Nothing was changed."; exit 1 }
    }
}

foreach ($f in $files) {
    $target = Join-Path $kit $f.Rel
    if ($f.Skip) { Write-Host "$($f.Rel): already $(if ($Restore) { 'original' } else { 'patched' })"; continue }
    if ($Restore) {
        Copy-Item -LiteralPath "$target.orig" -Destination $target -Force
        Write-Host "$($f.Rel): original restored"
    } else {
        # Keep a real original as .orig; an already-patched file's .orig is the original already.
        if ((Hash $target) -eq $f.Orig -or -not (Test-Path "$target.orig")) {
            Copy-Item -LiteralPath $target -Destination "$target.orig" -Force
        }
        Copy-Item -LiteralPath (Join-Path $here "patch\$($f.Rel)") -Destination $target -Force
        Write-Host "$($f.Rel): patched (original kept as $($f.Rel).orig)"
    }
}

# The plugin's last verdict and the "last rebuild failed" marker: without them the next start rebuilds
foreach ($c in 'plugins.status', 'rebuild.skip') {
    $p = Join-Path $Game "build-cache\$c"
    if (Test-Path $p) { Remove-Item -LiteralPath $p; Write-Host "Cleared build-cache\$c" }
}

Write-Host ""
if ($Restore) { Write-Host "Done. The next start rebuilds the game; ZGW's plugin will be refused again." }
else { Write-Host "Done. Start totk.exe: it rebuilds itself (several minutes), then ZGW's plugin should be accepted." }
