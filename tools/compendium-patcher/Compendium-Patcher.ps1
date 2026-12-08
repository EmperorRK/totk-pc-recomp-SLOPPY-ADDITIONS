#requires -Version 5.1
<#
.SYNOPSIS
  Compendium Patcher for ZGW - turn your own ZGW 1.0.8 portable exe into the companion app's map edition.

.DESCRIPTION
  Double-click Compendium-Patcher.cmd and pick the ZGW 1.0.8 portable exe: the patcher unpacks that
  exe, applies the map edition's edits (payload\base.json) and own files (payload\files) to the app inside it,
  rebuilds the app archive, updates the archive hash the exe checks at start, installs the result and adds
  "ZGW Complete Map" shortcuts to the desktop and the Start menu.

  Nothing from the ZGW app, Zelda Dungeon or the game ships with the patcher: the app comes from the exe you pick.
  The base map shows the ZGW chests, your progress on them and the live position on the app's own map pictures.

  Optionally it adds:
  1. Zelda Dungeon's sharper map pictures and icons from a zip you download yourself from Zelda Dungeon's GitHub
     page (https://github.com/zeldadungeon/maps, Code > Download ZIP). The patcher never downloads them: they go
     from Zelda Dungeon to you, and into your own copy of the app.
  2. Full marker data (shrines, lightroots, koroks, caves, bubbulfrogs, bosses, 253 quests, 135 vanilla outfits
     with ZGW armor renames, 64,000+ Hyrule Compendium points, and save-file auto-tracking), built locally on your
     PC from that Zelda Dungeon zip and your own TotK Recomp game folder (romfs\romfs.bin + index.json).

  Run with no arguments it asks in file pickers and keeps its window open at the end, so a message stays readable.

.PARAMETER OldExe
  The ZGW 1.0.8 portable exe as ZGW publishes it, unchanged.

.PARAMETER MapPictures
  The zip of https://github.com/zeldadungeon/maps you downloaded (maps-develop.zip). Its Tears of the Kingdom map
  pictures and icons go into the app. Without it, and with -NoMapPictures, the app keeps its own map pictures.

.PARAMETER NoMapPictures
  Do not ask about the Zelda Dungeon map pictures or marker data.

.PARAMETER GameDir
  Your TotK Recomp install folder (holding romfs\romfs.bin and romfs\index.json). Used with -MapPictures to build
  the full marker, quest, outfit, compendium and save-tracking data on your PC. If mods\ZGW\romfs is present there,
  ZGW's renamed armor names are included too.

.PARAMETER NoMarkers
  Skip asking for your TotK Recomp folder when installing with -MapPictures (adds map pictures only).

.PARAMETER Lang
  Game message language to read from romfs (default: USen).

.PARAMETER InstallDir
  Where the map edition goes. Defaults to %LOCALAPPDATA%\Programs\ZGW Complete Map. A folder this patcher made
  before is replaced; any other non-empty folder is refused.

.PARAMETER NoShortcuts
  Skip the desktop and Start menu shortcuts.

.PARAMETER NoStart
  Do not start the map edition when it is installed.

.PARAMETER KeepWork
  Keep the unpacked files in %TEMP%\zgw-compendium-patcher for inspection.

.EXAMPLE
  .\Compendium-Patcher.ps1 -OldExe "$env:USERPROFILE\Downloads\ZGW-1.0.8-portable-x64.exe"

.EXAMPLE
  .\Compendium-Patcher.ps1 -OldExe "$env:USERPROFILE\Downloads\ZGW-1.0.8-portable-x64.exe" `
    -MapPictures "$env:USERPROFILE\Downloads\maps-develop.zip" -GameDir "D:\Games\TotK"
#>
[CmdletBinding()]
param(
    [string] $OldExe,
    [string] $MapPictures,
    [switch] $NoMapPictures,
    [string] $GameDir,
    [switch] $NoMarkers,
    [string] $Lang = 'USen',
    [string] $InstallDir,
    [switch] $NoShortcuts,
    [switch] $NoStart,
    [switch] $KeepWork
)

$ErrorActionPreference = 'Stop'
$ScriptRoot = $PSScriptRoot
$Interactive = -not $OldExe
$ProductName = 'ZGW Complete Map'
# The app's own exe inside the portable exe, found after unpacking: the one exe beside resources\app.asar.
$StockExeName = $null
# The file that marks an install folder as this patcher's, so a reinstall may replace it.
$InstallMarker = 'zgw-complete-map.install'

function Wait-ForClose {
    if ($Interactive) {
        Write-Host ''
        Read-Host 'Press Enter to close this window' | Out-Null
    }
}

trap {
    Write-Host ''
    Write-Host "The patcher stopped: $($_.Exception.Message)" -ForegroundColor Red
    Wait-ForClose
    exit 1
}

. (Join-Path $ScriptRoot 'lib\Asar.ps1')

function Select-StockExe {
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = 'Pick your ZGW 1.0.8 portable exe'
    $dialog.Filter = 'ZGW portable exe (*.exe)|*.exe'
    $downloads = Join-Path $env:USERPROFILE 'Downloads'
    if (Test-Path -LiteralPath $downloads) { $dialog.InitialDirectory = $downloads }
    # ZGW names its download <name>-<version>-portable-x64.exe: preselect the newest 1.0.8 one in Downloads.
    $guess = Get-ChildItem -LiteralPath $downloads -Filter '*-1.0.8-portable-x64.exe' -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($guess) { $dialog.FileName = $guess.Name }
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { throw 'No exe picked, so nothing was changed.' }
    return $dialog.FileName
}

function Request-MapPictures {
    # Asks whether to add Zelda Dungeon's map pictures (and optionally full markers); returns the zip path, or $null.
    Add-Type -AssemblyName System.Windows.Forms
    $zdUrl = 'https://github.com/zeldadungeon/maps'
    $text = "The map works without this step, on the ZGW app's own map pictures (ZGW chests and live view).`n`n" +
        "With Zelda Dungeon's free map zip (about 400 MB), you get sharper map pictures - and, if you also pick " +
        "your TotK Recomp folder, every shrine, korok, cave, quest, outfit, Hyrule Compendium point and save tracking.`n`n" +
        "Where to get the zip:`n" +
        "  $zdUrl`n" +
        "  Click the green '<> Code' button, then 'Download ZIP' (saves maps-develop.zip).`n`n" +
        "Add the Zelda Dungeon zip now?`n" +
        "  Yes: opens that page in your browser (if not already in Downloads), then lets you pick the zip.`n" +
        "  No: install the base map without it. You can run the patcher again later to add it."
    $answer = [System.Windows.Forms.MessageBox]::Show($text, 'Optional: Zelda Dungeon map & markers',
        [System.Windows.Forms.MessageBoxButtons]::YesNo, [System.Windows.Forms.MessageBoxIcon]::Question)
    if ($answer -ne [System.Windows.Forms.DialogResult]::Yes) { return $null }

    $downloads = Join-Path $env:USERPROFILE 'Downloads'
    $existing = Get-ChildItem -LiteralPath $downloads -Filter 'maps-*.zip' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1

    Write-Host ''
    Write-Host 'Where to get the Zelda Dungeon zip:' -ForegroundColor Yellow
    Write-Host "  1. Open $zdUrl"
    Write-Host "  2. Click the green '<> Code' button, then 'Download ZIP' (saves maps-develop.zip, ~400 MB)."
    Write-Host '  3. Pick that downloaded zip in the file picker.'

    if (-not $existing) {
        Start-Process $zdUrl
        $waitText = "Your browser just opened:`n  $zdUrl`n`n" +
            "1. Click the green '<> Code' button.`n" +
            "2. Click 'Download ZIP' and wait for maps-develop.zip (~400 MB) to finish downloading.`n" +
            "3. Click OK here to pick the downloaded zip (or Cancel to skip)."
        $ready = [System.Windows.Forms.MessageBox]::Show($waitText, 'Download Zelda Dungeon map zip',
            [System.Windows.Forms.MessageBoxButtons]::OKCancel, [System.Windows.Forms.MessageBoxIcon]::Information)
        if ($ready -ne [System.Windows.Forms.DialogResult]::OK) {
            Write-Host '  Skipped Zelda Dungeon zip: installing the base map.'
            return $null
        }
        $existing = Get-ChildItem -LiteralPath $downloads -Filter 'maps-*.zip' -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
    }

    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = 'Pick maps-develop.zip (downloaded from github.com/zeldadungeon/maps)'
    $dialog.Filter = 'Zip (*.zip)|*.zip'
    if (Test-Path -LiteralPath $downloads) { $dialog.InitialDirectory = $downloads }
    if ($existing) { $dialog.FileName = $existing.Name }
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
        Write-Host '  No zip picked: installing without the Zelda Dungeon map pictures.'
        return $null
    }
    return $dialog.FileName
}

