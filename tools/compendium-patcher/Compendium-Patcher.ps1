#requires -Version 5.1
<#
.SYNOPSIS
  Compendium Patcher for ZGW - turn your own ZGW 1.0.8 portable exe into the companion app's map edition.

.DESCRIPTION
  Double-click Compendium-Patcher.cmd and pick Zelda-Gone-Wild-1.0.8-portable-x64.exe: the patcher unpacks that
  exe, applies the map edition's edits (payload\base.json) and own files (payload\files) to the app inside it,
  rebuilds the app archive, updates the archive hash the exe checks at start, installs the result and adds
  "ZGW Complete Map" shortcuts to the desktop and the Start menu.

  Nothing from the ZGW app, Zelda Dungeon or the game ships with the patcher: the app comes from the exe you pick.
  The map shows the ZGW chests, your progress on them and the live position on the app's own map pictures.

  Optionally it adds Zelda Dungeon's sharper map pictures from a zip you download yourself from Zelda Dungeon's
  GitHub page (https://github.com/zeldadungeon/maps, Code > Download ZIP). The patcher never downloads them: they
  go from Zelda Dungeon to you, and into your own copy of the app.

  Run with no arguments it asks for the exe in a file picker and keeps its window open at the end, so a message
  stays readable.

.PARAMETER OldExe
  The ZGW 1.0.8 portable exe, Zelda-Gone-Wild-1.0.8-portable-x64.exe, unchanged.

.PARAMETER MapPictures
  The zip of https://github.com/zeldadungeon/maps you downloaded (maps-develop.zip). Its Tears of the Kingdom map
  pictures and icons go into the app. Without it, and with -NoMapPictures, the app keeps its own map pictures.

.PARAMETER NoMapPictures
  Do not ask about the Zelda Dungeon map pictures.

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
  .\Compendium-Patcher.ps1 -OldExe "$env:USERPROFILE\Downloads\Zelda-Gone-Wild-1.0.8-portable-x64.exe"
#>
[CmdletBinding()]
param(
    [string] $OldExe,
    [string] $MapPictures,
    [switch] $NoMapPictures,
    [string] $InstallDir,
    [switch] $NoShortcuts,
    [switch] $NoStart,
    [switch] $KeepWork
)

$ErrorActionPreference = 'Stop'
$ScriptRoot = $PSScriptRoot
$Interactive = -not $OldExe
$ProductName = 'ZGW Complete Map'
$StockExeName = 'Zelda Gone Wild.exe'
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
    $dialog.Title = 'Pick your Zelda-Gone-Wild-1.0.8-portable-x64.exe'
    $dialog.Filter = 'ZGW portable exe (*.exe)|*.exe'
    $downloads = Join-Path $env:USERPROFILE 'Downloads'
    if (Test-Path -LiteralPath $downloads) { $dialog.InitialDirectory = $downloads }
    $guess = Join-Path $downloads 'Zelda-Gone-Wild-1.0.8-portable-x64.exe'
    if (Test-Path -LiteralPath $guess) { $dialog.FileName = 'Zelda-Gone-Wild-1.0.8-portable-x64.exe' }
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { throw 'No exe picked, so nothing was changed.' }
    return $dialog.FileName
}

function Request-MapPictures {
    # Asks whether to add Zelda Dungeon's map pictures; returns the zip the player picked, or $null.
    Add-Type -AssemblyName System.Windows.Forms
    $text = "The map works without this step, on the ZGW app's own map pictures.`n`n" +
        "Zelda Dungeon's map pictures are sharper. They are not part of this patcher: you download them yourself " +
        "from Zelda Dungeon's GitHub page (a zip of about 400 MB), and they go only into your own copy of the app.`n`n" +
        "Add them now?`n`n" +
        "Yes: the page opens in your browser. Click the green Code button, then Download ZIP, and pick that zip " +
        "in the window that follows.`n" +
        "No: install without them. You can run the patcher again later to add them."
    $answer = [System.Windows.Forms.MessageBox]::Show($text, 'Optional: Zelda Dungeon map pictures',
        [System.Windows.Forms.MessageBoxButtons]::YesNo, [System.Windows.Forms.MessageBoxIcon]::Question)
    if ($answer -ne [System.Windows.Forms.DialogResult]::Yes) { return $null }
    $downloads = Join-Path $env:USERPROFILE 'Downloads'
    $existing = Get-ChildItem -LiteralPath $downloads -Filter 'maps-*.zip' -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $existing) { Start-Process 'https://github.com/zeldadungeon/maps' }
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = 'Pick the Zelda Dungeon zip you downloaded (maps-develop.zip)'
    $dialog.Filter = 'Zip (*.zip)|*.zip'
    if (Test-Path -LiteralPath $downloads) { $dialog.InitialDirectory = $downloads }
    if ($existing) { $dialog.FileName = $existing.Name }
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
        Write-Host '  No zip picked: installing without the Zelda Dungeon map pictures.'
        return $null
    }
    return $dialog.FileName
}

