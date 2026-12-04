# Step 1: builds <TotK Recomp folder>\mods\ZGW from TKMM's export of ZGW.
#
#   powershell -ExecutionPolicy Bypass -File .\1-Build-ZGW-Mod.ps1 -Source "<TKMM export folder>" -Game "<TotK Recomp folder>"
#
# -Source is the folder TKMM exported to. It may be the title folder itself (the one holding RomfsLiteEX or romfs and
# exefs) or a folder above it: <Source>\atmosphere\contents\0100F2C0115B6000, <Source>\contents\0100F2C0115B6000 and
# <Source>\0100F2C0115B6000 are searched too, so any emulator's layout works.
#
# What it does:
#   - romfs: TKMM's RomfsLiteEX export (split folders TKMM001, TKMM002, ...) is merged into one romfs folder, which is
#     what TotK Recomp reads. A plain romfs or romfslite export is copied as it is.
#   - exefs: copied, except UltraCam's plugin, which TotK Recomp refuses (and that would keep the whole mod off).
# Nothing in the source folder is changed.

param(
    [Parameter(Mandatory = $true)][string]$Source,
    [Parameter(Mandatory = $false)][string]$Game,
    [switch]$DetectOnly,   # only say which game update the merge is for, then stop
    [string]$Name = 'ZGW'
)
$ErrorActionPreference = 'Stop'
$Title = '0100F2C0115B6000'
if (-not (Test-Path -LiteralPath $Source)) { Write-Host "Not found: $Source"; exit 1 }
if (-not $DetectOnly -and -not (Test-Path -LiteralPath $Game)) { Write-Host "Not found: $Game"; exit 1 }
$Source = (Resolve-Path -LiteralPath $Source).Path.TrimEnd('\')
if ($Game) { $Game = (Resolve-Path -LiteralPath $Game).Path.TrimEnd('\') }

if (-not $DetectOnly -and -not (Test-Path (Join-Path $Game 'totk.exe'))) { Write-Host "No totk.exe in $Game. -Game must be the TotK Recomp folder."; exit 1 }

# Find the title folder inside -Source
$root = $null
foreach ($c in @($Source, (Join-Path $Source "atmosphere\contents\$Title"), (Join-Path $Source "contents\$Title"),
                 (Join-Path $Source $Title))) {
    if ((Test-Path (Join-Path $c 'RomfsLiteEX')) -or (Test-Path (Join-Path $c 'romfs')) -or
        (Test-Path (Join-Path $c 'romfslite')) -or (Test-Path (Join-Path $c 'exefs'))) { $root = $c; break }
}
if (-not $root) { Write-Host "No RomfsLiteEX, romfs or exefs folder found in $Source (or its $Title folder)."; exit 1 }
Write-Host "Using TKMM export in $root"

# Which game update this merge is for. The exefs .ips name is a build id and settles it; ZGW's Product numbers are the
# fallback (110 shader and 121 RSDB for 1.2.1, 140 and 143 for 1.4.3). The mod only loads on the update it was merged for.
$buildIds = @{ '9B4E43650501A4D4' = '1.2.1'; '277178B7DBA1B6D4' = '1.4.3'; '5CB42B1CF25469FB' = '1.4.2' }
$products = @{ '110' = '1.2.1'; '121' = '1.2.1'; '140' = '1.4.3'; '143' = '1.4.3' }
$buildId = ''; $product = ''
$exefsDir = Join-Path $root 'exefs'
if (Test-Path -LiteralPath $exefsDir -PathType Container) {
    $ips = @(Get-ChildItem -LiteralPath $exefsDir -File -Filter '*.ips' -ErrorAction SilentlyContinue | Select-Object -First 1)
    if ($ips.Count -and $ips[0].Name -match '^([0-9A-Fa-f]{16})') { $buildId = $Matches[1].ToUpperInvariant() }
}
foreach ($part in @('RomfsLiteEX', 'romfs', 'romfslite')) {
    $dir = Join-Path $root $part
    if (-not (Test-Path -LiteralPath $dir -PathType Container)) { continue }
    $shader = @(Get-ChildItem -LiteralPath $dir -Recurse -File -Filter 'material.Product.*.bfsha.zs' -ErrorAction SilentlyContinue | Select-Object -First 1)
    if ($shader.Count -and $shader[0].Name -match 'Product\.(\d+)\.') { $product = $Matches[1]; break }
    if (-not $product) {
        $any = @(Get-ChildItem -LiteralPath $dir -Recurse -File -Filter '*.Product.*.*' -ErrorAction SilentlyContinue | Select-Object -First 1)
        if ($any.Count -and $any[0].Name -match '\.Product\.(\d+)\.') { $product = $Matches[1] }
    }
    if ($product) { break }
}
$mergeUpdate = ''
if ($buildId -and $buildIds.ContainsKey($buildId)) { $mergeUpdate = $buildIds[$buildId] }
elseif ($product -and $products.ContainsKey($product)) { $mergeUpdate = $products[$product] }
if ($mergeUpdate) {
    Write-Host "This merge is for game update $mergeUpdate (build id '$buildId', product number '$product')."
} else {
    Write-Host "This merge does not name a game update this tool knows (build id '$buildId', product number '$product'); ZGW's files are made per update, so check what you merged for in TKMM."
}
if ($DetectOnly) { exit 0 }

$dst = Join-Path $Game "mods\$Name"
if (Test-Path $dst) { Write-Host "$dst already exists. Delete or rename it, then run this again."; exit 1 }
$romfs = Join-Path $dst 'romfs'
New-Item -ItemType Directory -Force $romfs | Out-Null

function Copy-Tree($from, $to, $seen, $label) {
    $n = 0; $dup = 0
    foreach ($f in Get-ChildItem -LiteralPath $from -Recurse -File) {
        $rel = $f.FullName.Substring($from.Length).TrimStart('\')
        $key = $rel.ToLowerInvariant()
        if ($seen.ContainsKey($key)) {
            $dup++
            Write-Host "  conflict: $rel is in $($seen[$key]) and $label; kept the one from $($seen[$key])"
            continue
        }
        $seen[$key] = $label
        $target = Join-Path $to $rel
        $dir = Split-Path $target
        if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force $dir | Out-Null }
        Copy-Item -LiteralPath $f.FullName -Destination $target
        $n++
    }
    return @($n, $dup)
}

$seen = @{}; $files = 0; $conflicts = 0
$lite = Join-Path $root 'RomfsLiteEX'
if (Test-Path $lite) {
    foreach ($part in Get-ChildItem -LiteralPath $lite -Directory | Sort-Object Name) {
        Write-Host "Merging RomfsLiteEX\$($part.Name)..."
        $r = Copy-Tree $part.FullName $romfs $seen $part.Name
        $files += $r[0]; $conflicts += $r[1]
    }
}
foreach ($plain in 'romfs', 'romfslite') {
    $p = Join-Path $root $plain
    if (Test-Path $p) {
        Write-Host "Copying $plain..."
        $r = Copy-Tree $p $romfs $seen $plain
        $files += $r[0]; $conflicts += $r[1]
    }
}

# exefs: every file but UltraCam's plugin (a subsdk naming UltraCam and not ZGW)
$ex = Join-Path $root 'exefs'
$plugins = 0
if (Test-Path $ex) {
    $exDst = Join-Path $dst 'exefs'
    New-Item -ItemType Directory -Force $exDst | Out-Null
    foreach ($f in Get-ChildItem -LiteralPath $ex -File) {
        if ($f.Name -like 'subsdk*') {
            $text = [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($f.FullName))
            if ($text.Contains('UltraCam') -and -not $text.Contains('ZGW')) {
                Write-Host "Left out exefs\$($f.Name) (UltraCam: TotK Recomp cannot run it)"
                continue
            }
            if ($text.Contains('ZGW')) { $plugins++ }
        }
        Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $exDst $f.Name)
    }
}

# cheats, if the export has any
$ch = Join-Path $root 'cheats'
if (Test-Path $ch) { Copy-Item -LiteralPath $ch -Destination (Join-Path $dst 'cheats') -Recurse }

Write-Host ""
Write-Host "Done: $files files in mods\$Name\romfs, $conflicts conflicts."
if (-not $plugins) { Write-Host "WARNING: no ZGW plugin (exefs\subsdk*) was found. Is ZGW enabled in TKMM's profile?" }
Write-Host "Next: run 2-Patch-Recomp.ps1."