function Find-DefaultGameDir {
    # Quick, shallow scan for an installed TotK Recomp folder (holding totk.exe and romfs\index.json).
    $candidates = New-Object System.Collections.Generic.List[string]
    foreach ($drive in @(Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
        if (-not $drive.Root -or $drive.Root -notmatch '^[A-Za-z]:\\$') { continue }
        foreach ($sub in @('', 'Games')) {
            $base = if ($sub) { Join-Path $drive.Root $sub } else { $drive.Root }
            if (-not (Test-Path -LiteralPath $base -PathType Container)) { continue }
            foreach ($dir in @(Get-ChildItem -LiteralPath $base -Directory -ErrorAction SilentlyContinue)) {
                if ($dir.Name -match '(?i)totk|zelda|recomp') { $candidates.Add($dir.FullName) }
            }
        }
    }
    foreach ($extra in @((Join-Path $env:LOCALAPPDATA 'Programs'), (Join-Path $env:USERPROFILE 'Games'))) {
        if (-not (Test-Path -LiteralPath $extra -PathType Container)) { continue }
        foreach ($dir in @(Get-ChildItem -LiteralPath $extra -Directory -ErrorAction SilentlyContinue)) {
            if ($dir.Name -match '(?i)totk|zelda|recomp') { $candidates.Add($dir.FullName) }
        }
    }
    foreach ($c in $candidates) {
        if ((Test-Path -LiteralPath (Join-Path $c 'totk.exe') -PathType Leaf) -and
            (Test-Path -LiteralPath (Join-Path $c 'romfs\index.json') -PathType Leaf)) {
            return $c
        }
    }
    return $null
}

function Request-GameDir {
    # Asks whether to build full marker data from the player's own TotK Recomp install; returns the folder, or $null.
    Add-Type -AssemblyName System.Windows.Forms
    $text = "Build the full marker data (shrines, koroks, caves, bubbulfrogs, bosses, 253 quests, 135 outfits, " +
        "Hyrule Compendium and save-file tracking) from your own TotK Recomp game files?`n`n" +
        "Everything is built locally on your PC (about 10 seconds) from your TotK Recomp romfs folder and the " +
        "Zelda Dungeon zip you just picked. Nothing is uploaded.`n`n" +
        "Yes: pick totk.exe inside your TotK Recomp folder.`n" +
        "No: install the sharper Zelda Dungeon map pictures only (ZGW chests only)."
    $answer = [System.Windows.Forms.MessageBox]::Show($text, 'Optional: full markers, quests & outfits',
        [System.Windows.Forms.MessageBoxButtons]::YesNo, [System.Windows.Forms.MessageBoxIcon]::Question)
    if ($answer -ne [System.Windows.Forms.DialogResult]::Yes) { return $null }
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = 'Pick totk.exe inside your TotK Recomp folder'
    $dialog.Filter = 'TotK Recomp (totk.exe)|totk.exe|Executable (*.exe)|*.exe'
    $guess = Find-DefaultGameDir
    if ($guess) {
        $dialog.InitialDirectory = $guess
        $dialog.FileName = 'totk.exe'
    }
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
        Write-Host '  No TotK Recomp folder picked: installing map pictures without marker data.'
        return $null
    }
    return (Split-Path -Parent $dialog.FileName)
}