function Add-MapPictures {
    # Unpacks the Tears of the Kingdom tiles and icons from the player's Zelda Dungeon zip and returns the archive
    # entries for them, plus tiles/manifest.json: per layer and zoom, a bit per tile that exists (bit y * 2^zoom + x),
    # which the map uses to skip tiles over empty space.
    param([string] $SevenZip, [string] $Zip, [string] $OutDir)
    & $SevenZip x $Zip "-o$OutDir" '-ir!*\public\totk\tiles\*' '-ir!*\public\totk\icons\*' -y | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "7-Zip could not unpack $Zip (exit $LASTEXITCODE)." }
    $totk = Get-ChildItem -LiteralPath $OutDir -Recurse -Directory -Filter 'totk' |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'tiles') } | Select-Object -First 1
    if (-not $totk) { throw "$Zip holds no public\totk\tiles: pick the zip of https://github.com/zeldadungeon/maps." }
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

# --- 1. The stock exe -----------------------------------------------------------------------------------------------
Write-Host 'ZGW Compendium Patcher' -ForegroundColor Cyan
Write-Host 'Turns your own ZGW 1.0.8 portable exe into the map edition of the companion app.'
Write-Host ''
if ($Interactive) {
    Write-Host 'Pick Zelda-Gone-Wild-1.0.8-portable-x64.exe in the window that opens.'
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
    Write-Host "  Zelda Dungeon map pictures from $MapPictures"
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
    $exePath = Join-Path $appDir $StockExeName
    $asarPath = Join-Path $appDir 'resources\app.asar'
    if (-not (Test-Path -LiteralPath $exePath) -or -not (Test-Path -LiteralPath $asarPath)) {
        throw "The exe does not hold '$StockExeName' and resources\app.asar: it is not the ZGW portable exe."
    }

    # --- 3. Check it is the stock 1.0.8 app ---------------------------------------------------------------------
    $stock = Read-AsarIndex -Path $asarPath
    if ($stock.HeaderSha256 -ne $base['stockHeaderSha256']) {
        throw "This is not the original ZGW $($base['stockVersion']) portable exe (its app differs). Download Zelda-Gone-Wild-$($base['stockVersion'])-portable-x64.exe again and pick that one."
    }

    # --- 4. Apply the map edition -------------------------------------------------------------------------------
    Write-Host 'Applying the map edition ...' -ForegroundColor Cyan
    $remove = @{}
    foreach ($p in $base['remove']) { $remove[$p] = $true }
    $patch = $base['patch']
    $entries = New-Object System.Collections.Generic.List[hashtable]
    foreach ($p in $stock.Files.Keys) {
        if ($remove.ContainsKey($p)) { continue }
        if ($patch.ContainsKey($p)) {
            $old = Read-AsarFile -Index $stock -FilePath $p
            if ((Get-Sha256Hex -Bytes $old) -ne $patch[$p]['stock']) { throw "The app's $p is not the 1.0.8 one." }
            $new = Invoke-Edits -Stock $old -Edits $patch[$p]['edits']
            if ((Get-Sha256Hex -Bytes $new) -ne $patch[$p]['result']) { throw "Patching $p gave an unexpected result." }
            $entries.Add(@{ Path = $p; Bytes = $new })
        }
        else {
            $entries.Add(@{ Path = $p; FromIndex = $stock; FromPath = $p })
        }
    }
    foreach ($p in $base['own']) {
        $local = Join-Path (Join-Path $payloadDir 'files') ($p.TrimStart('/') -replace '/', '\')
        if (-not (Test-Path -LiteralPath $local)) { throw "The patcher is missing payload\files$p; unzip it again." }
        $entries.Add(@{ Path = $p; Bytes = [IO.File]::ReadAllBytes($local) })
    }
    if ($MapPictures) {
        Write-Host 'Adding the Zelda Dungeon map pictures (a few minutes) ...' -ForegroundColor Cyan
        foreach ($e in (Add-MapPictures -SevenZip $sevenZip -Zip $MapPictures -OutDir (Join-Path $runDir 'zd'))) { $entries.Add($e) }
    }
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
    Write-Host "Done: $ProductName is installed." -ForegroundColor Green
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