function Find-ZstdPython {
    # Prefer TotK Recomp's bundled Python 3.14 (has stdlib compression.zstd), then fall back to PATH.
    param([string] $GameDir)
    $builder = Join-Path $ScriptRoot 'lib\build_markers.py'
    $candidates = New-Object System.Collections.Generic.List[object]
    if ($GameDir) {
        $bundled = Join-Path $GameDir 'build-kit\python\python.exe'
        if (Test-Path -LiteralPath $bundled -PathType Leaf) {
            $candidates.Add(@{ Exe = $bundled; Args = @() })
        }
    }
    foreach ($name in @('python.exe', 'py.exe')) {
        $cmd = Get-Command $name -ErrorAction SilentlyContinue
        if ($cmd -and $cmd.Source -notmatch 'WindowsApps') {
            $extra = if ($name -eq 'py.exe') { @('-3') } else { @() }
            $candidates.Add(@{ Exe = $cmd.Source; Args = $extra })
        }
    }
    foreach ($c in $candidates) {
        try {
            & $c.Exe @($c.Args + @($builder, '--check-env')) *> $null
            if ($LASTEXITCODE -eq 0) { return $c }
        }
        catch { continue }
    }
    throw "Python 3.14 (usually at $GameDir\build-kit\python\python.exe) or Python with the zstandard package is needed to read romfs.bin."
}

function Add-MapPictures {
    # Unpacks the Tears of the Kingdom tiles and icons (plus markers + src/totk.ts when -IncludeMarkers) from the
    # player's Zelda Dungeon zip. Returns @{ Entries = List; ZdRoot = <dir holding public\totk and src\totk.ts> }.
    param([string] $SevenZip, [string] $Zip, [string] $OutDir, [switch] $IncludeMarkers)
    $args7z = @('x', $Zip, "-o$OutDir", '-ir!*\public\totk\tiles\*', '-ir!*\public\totk\icons\*')
    if ($IncludeMarkers) {
        $args7z += @('-ir!*\public\totk\markers\*', '-ir!*\src\totk.ts')
    }
    $args7z += '-y'
    & $SevenZip @args7z | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "7-Zip could not unpack $Zip (exit $LASTEXITCODE)." }
    $totk = Get-ChildItem -LiteralPath $OutDir -Recurse -Directory -Filter 'totk' |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'tiles') } | Select-Object -First 1
    if (-not $totk) { throw "$Zip holds no public\totk\tiles: pick the zip of https://github.com/zeldadungeon/maps." }
    # public\totk -> public -> <zdRoot>
    $zdRoot = Split-Path -Parent (Split-Path -Parent $totk.FullName)
    $entries = New-Object System.Collections.Generic.List[hashtable]
    $layers = [ordered]@{}
    $count = 0
    foreach ($layer in @('surface', 'sky', 'depths')) {
        $layerDir = Join-Path $totk.FullName "tiles\$layer"
        if (-not (Test-Path -LiteralPath $layerDir)) { throw "The zip has no $layer map pictures." }
        $zooms = [ordered]@{}
        foreach ($zDir in (Get-ChildItem -LiteralPath $layerDir -Directory | Where-Object { $_.Name -match '^\d+$' } | Sort-Object { [int] $_.Name })) {
            $z = [int] $zDir.Name
            $dim = 1 -shl $z
            $bits = New-Object byte[] ([Math]::Ceiling($dim * $dim / 8))
            foreach ($tile in (Get-ChildItem -LiteralPath $zDir.FullName -File -Filter '*.jpg')) {
                if ($tile.BaseName -notmatch '^(\d+)_(\d+)$') { continue }
                $x = [int] $Matches[1]; $y = [int] $Matches[2]
                if ($x -ge $dim -or $y -ge $dim) { continue }
                $i = $y * $dim + $x
                $bits[$i -shr 3] = $bits[$i -shr 3] -bor (1 -shl ($i -band 7))
                $entries.Add(@{ Path = "/dist/map-app/tiles/$layer/$z/$($tile.Name)"; FilePath = $tile.FullName })
                $count++
            }
            $zooms["$z"] = [Convert]::ToBase64String($bits)
        }
        $layers[$layer] = $zooms
    }
    if ($count -lt 1000) { throw "The zip holds only $count map pictures: pick the zip of https://github.com/zeldadungeon/maps." }
    $layerJson = ($layers.Keys | ForEach-Object {
        $l = $_
        '"' + $l + '":{' + (($layers[$l].Keys | ForEach-Object { '"' + $_ + '":"' + $layers[$l][$_] + '"' }) -join ',') + '}'
    }) -join ','
    $manifest = '{"mapSizePixels":36096,"mapSizeCoords":12032,"tileSize":564,"minZoom":0,"maxNativeZoom":6,"layers":{' + $layerJson + '}}'
    $entries.Add(@{ Path = '/dist/map-app/tiles/manifest.json'; Bytes = [Text.Encoding]::UTF8.GetBytes($manifest) })
    $iconDir = Join-Path $totk.FullName 'icons'
    if (Test-Path -LiteralPath $iconDir) {
        foreach ($icon in (Get-ChildItem -LiteralPath $iconDir -File)) {
            $entries.Add(@{ Path = "/dist/map-app/icons/zd/$($icon.Name)"; FilePath = $icon.FullName })
        }
    }
    Write-Host "  $count Zelda Dungeon map pictures added."
    return @{ Entries = $entries; ZdRoot = $zdRoot }
}

function Build-MarkerData {
    param(
        [string] $StockAsar,
        [string] $ZdRoot,
        [string] $GameDir,
        [string] $OutDir,
        [string] $Lang
    )
    $romfsDir = Join-Path $GameDir 'romfs'
    if (-not (Test-Path -LiteralPath (Join-Path $romfsDir 'index.json') -PathType Leaf) -or
        -not (Test-Path -LiteralPath (Join-Path $romfsDir 'romfs.bin') -PathType Leaf)) {
        throw "$GameDir has no romfs\romfs.bin and romfs\index.json: pick your installed TotK Recomp folder (the one with totk.exe)."
    }
    if (-not (Test-Path -LiteralPath (Join-Path $ZdRoot 'public\totk\markers') -PathType Container) -or
        -not (Test-Path -LiteralPath (Join-Path $ZdRoot 'src\totk.ts') -PathType Leaf)) {
        throw "The Zelda Dungeon zip is missing public\totk\markers or src\totk.ts: pick the zip of https://github.com/zeldadungeon/maps."
    }
    $py = Find-ZstdPython -GameDir $GameDir
    $builder = Join-Path $ScriptRoot 'lib\build_markers.py'
    $pyArgs = @($py.Args + @(
        $builder,
        '--stock-asar', $StockAsar,
        '--zd-dir', $ZdRoot,
        '--romfs', $romfsDir,
        '--out-dir', $OutDir,
        '--lang', $Lang
    ))
    $zgwRomfs = Join-Path $GameDir 'mods\ZGW\romfs'
    if (Test-Path -LiteralPath $zgwRomfs -PathType Container) {
        $pyArgs += @('--zgw-romfs', $zgwRomfs)
    }
    & $py.Exe @pyArgs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Building marker data failed (exit $LASTEXITCODE)." }

    $entries = New-Object System.Collections.Generic.List[hashtable]
    foreach ($fn in @('map-markers.json', 'labels.json', 'objects.json', 'quests.json', 'outfits.json', 'save-index.json')) {
        $fp = Join-Path $OutDir $fn
        if (-not (Test-Path -LiteralPath $fp -PathType Leaf)) { throw "Marker builder did not write $fn." }
        $entries.Add(@{ Path = "/dist/map-app/data/$fn"; FilePath = $fp })
    }
    return ,$entries
}

function Find-SevenZip {
    $command = Get-Command 7z.exe -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    foreach ($candidate in @("$env:ProgramFiles\7-Zip\7z.exe", "${env:ProgramFiles(x86)}\7-Zip\7z.exe")) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) { return $candidate }
    }
    if ($Interactive) { Start-Process 'https://www.7-zip.org/' }
    throw '7-Zip is needed to unpack the exe. Install it from https://www.7-zip.org/ (the page just opened), then run the patcher again.'
}

function Invoke-SevenZip {
    param([string] $SevenZip, [string] $Archive, [string] $OutDir)
    & $SevenZip x $Archive "-o$OutDir" -y | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "7-Zip could not unpack $Archive (exit $LASTEXITCODE)." }
}

function Read-Json {
    param([string] $Path)
    $serializer = New-Object System.Web.Script.Serialization.JavaScriptSerializer
    $serializer.MaxJsonLength = [int]::MaxValue
    return $serializer.DeserializeObject([IO.File]::ReadAllText($Path, [Text.Encoding]::UTF8))
}

function Invoke-Edits {
    # Applies [start, end, text] edits (byte offsets into the stock file, text as UTF-8) in order.
    param([byte[]] $Stock, $Edits)
    $out = New-Object IO.MemoryStream
    $at = 0
    foreach ($op in $Edits) {
        $start = [int] $op[0]; $end = [int] $op[1]
        if ($start -lt $at -or $end -lt $start -or $end -gt $Stock.Length) { throw 'The payload holds an edit outside the stock file.' }
        $out.Write($Stock, $at, $start - $at)
        $text = [Text.Encoding]::UTF8.GetBytes([string] $op[2])
        $out.Write($text, 0, $text.Length)
        $at = $end
    }
    $out.Write($Stock, $at, $Stock.Length - $at)
    return ,$out.ToArray()
}

function New-Shortcut {
    param([string] $Path, [string] $Target)
    $shell = New-Object -ComObject WScript.Shell
    $link = $shell.CreateShortcut($Path)
    $link.TargetPath = $Target
    $link.WorkingDirectory = Split-Path -Parent $Target
    $link.Description = 'ZGW companion app, map edition'
    $link.Save()
}

# --- 1. Inputs ------------------------------------------------------------------------------------------------------
Write-Host 'ZGW Compendium Patcher' -ForegroundColor Cyan
Write-Host 'Turns your own ZGW 1.0.8 portable exe into the map edition of the companion app.'
Write-Host ''
if ($Interactive) {
    Write-Host 'Pick the ZGW 1.0.8 portable exe in the window that opens.'
    $OldExe = Select-StockExe
}
if (-not (Test-Path -LiteralPath $OldExe -PathType Leaf)) { throw "File not found: $OldExe" }
$OldExe = (Resolve-Path -LiteralPath $OldExe).Path
Write-Host "  $OldExe"
if (-not $InstallDir) { $InstallDir = Join-Path $env:LOCALAPPDATA "Programs\$ProductName" }
if ($Interactive -and -not $NoMapPictures -and -not $MapPictures) { $MapPictures = Request-MapPictures }
if ($MapPictures) {
    if (-not (Test-Path -LiteralPath $MapPictures -PathType Leaf)) { throw "File not found: $MapPictures" }
    $MapPictures = (Resolve-Path -LiteralPath $MapPictures).Path
    Write-Host "  Zelda Dungeon zip: $MapPictures"
    if ($Interactive -and -not $NoMarkers -and -not $GameDir) { $GameDir = Request-GameDir }
}
if ($GameDir) {
    if (-not $MapPictures) {
        throw '-GameDir requires -MapPictures (the Zelda Dungeon zip) so the markers and icons match the map.'
    }
    if (-not (Test-Path -LiteralPath $GameDir -PathType Container)) { throw "Folder not found: $GameDir" }
    $GameDir = (Resolve-Path -LiteralPath $GameDir).Path
    Write-Host "  TotK Recomp folder: $GameDir"
}

$payloadDir = Join-Path $ScriptRoot 'payload'
$base = Read-Json (Join-Path $payloadDir 'base.json')
$sevenZip = Find-SevenZip

$workRoot = Join-Path $env:TEMP 'zgw-compendium-patcher'
$runDir = Join-Path $workRoot ('run-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force -Path $runDir | Out-Null
try {
    # --- 2. Unpack it -------------------------------------------------------------------------------------------
    Write-Host 'Unpacking the exe (about a minute) ...' -ForegroundColor Cyan
    Invoke-SevenZip -SevenZip $sevenZip -Archive $OldExe -OutDir (Join-Path $runDir 'sfx')
    $appArchive = Get-ChildItem -LiteralPath (Join-Path $runDir 'sfx') -Recurse -File -Filter 'app-64.7z' | Select-Object -First 1
    if (-not $appArchive) { throw 'The exe holds no app-64.7z: it is not the ZGW portable exe.' }
    $appDir = Join-Path $runDir 'app'
    Invoke-SevenZip -SevenZip $sevenZip -Archive $appArchive.FullName -OutDir $appDir
    $appExes = @(Get-ChildItem -LiteralPath $appDir -Filter '*.exe' -File -ErrorAction SilentlyContinue)
    if ($appExes.Count -ne 1) { throw 'The exe does not hold exactly one app exe: it is not the ZGW portable exe.' }
    $StockExeName = $appExes[0].Name
    $exePath = $appExes[0].FullName
    $asarPath = Join-Path $appDir 'resources\app.asar'
    if (-not (Test-Path -LiteralPath $exePath) -or -not (Test-Path -LiteralPath $asarPath)) {
        throw "The exe does not hold '$StockExeName' and resources\app.asar: it is not the ZGW portable exe."
    }

    # --- 3. Check it is the stock 1.0.8 app ---------------------------------------------------------------------
    $stock = Read-AsarIndex -Path $asarPath
    if ($stock.HeaderSha256 -ne $base['stockHeaderSha256']) {
        throw "This is not the original ZGW $($base['stockVersion']) portable exe (its app differs). Download the ZGW $($base['stockVersion']) portable exe again and pick that one."
    }

    # --- 4. Apply the map edition -------------------------------------------------------------------------------
    Write-Host 'Applying the map edition ...' -ForegroundColor Cyan
    $remove = @{}
    foreach ($p in $base['remove']) { $remove[$p] = $true }
    $patch = $base['patch']
    $byPath = [ordered]@{}
    foreach ($p in $stock.Files.Keys) {
        if ($remove.ContainsKey($p)) { continue }
        if ($patch.ContainsKey($p)) {
            $old = Read-AsarFile -Index $stock -FilePath $p
            if ((Get-Sha256Hex -Bytes $old) -ne $patch[$p]['stock']) { throw "The app's $p is not the 1.0.8 one." }
            $new = Invoke-Edits -Stock $old -Edits $patch[$p]['edits']
            if ((Get-Sha256Hex -Bytes $new) -ne $patch[$p]['result']) { throw "Patching $p gave an unexpected result." }
            $byPath[$p] = @{ Path = $p; Bytes = $new }
        }
        else {
            $byPath[$p] = @{ Path = $p; FromIndex = $stock; FromPath = $p }
        }
    }
    foreach ($p in $base['own']) {
        $local = Join-Path (Join-Path $payloadDir 'files') ($p.TrimStart('/') -replace '/', '\')
        if (-not (Test-Path -LiteralPath $local)) { throw "The patcher is missing payload\files$p; unzip it again." }
        $byPath[$p] = @{ Path = $p; Bytes = [IO.File]::ReadAllBytes($local) }
    }
    if ($MapPictures) {
        Write-Host 'Adding the Zelda Dungeon map pictures (about a minute) ...' -ForegroundColor Cyan
        $zdOut = Join-Path $runDir 'zd'
        $zdResult = Add-MapPictures -SevenZip $sevenZip -Zip $MapPictures -OutDir $zdOut -IncludeMarkers:([bool] $GameDir)
        foreach ($e in $zdResult.Entries) { $byPath[$e.Path] = $e }
        if ($GameDir) {
            Write-Host 'Building marker, quest, outfit and compendium data from your game files ...' -ForegroundColor Cyan
            $dataOut = Join-Path $runDir 'built-data'
            foreach ($e in (Build-MarkerData -StockAsar $asarPath -ZdRoot $zdResult.ZdRoot -GameDir $GameDir -OutDir $dataOut -Lang $Lang)) {
                $byPath[$e.Path] = $e
            }
        }
    }
    $entries = New-Object System.Collections.Generic.List[hashtable]
    foreach ($v in $byPath.Values) { $entries.Add($v) }
    $newAsar = Join-Path $runDir 'app.asar'
    $newHeader = Write-Asar -OutPath $newAsar -Entries $entries
    Move-Item -LiteralPath $newAsar -Destination $asarPath -Force
    Set-ExeAsarIntegrity -ExePath $exePath -OldHex $stock.HeaderSha256 -NewHex $newHeader

    # --- 5. Install -----------------------------------------------------------------------------------------------
    Write-Host "Installing to $InstallDir ..." -ForegroundColor Cyan
    if (Test-Path -LiteralPath $InstallDir) {
        $isOurs = Test-Path -LiteralPath (Join-Path $InstallDir $InstallMarker)
        $isEmpty = -not (Get-ChildItem -LiteralPath $InstallDir -Force | Select-Object -First 1)
        if (-not $isOurs -and -not $isEmpty) { throw "$InstallDir exists and was not made by this patcher; pick another -InstallDir." }
        $running = Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($InstallDir, [StringComparison]::OrdinalIgnoreCase) }
        if ($running) { throw "$ProductName is running; close it and run the patcher again." }
        Remove-Item -LiteralPath $InstallDir -Recurse -Force
    }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $InstallDir) | Out-Null
    Move-Item -LiteralPath $appDir -Destination $InstallDir
    Set-Content -LiteralPath (Join-Path $InstallDir $InstallMarker) -Encoding UTF8 -Value @(
        "Made by the ZGW Compendium Patcher from $([IO.Path]::GetFileName($OldExe)) on $(Get-Date -Format 'yyyy-MM-dd HH:mm').",
        'Run the patcher again to reinstall; delete this folder and the shortcuts to remove it.')
    $installedExe = Join-Path $InstallDir $StockExeName

    if (-not $NoShortcuts) {
        New-Shortcut -Path (Join-Path ([Environment]::GetFolderPath('Desktop')) "$ProductName.lnk") -Target $installedExe
        New-Shortcut -Path (Join-Path ([Environment]::GetFolderPath('Programs')) "$ProductName.lnk") -Target $installedExe
    }

    Write-Host ''
    $modeLabel = if ($GameDir) { 'full map + markers, quests, outfits and compendium' }
                 elseif ($MapPictures) { 'Zelda Dungeon map pictures + ZGW chests' }
                 else { 'base map (ZGW map pictures + ZGW chests)' }
    Write-Host "Done: $ProductName is installed ($modeLabel)." -ForegroundColor Green
    if (-not $NoShortcuts) { Write-Host "Start it from the '$ProductName' shortcut on your desktop or in the Start menu." }
    else { Write-Host "Start it with $installedExe" }
    if (-not $NoStart) { Start-Process -FilePath $installedExe -WorkingDirectory $InstallDir }
}
finally {
    # The unpacked app is about 500 MB: remove it whether or not the run worked, unless -KeepWork asks to keep it.
    if (-not $KeepWork) { Remove-Item -LiteralPath $runDir -Recurse -Force -ErrorAction SilentlyContinue }
    elseif (Test-Path -LiteralPath $runDir) { Write-Host "Work files kept at: $runDir" -ForegroundColor Yellow }
}
Wait-ForClose
