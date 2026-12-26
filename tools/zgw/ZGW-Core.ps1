#requires -Version 5.1
# ZGW-Core.ps1 - the work behind ZGW-GUI.ps1.
#
# Dot-source this file. It only defines functions; nothing runs on load.
#
# What the functions do:
#   - find the TKMM merge result inside whatever folder the user picked;
#   - build <game>\mods\<name> from it (RomfsLiteEX parts merged, UltraCam and
#     WiiXLaunch plugins left out), swapping it in only when the copy is complete;
#   - patch TotK Recomp's build files (hash-checked, originals kept as .orig)
#     and clear the build-cache files that would stop a rebuild;
#   - remove the mod and restore the build files again.
#
# Everything is plain PowerShell 5.1 so ZGW-GUI.cmd can run it with Windows PowerShell.

$script:ZgwTitleId = '0100F2C0115B6000'
# TotK Recomp 0.5.2 and newer are NOT supported: 0.5.2 changed the build files this patch replaces, so ZGW support covers the 0.5.1 line only (stock 0.5.1+889da4e7 and the SLOPPY ADDITIONS 1.x-custom builds made from it).
#
# SLOPPY ADDITIONS 1.4.6 (a24951b0) ships ZGW support. Recognise the complete
# build kit by content so a custom version string cannot bypass the patch checks.
$script:ZgwBuiltIn = @{
    'runtime\plugin_init.c' = '9a42da4e73fc4ff73827dafb7bef57d6e356d83db652319ed626a309b620d4ee'
    'tools\exefs_plugins.py' = '38c363e7c987a5b1df26296e2c1ce0571d27ffc6216a7994a49e4f91bca6b46a'
    'recomp\patches.py' = '585512b9e4f75e881e27caa0a3ea5cd73ffaa109520380f7ad9da474f0241257'
    'recomp\gen.py' = 'eb6902362b4313c5ca8401d73d9994298b44a233530ff55aee9fb199402b9fda'
}
$script:ZgwSupportedRelease = '0.5.1+889da4e7'
$script:ZgwSupportedPattern = '^\d+(\.\d+)+-custom(\+[0-9A-Fa-f]{7,})?$'
$script:ZgwSupportedText = '0.5.1+889da4e7, or any SLOPPY ADDITIONS 1.x-custom build'
$script:ZgwDefaultName = 'ZGW'
# ZGW ships one material shader file per game version: ...Product.110... for 1.2.1, ...Product.140... for 1.4.3. The probe
# matches the shape, so it finds whichever product number the export carries.
$script:ZgwShaderProbe = 'Shader\material.Product.110.product.Nin_NX_NVN.bfsha.zs'
$script:ZgwShaderProbePattern = '^material\.Product\.\d+\.product\.Nin_NX_NVN\.bfsha\.zs$'

# Which game update a TKMM export was made for. The exefs build id is the definitive signal; the product number in the
# file names is the fallback. ZGW names them 110 (shader) and 121 (RSDB) for 1.2.1, 140 and 143 for 1.4.3.
$script:ZgwBuildIds = @{
    '9B4E43650501A4D4' = '1.2.1'
    '277178B7DBA1B6D4' = '1.4.3'
    '5CB42B1CF25469FB' = '1.4.2'
}
$script:ZgwProductVersions = @{
    '110' = '1.2.1'; '121' = '1.2.1'
    '140' = '1.4.3'; '143' = '1.4.3'
}

# True for a TotK Recomp release whose build files this tool can patch.
function Test-ZgwRelease([string]$Version) {
    if (-not $Version) { return $false }
    return ($Version -eq $script:ZgwSupportedRelease) -or ($Version -match $script:ZgwSupportedPattern)
}
$script:ZgwPatchFiles = @(
    [pscustomobject]@{
        Rel  = 'runtime\plugin_init.c'
        Orig = 'c397268c9127f7d0192d126e272e04fce56dc5f6b1c528f038c31b01e313b452'
        # The files of releases 1.3.5.3 and 1.3.5.4 (their cache-sync change stops ZGW's code on game 1.2.1), of
        # 1.3.5 to 1.3.5.5, and of 1.3.5.6 to 1.3.6.4 (a cache sync that flushed the whole alias per instruction, about
        # 15 s of plugin start on 1.4.3, issue #32): the tool puts the current file back, whose cache sync runs on game
        # 1.4.3 only and flushes one page per instruction.
        Old  = @('576147c38637c22c61ceb99c6e3cd17ac824998799294cb5f61d2ed1c34f188e',
                 'b10d0f928fa4413e7f0efefb639a371968b4852f56060ddf09f2d6b24e249534',
                 'd2d42a45a9b13c1ca72a34a4c67b60198e36059b7b7b71bff3e8d5776e6487d0')
        New  = '1573fb61d1b9ebf76f3b069cb6f2578359e8d3f59394af67748e11d63d9b131e'
    },
    [pscustomobject]@{
        Rel  = 'tools\exefs_plugins.py'
        Orig = '9a6f9df202ab7df77cc61f2a953b32eabaac895e1d6cf98955aad3456d60cc9c'
        # Older ZGW files, the checker of releases 1.3.5 to 1.3.5.5, and the getter-fix checker; New adds the 1.4.3
        # mimic ambush trampoline line (tools/exefs_plugins.py trampoline_sites) on top of the getter fix.
        Old  = @('b5971a3e759754b783482a2a647bd999544600e99777e3ea0c3adb92dea06e59',
                 '0d665cacaf4d86d6e507d18c96308bcd2586932df3100dc9a9438d51e1452df3',
                 'cce336d28c7d279ee6b11046411801a2070a778c8dd557c4a5064d0e76496e30',
                 'b139809d6a769346160eb9bfa0cde3d58fbfdf8119bd9afd0485fa6808554775')
        New  = '38c363e7c987a5b1df26296e2c1ce0571d27ffc6216a7994a49e4f91bca6b46a'
    },
    [pscustomobject]@{
        Rel  = 'recomp\patches.py'
        Orig = '1068a69b626ea4c70355352d25169613e72094d7a4ed03f464b8a72d3044f819'
        # The patch table release 1.3.5.5 ships; New reads the trampoline line the checker emits, the 1.4.3 mimic
        # ambush fix (recomp/patches.py trampoline).
        Old  = @('2eda5b14128eab5610afbe125ae9e3ccd80e6a4a06e8599fdd50e684e80392d2')
        New  = '3dde875fbbc8507244be4bbfc59b9d8c39aaafdc351064ea13fa7280df3a96f6'
    },
    [pscustomobject]@{
        Rel  = 'recomp\gen.py'
        Orig = 'd7a36272116aff09130a8a9ad6280089f135f2889f2560fec5a407f80fcf5be1'
        # The generator release 1.3.5.5 ships; New emits the fixed body of ZGW's LR-rebase trampoline
        # (recomp/gen.py Emitter.trampoline_fn) for that line, the 1.4.3 mimic ambush fix.
        Old  = @('d88750663563d3865191a82ea05eafef658c488dfc4136198f2c4d6973404790')
        New  = '016efb7b2459a318317ee9b3b9576139ceca14b003b2cf8fd95c1dee7f50eb46'
    }
)

# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------

function Write-ZgwLog {
    param(
        [scriptblock]$Log,
        [string]$Text,
        [ValidateSet('info', 'step', 'warn', 'error', 'progress')][string]$Kind = 'info',
        [int]$Percent = -1
    )
    if (-not $Log) { return }
    try {
        $message = [pscustomobject]@{ Text = $Text; Kind = $Kind; Percent = $Percent }
        & $Log $message
    } catch { }
}

function Format-ZgwSize {
    param([double]$Bytes)
    if ($Bytes -ge 1GB) { return ('{0:N2} GB' -f ($Bytes / 1GB)) }
    if ($Bytes -ge 1MB) { return ('{0:N1} MB' -f ($Bytes / 1MB)) }
    if ($Bytes -ge 1KB) { return ('{0:N0} KB' -f ($Bytes / 1KB)) }
    return ('{0:N0} bytes' -f $Bytes)
}

function Remove-ZgwTrailingSlash {
    param([string]$Path)
    if ([string]::IsNullOrEmpty($Path)) { return $Path }
    $p = $Path.TrimEnd('\')
    if ($p -match '^[A-Za-z]:$') { $p += '\' }
    if ($p -eq '') { $p = '\' }
    return $p
}

function ConvertTo-ZgwFullPath {
    param([string]$Path)
    if ($null -eq $Path) { return '' }
    $p = ([string]$Path).Trim()
    if ($p.Length -ge 2) {
        if (($p.StartsWith('"') -and $p.EndsWith('"')) -or ($p.StartsWith("'") -and $p.EndsWith("'"))) {
            $p = $p.Substring(1, $p.Length - 2).Trim()
        }
    }
    if ($p -eq '') { return '' }
    $p = [Environment]::ExpandEnvironmentVariables($p)
    try {
        if ([IO.File]::Exists($p) -and -not [IO.Directory]::Exists($p)) {
            $p = [IO.Path]::GetDirectoryName($p)
        }
    } catch { }
    try { $p = [IO.Path]::GetFullPath($p) } catch { return (Remove-ZgwTrailingSlash $p) }
    return (Remove-ZgwTrailingSlash $p)
}

function ConvertTo-ZgwLongPath {
    param([string]$Path)
    if ([string]::IsNullOrEmpty($Path)) { return $Path }
    if ($Path.Length -lt 240) { return $Path }
    if ($Path.StartsWith('\\?\')) { return $Path }
    if ($Path.StartsWith('\\')) { return ('\\?\UNC\' + $Path.Substring(2)) }
    return ('\\?\' + $Path)
}

function New-ZgwDirectory {
    param([string]$Path)
    if ([string]::IsNullOrEmpty($Path)) { return }
    $long = ConvertTo-ZgwLongPath $Path
    if (-not [IO.Directory]::Exists($long)) {
        [IO.Directory]::CreateDirectory($long) | Out-Null
    }
}

function Copy-ZgwOneFile {
    param([string]$From, [string]$To)
    $dir = [IO.Path]::GetDirectoryName($To)
    if ($dir) { New-ZgwDirectory $dir }
    $fromLong = ConvertTo-ZgwLongPath $From
    $toLong = ConvertTo-ZgwLongPath $To
    try {
        [IO.File]::Copy($fromLong, $toLong, $true)
    } catch {
        # One more try: antivirus and indexing can hold a file for a moment.
        Start-Sleep -Milliseconds 300
        [IO.File]::Copy($fromLong, $toLong, $true)
    }
}

function Remove-ZgwTree {
    param([string]$Path)
    if ([string]::IsNullOrEmpty($Path)) { return }
    if (-not (Test-Path -LiteralPath $Path)) { return }
    try {
        Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
        return
    } catch {
        Start-Sleep -Milliseconds 300
        $long = ConvertTo-ZgwLongPath $Path
        if ([IO.Directory]::Exists($long)) {
            [IO.Directory]::Delete($long, $true)
        }
    }
}

function Get-ZgwFileSha256 {
    param([string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Read-ZgwTextSnippet {
    param([string]$Path, [int]$MaxBytes = 4194304)
    $stream = $null
    try {
        $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        $length = [int][Math]::Min([long]$MaxBytes, $stream.Length)
        if ($length -le 0) { return '' }
        $buffer = New-Object byte[] $length
        $read = $stream.Read($buffer, 0, $length)
        return [Text.Encoding]::GetEncoding(28591).GetString($buffer, 0, $read)
    } catch {
        return ''
    } finally {
        if ($stream) { $stream.Dispose() }
    }
}

# ---------------------------------------------------------------------------
# Finding things
# ---------------------------------------------------------------------------

# The folder that holds RomfsLiteEX / romfs / exefs for TotK's title ID.
function Get-ZgwTitleRoot {
    param([string]$Path)

    $p = ConvertTo-ZgwFullPath $Path
    if (-not $p) { return $null }
    if (-not (Test-Path -LiteralPath $p -PathType Container)) { return $null }

    $markers = @('RomfsLiteEX', 'romfs', 'romfslite', 'exefs')
    $isRoot = {
        param($dir)
        foreach ($marker in $markers) {
            if (Test-Path -LiteralPath (Join-Path $dir $marker) -PathType Container) { return $true }
        }
        return $false
    }

    # The folder itself, or one of its parents (the user may pick a part folder).
    $cursor = $p
    for ($i = 0; $i -le 4; $i++) {
        if (& $isRoot $cursor) { return $cursor }
        $parent = [IO.Path]::GetDirectoryName($cursor)
        if ([string]::IsNullOrEmpty($parent) -or $parent -eq $cursor) { break }
        $cursor = $parent
    }

    # The usual TKMM / emulator layouts below the folder the user picked.
    $usual = @(
        (Join-Path $p $script:ZgwTitleId),
        (Join-Path $p ('contents\' + $script:ZgwTitleId)),
        (Join-Path $p ('atmosphere\contents\' + $script:ZgwTitleId)),
        (Join-Path $p ('load\' + $script:ZgwTitleId))
    )
    foreach ($candidate in $usual) {
        if (Test-Path -LiteralPath $candidate -PathType Container) {
            if (& $isRoot $candidate) { return $candidate }
        }
    }

    # A bounded search for a title folder further down.
    $skipNames = @('Windows', 'Windows.old', 'Windows.old.000', 'Windows.old.001', '$Recycle.Bin',
        'System Volume Information', 'node_modules', '.git', 'AppData', 'ProgramData', 'Temp', 'TEMP')
    $best = $null
    $bestScore = 0
    $queue = New-Object System.Collections.Queue
    $queue.Enqueue([pscustomobject]@{ Path = $p; Depth = 0 })
    $first = $true
    $visited = 0
    while ($queue.Count -gt 0) {
        $node = $queue.Dequeue()
        if (-not $first) {
            if (& $isRoot $node.Path) {
                $score = 1
                if (Test-Path -LiteralPath (Join-Path $node.Path 'exefs') -PathType Container) { $score += 2 }
                if (Test-Path -LiteralPath (Join-Path $node.Path 'RomfsLiteEX') -PathType Container) { $score += 3 }
                if ((Split-Path -Leaf $node.Path) -eq $script:ZgwTitleId) { $score += 2 }
                if ($score -gt $bestScore) { $best = $node.Path; $bestScore = $score }
                continue
            }
        }
        $first = $false
        if ($node.Depth -ge 3) { continue }
        $children = @()
        try { $children = @(Get-ChildItem -LiteralPath $node.Path -Directory -Force -ErrorAction Stop) } catch { continue }
        foreach ($child in $children) {
            $visited++
            if ($visited -gt 15000) { return $best }
            if ($skipNames -contains $child.Name) { continue }
            if (($child.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { continue }
            $queue.Enqueue([pscustomobject]@{ Path = $child.FullName; Depth = $node.Depth + 1 })
        }
    }
    return $best
}

# ZGW's plugin also carries "UltraCam" strings, so ZGW is checked first.
function Get-ZgwPluginKind {
    param([string]$Path)
    $text = Read-ZgwTextSnippet -Path $Path
    if ($text.Contains('ZGW')) { return 'ZGW' }
    if ($text.Contains('UltraCam')) { return 'UltraCam' }
    if ($text.Contains('WiiXLaunch') -or $text.Contains('wxlm')) { return 'WiiXLaunch' }
    return 'Other'
}

function Get-ZgwInstallInfo {
    param([string]$Path)
    $version = ''
    $versionFile = Join-Path $Path 'build-kit\VERSION'
    if (Test-Path -LiteralPath $versionFile -PathType Leaf) {
        try { $version = (Get-Content -LiteralPath $versionFile -Raw -ErrorAction Stop).Trim() } catch { $version = '' }
    }
    $logTime = $null
    $logFile = Join-Path $Path 'logs\totk.log'
    if (Test-Path -LiteralPath $logFile -PathType Leaf) {
        try { $logTime = (Get-Item -LiteralPath $logFile).LastWriteTime } catch { }
    }
    return [pscustomobject]@{
        Path             = $Path
        Version          = $version
        VersionSupported = (Test-ZgwRelease $version)
        LogTime          = $logTime
        HasMod           = (Test-Path -LiteralPath (Join-Path $Path 'mods\ZGW') -PathType Container)
    }
}

# Looks for TotK Recomp installs near the top of each fixed drive, in Program
# Files and in the user profile. Only a convenience: Browse always works.
function Find-ZgwRecompFolders {
    param([int]$MaxDirectories = 20000)

    $results = New-Object System.Collections.Generic.List[object]
    $seen = @{}
    $roots = New-Object System.Collections.Generic.List[string]
    foreach ($drive in @(Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
        if ($drive.Root -and $drive.Root -match '^[A-Za-z]:\\$') { $roots.Add($drive.Root) }
    }
    foreach ($extra in @($env:ProgramFiles, ${env:ProgramFiles(x86)}, (Join-Path $env:LOCALAPPDATA 'Programs'), $env:USERPROFILE)) {
        if ($extra -and (Test-Path -LiteralPath $extra -PathType Container)) { $roots.Add($extra) }
    }

    $skipNames = @('Windows', 'Windows.old', 'Windows.old.000', 'Windows.old.001', '$Recycle.Bin',
        'System Volume Information', 'node_modules', '.git', '.cache', 'AppData', 'ProgramData', 'Temp', 'TEMP')
    $visited = 0

    foreach ($root in $roots) {
        $stack = New-Object System.Collections.Stack
        $stack.Push([pscustomobject]@{ Path = $root; Depth = 0 })
        while ($stack.Count -gt 0) {
            $node = $stack.Pop()
            if ($node.Depth -ge 2) { continue }
            $children = @()
            try { $children = @(Get-ChildItem -LiteralPath $node.Path -Directory -Force -ErrorAction Stop) } catch { continue }
            foreach ($child in $children) {
                $visited++
                if ($visited -gt $MaxDirectories) { return $results.ToArray() }
                if ($skipNames -contains $child.Name) { continue }
                if (($child.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { continue }
                $key = $child.FullName.ToLowerInvariant()
                if ($seen.ContainsKey($key)) { continue }
                $seen[$key] = $true
                if (Test-Path -LiteralPath (Join-Path $child.FullName 'totk.exe') -PathType Leaf) {
                    $results.Add((Get-ZgwInstallInfo -Path $child.FullName))
                } else {
                    $stack.Push([pscustomobject]@{ Path = $child.FullName; Depth = $node.Depth + 1 })
                }
            }
        }
    }
    return $results.ToArray()
}

# TKMM's own settings remember where it merged last.
function Get-ZgwTkmmMergeOutput {
    if (-not $env:LOCALAPPDATA) { return $null }
    $folders = @()
    try { $folders = @(Get-ChildItem -LiteralPath $env:LOCALAPPDATA -Directory -Filter 'tkmm*' -ErrorAction Stop) } catch { return $null }
    foreach ($folder in $folders) {
        $config = Join-Path $folder.FullName 'Config.json'
        if (-not (Test-Path -LiteralPath $config -PathType Leaf)) { continue }
        $json = $null
        try { $json = Get-Content -LiteralPath $config -Raw -ErrorAction Stop | ConvertFrom-Json } catch { continue }
        if (-not $json) { continue }
        $candidates = New-Object System.Collections.Generic.List[string]
        if ($json.PSObject.Properties.Name -contains 'MergeOutput' -and $json.MergeOutput) {
            $candidates.Add([string]$json.MergeOutput)
        }
        if ($json.PSObject.Properties.Name -contains 'ExportLocations') {
            foreach ($location in @($json.ExportLocations)) {
                if ($location) { $candidates.Add([string]$location) }
            }
        }
        foreach ($candidate in $candidates) {
            $full = ConvertTo-ZgwFullPath $candidate
            if (-not $full) { continue }
            $root = Get-ZgwTitleRoot -Path $full
            if ($root) { return $root }
        }
    }
    return $null
}

# The processes that can lock a game folder: the game itself and its rebuild window, both totk.exe. Only those are asked
# for their path, because reading it for every running process is slow under Windows PowerShell.
function Get-ZgwRunningProcesses {
    param([string]$Game)
    $found = New-Object System.Collections.Generic.List[string]
    if (-not $Game) { return @() }
    $exe = Join-Path $Game 'totk.exe'
    $candidates = @()
    try {
        $candidates = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -like 'totk*' })
    } catch { $candidates = @() }
    foreach ($process in $candidates) {
        $processPath = $null
        try { $processPath = $process.Path } catch { $processPath = $null }
        if (-not $processPath) {
            # The path can be unreadable (another user's process); the name is enough then.
            $found.Add($process.ProcessName)
            continue
        }
        if ($processPath.Equals($exe, [StringComparison]::OrdinalIgnoreCase) -or
            $processPath.StartsWith(($Game + '\'), [StringComparison]::OrdinalIgnoreCase)) {
            $found.Add($process.ProcessName)
        }
    }
    return @($found | Sort-Object -Unique)
}

function Get-ZgwFreeSpace {    param([string]$Path)
    try {
        $full = ConvertTo-ZgwFullPath $Path
        if (-not $full) { return $null }
        $root = [IO.Path]::GetPathRoot($full)
        if (-not $root) { return $null }
        $drive = New-Object System.IO.DriveInfo($root)
        if (-not $drive.IsReady) { return $null }
        return [pscustomobject]@{
            Free  = [int64]$drive.AvailableFreeSpace
            Total = [int64]$drive.TotalSize
        }
    } catch {
        return $null
    }
}

# ---------------------------------------------------------------------------
# Reading the TKMM merge result
# ---------------------------------------------------------------------------

function Add-ZgwRomfsFiles {
    param(
        [string]$Dir,
        [string]$Label,
        $Files,
        $Conflicts,
        $Seen
    )
    if (-not (Test-Path -LiteralPath $Dir -PathType Container)) { return }
    $list = @()
    try { $list = @(Get-ChildItem -LiteralPath $Dir -Recurse -File -Force -ErrorAction Stop) }
    catch { throw ('Could not read "' + $Dir + '": ' + $_.Exception.Message) }
    foreach ($file in $list) {
        if (($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) { continue }
        $relative = $file.FullName.Substring($Dir.Length).TrimStart('\')
        $key = $relative.ToLowerInvariant()
        if ($Seen.ContainsKey($key)) {
            $Conflicts.Add([pscustomobject]@{
                Rel        = $relative
                KeptFrom   = $Seen[$key]
                DroppedFrom = $Label
            })
            continue
        }
        $Seen[$key] = $Label
        $Files.Add([pscustomobject]@{
            Rel    = $relative
            Full   = $file.FullName
            Length = [int64]$file.Length
            From   = $Label
        })
    }
}

# Which game update the merge is for, from what it carries: the exefs .ips name (a build id) and the Product number in
# ZGW's file names. Returns the version, how it was decided, and whether it was recognised at all.
function Get-ZgwMergeTarget {
    param($ExefsFiles, $RomfsFiles)

    $id = ''
    foreach ($file in $ExefsFiles) {
        # exefs entries carry Name (they sit flat in exefs); romfs entries carry Rel.
        $name = [string]$file.Name
        if (-not $name) { $name = [string]$file.Rel }
        if ($name -match '([0-9A-Fa-f]{16})[0-9A-Fa-f]*\.ips$') { $id = $Matches[1].ToUpperInvariant(); break }
    }
    $product = ''
    foreach ($file in $RomfsFiles) {
        if ($file.Rel -match 'Shader\\material\.Product\.(\d+)\.') { $product = $Matches[1]; break }
    }
    if (-not $product) {
        foreach ($file in $RomfsFiles) {
            if ($file.Rel -match '\.Product\.(\d+)\.') { $product = $Matches[1]; break }
        }
    }

    $version = $null
    $evidence = ''
    if ($id -and $script:ZgwBuildIds.ContainsKey($id)) {
        $version = $script:ZgwBuildIds[$id]
        $evidence = 'the exefs build id ' + $id
    } elseif ($product -and $script:ZgwProductVersions.ContainsKey($product)) {
        $version = $script:ZgwProductVersions[$product]
        $evidence = 'the product number ' + $product + ' in its file names'
    } elseif ($id) {
        $evidence = 'the exefs build id ' + $id + ', which is not one this tool knows'
    } elseif ($product) {
        $evidence = 'the product number ' + $product + ', which is not one this tool knows'
    } else {
        $evidence = 'nothing in it names a game update'
    }

    return [pscustomobject]@{
        BuildId     = $id
        Product     = $product
        GameVersion = $version
        Evidence    = $evidence
    }
}
function Get-ZgwSourceInventory {
    param(
        [string]$Path,
        [scriptblock]$Log,
        [switch]$Quick
    )

    $root = Get-ZgwTitleRoot -Path $Path
    if (-not $root) {
        throw ('No TKMM merge result in "' + [string]$Path + '". Pick the folder TKMM merged into: it holds a RomfsLiteEX or romfs folder, and an exefs folder, sometimes inside atmosphere\contents\' + $script:ZgwTitleId + '.')
    }
    Write-ZgwLog $Log ('Using the TKMM merge result in ' + $root) 'step'

    $partNames = New-Object System.Collections.Generic.List[string]
    $romfsFiles = New-Object System.Collections.Generic.List[object]
    $conflicts = New-Object System.Collections.Generic.List[object]
    $seen = @{}
    $hasRomfs = $false

    $lite = Join-Path $root 'RomfsLiteEX'
    $parts = @()
    if (Test-Path -LiteralPath $lite -PathType Container) {
        $partDirs = @(Get-ChildItem -LiteralPath $lite -Directory -Force -ErrorAction SilentlyContinue)
        $parts = @($partDirs | ForEach-Object {
            $number = [int64]::MaxValue
            if ($_.Name -match '(\d+)\s*$') { $number = [int64]$Matches[1] }
            [pscustomobject]@{ Dir = $_; Sort = $number }
        } | Sort-Object Sort, @{ Expression = { $_.Dir.Name } })
        if ($parts.Count -gt 0) { $hasRomfs = $true }
    }

    $plainFolders = @()
    foreach ($plain in @('romfs', 'romfslite')) {
        $plainPath = Join-Path $root $plain
        if (Test-Path -LiteralPath $plainPath -PathType Container) {
            $plainFolders += $plain
            $hasRomfs = $true
        }
    }

    if (-not $Quick) {
        foreach ($part in $parts) {
            $partNames.Add($part.Dir.Name)
            Add-ZgwRomfsFiles -Dir $part.Dir.FullName -Label ('RomfsLiteEX\' + $part.Dir.Name) -Files $romfsFiles -Conflicts $conflicts -Seen $seen
        }
        foreach ($plain in $plainFolders) {
            Add-ZgwRomfsFiles -Dir (Join-Path $root $plain) -Label $plain -Files $romfsFiles -Conflicts $conflicts -Seen $seen
        }
    } else {
        foreach ($part in $parts) { $partNames.Add($part.Dir.Name) }
    }

    # exefs: everything is kept except plugins TotK Recomp cannot run.
    $exefsFiles = New-Object System.Collections.Generic.List[object]
    $exefsSkipped = New-Object System.Collections.Generic.List[object]
    $hasZgwPlugin = $false
    $exefsPath = Join-Path $root 'exefs'
    if (Test-Path -LiteralPath $exefsPath -PathType Container) {
        foreach ($file in @(Get-ChildItem -LiteralPath $exefsPath -File -Force -ErrorAction SilentlyContinue)) {
            $kind = 'Other'
            if ($file.Name -match '^subsdk\d*$') { $kind = Get-ZgwPluginKind -Path $file.FullName }
            if ($kind -eq 'ZGW') { $hasZgwPlugin = $true }
            if ($kind -eq 'UltraCam') {
                $exefsSkipped.Add([pscustomobject]@{
                    Name   = $file.Name
                    Reason = 'UltraCam cannot run in TotK Recomp, and the port has its own resolution and upscaling options.'
                })
                continue
            }
            if ($kind -eq 'WiiXLaunch') {
                $exefsSkipped.Add([pscustomobject]@{
                    Name   = $file.Name
                    Reason = 'WiiXLaunch is a Switch-only loader that TotK Recomp cannot run.'
                })
                continue
            }
            $exefsFiles.Add([pscustomobject]@{
                Name   = $file.Name
                Full   = $file.FullName
                Length = [int64]$file.Length
                Kind   = $kind
            })
        }
    }

    # cheats, if the export has them
    $cheatFiles = New-Object System.Collections.Generic.List[object]
    $cheatsPath = Join-Path $root 'cheats'
    $hasCheats = (Test-Path -LiteralPath $cheatsPath -PathType Container)
    if ($hasCheats -and -not $Quick) {
        foreach ($file in @(Get-ChildItem -LiteralPath $cheatsPath -Recurse -File -Force -ErrorAction SilentlyContinue)) {
            $cheatFiles.Add([pscustomobject]@{
                Rel    = $file.FullName.Substring($cheatsPath.Length).TrimStart('\')
                Full   = $file.FullName
                Length = [int64]$file.Length
            })
        }
    }

    # ZGW's shader file: without it outfits and armour can be invisible.
    $shaderPresent = $null
    if (-not $Quick) {
        $shaderPresent = $false
        $probeName = [IO.Path]::GetFileName($script:ZgwShaderProbe)
        foreach ($file in $romfsFiles) {
            if ($file.Rel -ieq $script:ZgwShaderProbe -or [IO.Path]::GetFileName($file.Rel) -match $script:ZgwShaderProbePattern) {
                $shaderPresent = $true
                break
            }
        }
    }

    $romfsBytes = [int64]0
    foreach ($file in $romfsFiles) { $romfsBytes += $file.Length }
    $exefsBytes = [int64]0
    foreach ($file in $exefsFiles) { $exefsBytes += $file.Length }
    $cheatsBytes = [int64]0
    foreach ($file in $cheatFiles) { $cheatsBytes += $file.Length }

    $warnings = New-Object System.Collections.Generic.List[string]
    if (-not $hasRomfs) {
        $warnings.Add('The merge result has no RomfsLiteEX or romfs folder. Only its exefs files would be installed.')
    }
    if (-not $hasZgwPlugin) {
        $warnings.Add('No ZGW plugin (exefs\subsdk*) was found. Is ZGW ticked in the TKMM profile you merged? The mod would be installed without its code.')
    }
    if ($shaderPresent -eq $false) {
        $warnings.Add('ZGW''s Shader file (Shader\material.Product.110.product.Nin_NX_NVN.bfsha.zs) was not found in the merge result. Outfits or armour may be invisible. Run the merge again from a complete export.')
    }
    # Which game update this merge is for: ZGW's files and its code patch are made per update.
    $mergeTarget = Get-ZgwMergeTarget -ExefsFiles $exefsFiles -RomfsFiles $romfsFiles
    if (-not $mergeTarget.GameVersion) {
        $warnings.Add('The merge does not say which game update it is for (' + $mergeTarget.Evidence + '). Check the update you picked in TKMM.')
    }
    if ($conflicts.Count -gt 0) {
        $warnings.Add(($conflicts.Count.ToString()) + ' file(s) appeared in more than one part; the copy from the lower-numbered part was kept.')
    }

    return [pscustomobject]@{
        Source           = $Path
        TitleRoot        = $root
        RomfsParts       = $partNames.ToArray()
        HasRomfs         = $hasRomfs
        RomfsFiles       = $romfsFiles.ToArray()
        RomfsBytes       = $romfsBytes
        ConflictingFiles = $conflicts.ToArray()
        ExefsFiles       = $exefsFiles.ToArray()
        ExefsSkipped     = $exefsSkipped.ToArray()
        CheatsFiles      = $cheatFiles.ToArray()
        HasCheats        = $hasCheats
        HasZgwPlugin     = $hasZgwPlugin
        ShaderPresent    = $shaderPresent
        TotalBytes       = ($romfsBytes + $exefsBytes + $cheatsBytes)
        TotalFiles       = ($romfsFiles.Count + $exefsFiles.Count + $cheatFiles.Count)
        Warnings         = $warnings.ToArray()
        Quick            = [bool]$Quick
        Merge            = $mergeTarget
    }
}

# ---------------------------------------------------------------------------
# Checking the game folder
# ---------------------------------------------------------------------------

function Test-ZgwGameFolder {
    param(
        [string]$Path,
        [string]$Name = $script:ZgwDefaultName
    )

    $result = [pscustomobject]@{
        Ok               = $false
        Path             = ''
        TotkExe          = ''
        BuildKit         = ''
        Version          = ''
        VersionSupported = $false
        ModsPath         = ''
        CachePath        = ''
        ModPath          = ''
        ModInstalled     = $false
        BaseExefsStrays  = @()
        Running          = @()
        Blocking         = @()
        Warnings         = @()
    }
    $result.Blocking = New-Object System.Collections.Generic.List[string]
    $result.Warnings = New-Object System.Collections.Generic.List[string]

    $full = ConvertTo-ZgwFullPath $Path
    $result.Path = $full
    if (-not $full) {
        $result.Blocking.Add('Choose your TotK Recomp folder first.')
        return $result
    }
    if (-not (Test-Path -LiteralPath $full -PathType Container)) {
        $result.Blocking.Add('That folder does not exist: ' + $full)
        return $result
    }

    $exe = Join-Path $full 'totk.exe'
    if (Test-Path -LiteralPath $exe -PathType Leaf) {
        $result.TotkExe = $exe
    } else {
        $result.Blocking.Add('No totk.exe in that folder. Pick the TotK Recomp folder itself (the one with totk.exe in it).')
    }

    $result.BuildKit = Join-Path $full 'build-kit'
    $versionFile = Join-Path $result.BuildKit 'VERSION'
    if (Test-Path -LiteralPath $versionFile -PathType Leaf) {
        try { $result.Version = (Get-Content -LiteralPath $versionFile -Raw -ErrorAction Stop).Trim() } catch { $result.Version = '' }
    }
    if (-not $result.Version) {
        $result.Blocking.Add('No build-kit\VERSION in that folder. That does not look like a TotK Recomp install.')
    }
    $result.VersionSupported = (Test-ZgwRelease $result.Version)
    $result.ModsPath = Join-Path $full 'mods'
    $result.CachePath = Join-Path $full 'build-cache'
    $result.ModPath = Join-Path $result.ModsPath $Name
    $result.ModInstalled = (Test-Path -LiteralPath $result.ModPath -PathType Container)

    # The game's own exefs must hold nothing but the base modules. A mod plugin
    # in there breaks the memory layout.
    $baseExefs = Join-Path $full 'exefs'
    if (Test-Path -LiteralPath $baseExefs -PathType Container) {
        foreach ($file in @(Get-ChildItem -LiteralPath $baseExefs -File -Force -ErrorAction SilentlyContinue)) {
            if ($file.Name -ne 'subsdk0' -and ($file.Name -match '^subsdk\d*$' -or $file.Name -match '\.ips$')) {
                $result.BaseExefsStrays += $file.Name
            }
        }
    }
    if ($result.BaseExefsStrays.Count -gt 0) {
        $result.Blocking.Add('The game''s own exefs folder has mod files in it (' + ($result.BaseExefsStrays -join ', ') + '). Those break the game''s memory layout. Move them out of exefs first.')
    }

    $result.Running = @(Get-ZgwRunningProcesses -Game $full)
    if ($result.Running.Count -gt 0) {
        $names = @($result.Running | ForEach-Object { $_ + '.exe' })
        $result.Blocking.Add('TotK Recomp is running (' + ($names -join ', ') + '). Close the game and its rebuild window first.')
    }

    if ($result.Version -and -not $result.VersionSupported) {
        $result.Warnings.Add('This tool knows TotK Recomp ' + $script:ZgwSupportedText + '; this install is ' + $result.Version + '. The mod folder can still be built, but the build-file patch is made for the 0.5.1 line only - TotK Recomp 0.5.2 and newer are not supported.')
    }

    $result.Ok = ($result.Blocking.Count -eq 0)
    return $result
}

# ---------------------------------------------------------------------------
# The TotK Recomp build-file patch
# ---------------------------------------------------------------------------

function Get-ZgwPatchSpec {
    param([string]$ScriptRoot = $PSScriptRoot)
    $spec = New-Object System.Collections.Generic.List[object]
    foreach ($entry in $script:ZgwPatchFiles) {
        $source = Join-Path (Join-Path $ScriptRoot 'patch') $entry.Rel
        $ok = $false
        if (Test-Path -LiteralPath $source -PathType Leaf) {
            try { $ok = ((Get-ZgwFileSha256 $source) -eq $entry.New) } catch { $ok = $false }
        }
        $spec.Add([pscustomobject]@{
            Rel        = $entry.Rel
            Orig       = $entry.Orig
            Old        = $entry.Old
            New        = $entry.New
            SourcePath = $source
            SourceOk   = $ok
        })
    }
    return $spec
}

# BuiltIn is a complete release set. Otherwise classify each file separately:
#   Original  the untouched release file                                    -> keep it as .orig, then patch
#   Outdated  the file an older ZGW tool wrote, which the 1.3 line ships     -> keep it if no .orig yet, upgrade it
#   Patched   the file this tool writes                                     -> nothing to do
#   Other     anything else                                                 -> stop without changing a file
# An Outdated file is a file an older ZGW tool wrote (the 1.2.1-era plugin checker b5971a3e..., the 1.3.5-line checker,
# the getter-fix checker). Those versions run ZGW on game 1.2.1 or refuse the 1.4.3 plugin or the trampoline line, so
# the tool upgrades them instead of calling them "already patched".
function Test-ZgwPatchState {
    param([string]$Game, $Spec)

    $builtIn = $Spec.Count -eq $script:ZgwBuiltIn.Count
    $rows = New-Object System.Collections.Generic.List[object]
    foreach ($file in $Spec) {
        $target = Join-Path (Join-Path $Game 'build-kit') $file.Rel
        $state = 'Missing'
        $hash = ''
        if (Test-Path -LiteralPath $target -PathType Leaf) {
            try { $hash = Get-ZgwFileSha256 $target } catch { $hash = '' }
            if ($hash -eq $file.New) { $state = 'Patched' }
            elseif ($file.Old -and @($file.Old) -contains $hash) { $state = 'Outdated' }
            elseif ($hash -eq $file.Orig) { $state = 'Original' }
            elseif ($hash) { $state = 'Other' }
        }
        if (-not $hash -or $hash -ne $script:ZgwBuiltIn[$file.Rel]) { $builtIn = $false }
        # The backup holds whatever the install had before this tool touched the file: the release's own file
        # (Original), or on the 1.3 line the older ZGW file that release ships (Outdated). Both are valid to restore.
        $backup = $target + '.orig'
        $backupState = 'Missing'
        if (Test-Path -LiteralPath $backup -PathType Leaf) {
            try {
                $backupHash = Get-ZgwFileSha256 $backup
                if ($backupHash -eq $file.Orig -or ($file.Old -and @($file.Old) -contains $backupHash)) { $backupState = 'Original' }
                else { $backupState = 'Other' }
            } catch { $backupState = 'Unreadable' }
        }
        $rows.Add([pscustomobject]@{
            Rel         = $file.Rel
            Target      = $target
            Orig        = $file.Orig
            New         = $file.New
            SourcePath  = $file.SourcePath
            SourceOk    = $file.SourceOk
            State       = $state
            Backup      = $backup
            BackupState = $backupState
        })
    }

    $states = @($rows | ForEach-Object { $_.State })
    $patched = @($states | Where-Object { $_ -eq 'Patched' }).Count
    $original = @($states | Where-Object { $_ -eq 'Original' }).Count
    $outdated = @($states | Where-Object { $_ -eq 'Outdated' }).Count
    $overall = 'Mixed'
    if ($builtIn) {
        $overall = 'BuiltIn'
        foreach ($row in $rows) { $row.State = 'BuiltIn' }
    } elseif ($states -contains 'Missing') { $overall = 'Missing' }
    elseif ($states -contains 'Other') { $overall = 'Unsupported' }
    elseif ($patched -eq $states.Count) { $overall = 'Patched' }
    elseif ($original -eq $states.Count) { $overall = 'Original' }
    elseif (($patched + $outdated) -eq $states.Count -and $outdated -gt 0) { $overall = 'Outdated' }

    $reason = ''
    switch ($overall) {
        'Missing' {
            $missing = @($rows | Where-Object State -eq 'Missing' | ForEach-Object Rel)
            $reason = 'Missing or unreadable in build-kit: ' + ($missing -join ', ') + '. Repair the install with TotK Setup and try again. [ZGW-KIT-MISSING]'
        }
        'Unsupported' {
            $unknown = @($rows | Where-Object State -eq 'Other' | ForEach-Object Rel)
            $reason = 'Unrecognized build files: ' + ($unknown -join ', ') + '. Left unchanged. Check for a converter update for your release. If the files were edited, restore the matching build kit. [ZGW-KIT-UNKNOWN]'
        }
        'Mixed' {
            $reason = 'Only some of TotK Recomp''s build files are patched. Run the patch again, or reinstall TotK Recomp.'
        }
        'Outdated' {
            $reason = 'TotK Recomp''s build files are older ones: an older ZGW patch (the plugin checker b5971a3e refuses the 1.4.3 plugin), or the plugin start of releases 1.3.5.3 and 1.3.5.4 (its cache-sync change makes the 1.2.1 plugin refused). This tool replaces them with the files that run ZGW on both game updates.'
        }
    }

    return [pscustomobject]@{
        Overall      = $overall
        Rows         = $rows.ToArray()
        Reason       = $reason
        PatchFilesOk = (@($Spec | Where-Object { -not $_.SourceOk }).Count -eq 0)
    }
}

function Invoke-ZgwBuildPatch {
    param(
        [string]$Game,
        $Spec,
        [scriptblock]$Log,
        [switch]$Restore
    )

    $state = Test-ZgwPatchState -Game $Game -Spec $Spec

    if ($state.Overall -eq 'BuiltIn') { return 'BuiltIn' }
    if ($Restore) {
        if ($state.Overall -eq 'Original') {
            Write-ZgwLog $Log 'TotK Recomp''s build files are already the originals.'
            return 'AlreadyOriginal'
        }
        if ($state.Overall -eq 'Missing' -or $state.Overall -eq 'Unsupported') {
            throw ('The build files were not restored: ' + $state.Reason)
        }
        foreach ($row in $state.Rows) {
            if ($row.State -ne 'Patched') { continue }
            if ($row.BackupState -ne 'Original') {
                throw ('Cannot restore ' + $row.Rel + ': its original backup (' + $row.Rel + '.orig) is missing or is not a file this install had before the patch. Reinstall TotK Recomp, or copy the file from a fresh install.')
            }
        }
        foreach ($row in $state.Rows) {
            if ($row.State -ne 'Patched') { continue }
            Copy-Item -LiteralPath $row.Backup -Destination $row.Target -Force
            Write-ZgwLog $Log ('Restored ' + $row.Rel) 'step'
        }
        $after = Test-ZgwPatchState -Game $Game -Spec $Spec
        $left = @($after.Rows | Where-Object { $_.State -eq 'Patched' })
        if ($left.Count -gt 0) {
            throw ('Restore did not complete: ' + ((@($left | ForEach-Object { $_.Rel })) -join ', ') + ' is still patched.')
        }
        return 'Restored'
    }

    if ($state.Overall -eq 'Patched') {
        Write-ZgwLog $Log 'TotK Recomp''s build files are already patched.'
        return 'AlreadyPatched'
    }
    if ($state.Overall -eq 'Missing' -or $state.Overall -eq 'Unsupported') {
        throw $state.Reason
    }
    foreach ($row in $state.Rows) {
        if ($row.State -ne 'Patched' -and -not $row.SourceOk) {
            throw ('The patch copy of ' + $row.Rel + ' is missing or damaged. Re-download this tool''s folder and try again.')
        }
    }
    $changed = 0
    $upgraded = 0
    foreach ($row in $state.Rows) {
        if ($row.State -eq 'Patched') {
            Write-ZgwLog $Log ($row.Rel + ': already patched') 'info'
            continue
        }
        # Keep the file this install had before the patch as .orig, unless a valid one is there already.
        if ((Test-Path -LiteralPath $row.Target -PathType Leaf) -and -not (Test-Path -LiteralPath $row.Backup -PathType Leaf)) {
            Copy-Item -LiteralPath $row.Target -Destination $row.Backup -Force
        }
        Copy-Item -LiteralPath $row.SourcePath -Destination $row.Target -Force
        if ((Get-ZgwFileSha256 $row.Target) -ne $row.New) {
            if (Test-Path -LiteralPath $row.Backup -PathType Leaf) {
                Copy-Item -LiteralPath $row.Backup -Destination $row.Target -Force
            }
            throw ('The patched ' + $row.Rel + ' did not verify, so the original was put back. Nothing else was changed.')
        }
        $changed++
        if ($row.State -eq 'Outdated') {
            $upgraded++
            Write-ZgwLog $Log ('Upgraded ' + $row.Rel + ' from the older ZGW patch') 'step'
        } else {
            Write-ZgwLog $Log ('Patched ' + $row.Rel + ' (the original is kept as ' + $row.Rel + '.orig)') 'step'
        }
    }
    if ($upgraded -gt 0) { return 'Upgraded' }
    return 'Patched'
}

function Clear-ZgwBuildCache {
    param([string]$Game, [scriptblock]$Log)
    $cache = Join-Path $Game 'build-cache'
    foreach ($name in @('plugins.status', 'rebuild.skip')) {
        $path = Join-Path $cache $name
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            try {
                Remove-Item -LiteralPath $path -Force -ErrorAction Stop
                Write-ZgwLog $Log ('Cleared build-cache\' + $name) 'info'
            } catch {
                Write-ZgwLog $Log ('Could not remove build-cache\' + $name + ' (is the game running?): ' + $_.Exception.Message) 'warn'
            }
        }
    }
}

# A fingerprint of the code a mod carries: the files in its exefs. Romfs-only updates leave it alone, so the install
# can keep the last plugin verdict and skip a rebuild it does not need; a new plugin or patch file changes it.
function Get-ZgwPluginSignature {
    param([string]$Path)
    if (-not $Path -or -not (Test-Path -LiteralPath $Path -PathType Container)) { return '' }
    $parts = New-Object System.Collections.Generic.List[string]
    foreach ($file in @(Get-ChildItem -LiteralPath $Path -File -Force -ErrorAction SilentlyContinue | Sort-Object Name)) {
        $hash = ''
        try { $hash = Get-ZgwFileSha256 $file.FullName } catch { $hash = '' }
        $parts.Add($file.Name + '|' + $file.Length + '|' + $hash)
    }
    return ($parts -join ';')
}

# ---------------------------------------------------------------------------
# Install / uninstall
# ---------------------------------------------------------------------------

function Invoke-ZgwInstall {
    param(
        [string]$Source,
        [string]$Game,
        [string]$Name = $script:ZgwDefaultName,
        [scriptblock]$Log,
        [string]$ScriptRoot = $PSScriptRoot,
        [bool]$ReplaceExisting = $true
    )

    $stopwatch = [Diagnostics.Stopwatch]::StartNew()
    $result = [pscustomobject]@{
        Ok           = $false
        Message      = ''
        Files        = 0
        Bytes        = [int64]0
        Conflicts    = 0
        Skipped      = @()
        Warnings     = @()
        Version      = ''
        PatchState   = ''
        PatchMessage = ''
        ModPath      = ''
        PluginsChanged = $false
        Seconds      = 0
    }
    $warnings = New-Object System.Collections.Generic.List[string]

    try {
        $gamePath = ConvertTo-ZgwFullPath $Game
        Write-ZgwLog $Log 'Checking the TotK Recomp folder...' 'step'
        $gameInfo = Test-ZgwGameFolder -Path $gamePath -Name $Name
        if (-not $gameInfo.Ok) { throw (($gameInfo.Blocking) -join ' ') }
        $result.Version = $gameInfo.Version
        foreach ($warning in $gameInfo.Warnings) {
            $warnings.Add($warning)
            Write-ZgwLog $Log $warning 'warn'
        }
        Write-ZgwLog $Log ('TotK Recomp ' + $gameInfo.Version + ' found in ' + $gameInfo.Path) 'info'

        Write-ZgwLog $Log 'Reading the TKMM merge result...' 'step'
        $inventory = Get-ZgwSourceInventory -Path $Source -Log $Log
        foreach ($skipped in $inventory.ExefsSkipped) {
            Write-ZgwLog $Log ('Left out ' + $skipped.Name + ': ' + $skipped.Reason) 'info'
        }
        foreach ($warning in $inventory.Warnings) {
            $warnings.Add($warning)
            Write-ZgwLog $Log $warning 'warn'
        }

        # The merge and the install must be for the same game update: ZGW's files and its code patch are made per update.
        $installGame = ''
        $installJson = Join-Path $gameInfo.Path 'totk-install.json'
        if (Test-Path -LiteralPath $installJson -PathType Leaf) {
            try { $installGame = ([string](Get-Content -LiteralPath $installJson -Raw -ErrorAction Stop | ConvertFrom-Json).version).Trim() } catch { $installGame = '' }
        }
        if ($inventory.Merge.GameVersion) {
            if ($installGame -and $inventory.Merge.GameVersion -ne $installGame) {
                $mismatch = 'This merge is made for game update ' + $inventory.Merge.GameVersion + ' (' + $inventory.Merge.Evidence +
                            '), but this install is ' + $installGame + '. ZGW''s files and code patch are made per update, so the mod will not load correctly. Merge again in TKMM for ' + $installGame + '.'
                $warnings.Add($mismatch)
                Write-ZgwLog $Log $mismatch 'warn'
            } else {
                Write-ZgwLog $Log ('Merge is for game update ' + $inventory.Merge.GameVersion + ' (' + $inventory.Merge.Evidence + '); the install is ' + $installGame + '.') 'info'
            }
        }
        foreach ($conflict in @($inventory.ConflictingFiles | Select-Object -First 5)) {
            Write-ZgwLog $Log ('Overlapping file ' + $conflict.Rel + ': kept ' + $conflict.KeptFrom + ', left out ' + $conflict.DroppedFrom) 'warn'
        }
        if ($inventory.ConflictingFiles.Count -gt 5) {
            Write-ZgwLog $Log ('... and ' + ($inventory.ConflictingFiles.Count - 5) + ' more overlapping files.') 'warn'
        }

        # Guards: never copy the game into itself, and never delete the source.
        $sourceRoot = $inventory.TitleRoot
        $modsPath = $gameInfo.ModsPath
        $finalPath = Join-Path $modsPath $Name
        if ([string]::Equals($sourceRoot, $gameInfo.Path, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'The source folder and the game folder are the same. Pick the folder TKMM merged into, not the TotK Recomp folder.'
        }
        if ([string]::Equals($sourceRoot, $finalPath, [StringComparison]::OrdinalIgnoreCase) -or
            $sourceRoot.StartsWith(($finalPath + '\'), [StringComparison]::OrdinalIgnoreCase)) {
            throw 'The folder you picked is the ZGW mod folder in the game (or inside it). Pick the folder TKMM merged into.'
        }
        if ($sourceRoot.StartsWith(($gameInfo.Path + '\'), [StringComparison]::OrdinalIgnoreCase)) {
            throw 'The folder you picked is inside the game folder. Pick the separate folder TKMM merged into.'
        }
        if ($inventory.RomfsFiles.Count -eq 0 -and $inventory.ExefsFiles.Count -eq 0) {
            throw 'The TKMM merge result has no romfs files and no exefs files. Merge again in TKMM, then pick the folder it wrote to.'
        }

        if ((Test-Path -LiteralPath $finalPath -PathType Container) -and -not $ReplaceExisting) {
            throw ('mods\' + $Name + ' already exists. Remove it first, or allow replacing it.')
        }

        New-ZgwDirectory $modsPath
        $free = Get-ZgwFreeSpace -Path $modsPath
        if ($free) {
            $need = [int64]($inventory.TotalBytes * 1.05) + 300MB
            if ($free.Free -lt $need) {
                throw ('Not enough free space on that drive: ' + (Format-ZgwSize $need) + ' needed, ' + (Format-ZgwSize $free.Free) + ' free. Free some space, then try again.')
            }
        }

        $stamp = [Guid]::NewGuid().ToString('N').Substring(0, 8)
        $stage = Join-Path $modsPath ('.' + $Name + '.installing-' + $stamp)
        $old = Join-Path $modsPath ('.' + $Name + '.old-' + $stamp)
        $totalBytes = [int64]$inventory.TotalBytes
        if ($totalBytes -le 0) { $totalBytes = 1 }
        $copied = 0
        $bytesDone = [int64]0
        $lastReport = [DateTime]::UtcNow
        $swapped = $false
        $pluginsChanged = $true

        try {
            New-ZgwDirectory $stage
            Write-ZgwLog $Log ('Copying ' + $inventory.TotalFiles + ' files (' + (Format-ZgwSize $inventory.TotalBytes) + ')...') 'step'

            foreach ($file in $inventory.RomfsFiles) {
                Copy-ZgwOneFile -From $file.Full -To (Join-Path (Join-Path $stage 'romfs') $file.Rel)
                $copied++
                $bytesDone += $file.Length
                $now = [DateTime]::UtcNow
                if (($now - $lastReport).TotalMilliseconds -ge 400) {
                    $percent = [int](100.0 * $bytesDone / $totalBytes)
                    Write-ZgwLog $Log ('Copying ' + $copied + ' of ' + $inventory.TotalFiles + ' files') 'progress' $percent
                    $lastReport = $now
                }
            }
            foreach ($file in $inventory.ExefsFiles) {
                Copy-ZgwOneFile -From $file.Full -To (Join-Path (Join-Path $stage 'exefs') $file.Name)
                $copied++
                $bytesDone += $file.Length
            }
            foreach ($file in $inventory.CheatsFiles) {
                Copy-ZgwOneFile -From $file.Full -To (Join-Path (Join-Path $stage 'cheats') $file.Rel)
                $copied++
                $bytesDone += $file.Length
            }
            Write-ZgwLog $Log ('Copying ' + $inventory.TotalFiles + ' of ' + $inventory.TotalFiles + ' files') 'progress' 100

            # Check the copy before it replaces anything.
            if ($inventory.ShaderPresent) {
                # Whichever product number the export carries: ...Product.110... for 1.2.1, ...Product.140... for 1.4.3.
                $stagedShader = @(Get-ChildItem -LiteralPath (Join-Path $stage 'romfs\Shader') -File -ErrorAction SilentlyContinue |
                    Where-Object { $_.Name -match $script:ZgwShaderProbePattern })
                if ($stagedShader.Count -eq 0) {
                    throw 'The copy is incomplete: ZGW''s Shader file is missing from the new romfs folder.'
                }
            }
            if ($inventory.HasZgwPlugin) {
                $stageExefs = Join-Path $stage 'exefs'
                $zgwPlugins = @(Get-ChildItem -LiteralPath $stageExefs -File -ErrorAction SilentlyContinue | Where-Object {
                    $_.Name -match '^subsdk\d+$' -and (Get-ZgwPluginKind -Path $_.FullName) -eq 'ZGW'
                })
                if ($zgwPlugins.Count -eq 0) {
                    throw 'The copy is incomplete: ZGW''s plugin is missing from the new exefs folder.'
                }
            }

            Write-ZgwLog $Log 'Copy complete. Putting it in place...' 'step'
            # The last plugin verdict covers the code (the exefs) of the mod that is installed now. Only new plugin or
            # patch files make it out of date: a romfs-only update leaves the verdict right, so the install need not
            # cost a rebuild.
            $pluginsChanged = ((Get-ZgwPluginSignature (Join-Path $finalPath 'exefs')) -ne
                               (Get-ZgwPluginSignature (Join-Path $stage 'exefs')))
            if (Test-Path -LiteralPath $finalPath -PathType Container) {
                Move-Item -LiteralPath $finalPath -Destination $old -Force
            }
            try {
                Move-Item -LiteralPath $stage -Destination $finalPath -Force
                $swapped = $true
            } catch {
                if (Test-Path -LiteralPath $old -PathType Container) {
                    Move-Item -LiteralPath $old -Destination $finalPath -Force
                }
                throw ('Could not put the new mod folder in place: ' + $_.Exception.Message)
            }
        } catch {
            if (-not $swapped) {
                if (Test-Path -LiteralPath $stage) { try { Remove-ZgwTree $stage } catch { } }
                if ((Test-Path -LiteralPath $old -PathType Container) -and -not (Test-Path -LiteralPath $finalPath -PathType Container)) {
                    try { Move-Item -LiteralPath $old -Destination $finalPath -Force } catch { }
                }
            }
            throw
        }

        if (Test-Path -LiteralPath $old -PathType Container) {
            Write-ZgwLog $Log 'Removing the old copy of the mod...' 'step'
            try {
                Remove-ZgwTree $old
            } catch {
                $message = 'The old copy of the mod could not be fully removed (' + $old + '). You can delete that folder by hand.'
                $warnings.Add($message)
                Write-ZgwLog $Log $message 'warn'
            }
        }

        $result.Files = $copied
        $result.Bytes = $bytesDone
        $result.Conflicts = $inventory.ConflictingFiles.Count
        $result.Skipped = $inventory.ExefsSkipped
        $result.ModPath = $finalPath

        # Patch TotK Recomp's build files. A failure here leaves the mod installed.
        Write-ZgwLog $Log 'Checking TotK Recomp''s build files...' 'step'
        $spec = Get-ZgwPatchSpec -ScriptRoot $ScriptRoot
        $patchState = Test-ZgwPatchState -Game $gameInfo.Path -Spec $spec
        if ($patchState.Overall -eq 'BuiltIn') {
            $result.PatchState = 'BuiltIn'
            $result.PatchMessage = 'This release includes ZGW support. No patch needed.'
            Write-ZgwLog $Log $result.PatchMessage 'info'
        } elseif ($patchState.Overall -eq 'Patched') {
            $result.PatchState = 'Patched'
            $result.PatchMessage = 'TotK Recomp''s build files were already patched.'
            Write-ZgwLog $Log $result.PatchMessage 'info'
        } elseif ($patchState.Overall -eq 'Original' -or $patchState.Overall -eq 'Outdated' -or $patchState.Overall -eq 'Mixed') {
            try {
                $patchResult = Invoke-ZgwBuildPatch -Game $gameInfo.Path -Spec $spec -Log $Log
                $result.PatchState = 'Patched'
                if ($patchResult -eq 'Upgraded') {
                    $result.PatchMessage = 'TotK Recomp''s build files were upgraded from the older ZGW patch (the files it had are kept as .orig).'
                } else {
                    $result.PatchMessage = 'TotK Recomp''s build files are patched (the originals are kept as .orig).'
                }
                Write-ZgwLog $Log $result.PatchMessage 'step'
            } catch {
                $result.PatchState = 'NotApplied'
                $result.PatchMessage = 'Build files were not patched. ' + $_.Exception.Message
                $warnings.Add($result.PatchMessage)
                Write-ZgwLog $Log $result.PatchMessage 'warn'
            }
        } else {
            $result.PatchState = 'NotApplied'
            $result.PatchMessage = 'Build files were not patched. ' + $patchState.Reason
            $warnings.Add($result.PatchMessage)
            Write-ZgwLog $Log $result.PatchMessage 'warn'
        }

        # The last plugin verdict is the install's record of what TotK Recomp accepted. New plugin or patch files
        # replace that record, so the build has to run again; a romfs-only update keeps it, and with it the rebuild the
        # install does not need. An install that wrote no build file and no different plugin leaves it alone too.
        $result.PluginsChanged = [bool]$pluginsChanged
        $patchWrote = ($result.PatchState -eq 'Patched' -and $patchState.Overall -ne 'Patched')
        if ($pluginsChanged -or $patchWrote) {
            Clear-ZgwBuildCache -Game $gameInfo.Path -Log $Log
        } else {
            Write-ZgwLog $Log 'Nothing the build depends on changed, so build-cache\plugins.status was left alone: the last verdict still stands and the game starts without a rebuild.' 'info'
        }

        $result.Ok = $true
        $result.Warnings = $warnings.ToArray()
        $result.Seconds = [int]$stopwatch.Elapsed.TotalSeconds
        $summary = 'ZGW is installed in ' + $result.ModPath + ' (' + $result.Files + ' files, ' + (Format-ZgwSize $result.Bytes) + ').'
        if ($result.Conflicts -gt 0) { $summary += ' ' + $result.Conflicts + ' overlapping file(s) were resolved.' }
        $summary += ' ' + $result.PatchMessage
        if (-not $result.PluginsChanged -and -not $patchWrote) {
            $summary += ' The code the build uses did not change, so the next start needs no rebuild.'
        }
        $result.Message = $summary
        return $result
    } catch {
        $message = $_.Exception.Message
        if ($_.Exception -is [System.UnauthorizedAccessException] -or $message -match 'denied') {
            $message += ' Windows refused the write. If TotK Recomp is in Program Files, close this tool, right-click it and choose "Run as administrator".'
        }
        throw $message
    }
}

function Invoke-ZgwUninstall {
    param(
        [string]$Game,
        [string]$Name = $script:ZgwDefaultName,
        [scriptblock]$Log,
        [string]$ScriptRoot = $PSScriptRoot,
        [bool]$RemoveMod = $true,
        [bool]$RestorePatch = $true
    )

    $stopwatch = [Diagnostics.Stopwatch]::StartNew()
    $result = [pscustomobject]@{
        Ok          = $false
        Message     = ''
        ModRemoved  = $false
        PatchState  = ''
        Warnings    = @()
        Seconds     = 0
    }
    $warnings = New-Object System.Collections.Generic.List[string]

    $gamePath = ConvertTo-ZgwFullPath $Game
    if (-not $gamePath -or -not (Test-Path -LiteralPath $gamePath -PathType Container)) {
        throw 'Choose your TotK Recomp folder first.'
    }
    $exe = Join-Path $gamePath 'totk.exe'
    $hasBaseGame = (Test-Path -LiteralPath $exe -PathType Leaf) -or
                   (Test-Path -LiteralPath (Join-Path $gamePath 'build-kit\VERSION') -PathType Leaf)
    if (-not $hasBaseGame) {
        throw 'That does not look like a TotK Recomp folder (no totk.exe or build-kit\VERSION in it).'
    }

    $running = @(Get-ZgwRunningProcesses -Game $gamePath)
    if ($running.Count -gt 0) {
        $names = @($running | ForEach-Object { $_ + '.exe' })
        throw ('TotK Recomp is running (' + ($names -join ', ') + '). Close the game and its rebuild window first.')
    }

    $finalPath = Join-Path (Join-Path $gamePath 'mods') $Name
    if ($RemoveMod -and (Test-Path -LiteralPath $finalPath -PathType Container)) {
        $looksLikeMod = (Test-Path -LiteralPath (Join-Path $finalPath 'romfs') -PathType Container) -or
                        (Test-Path -LiteralPath (Join-Path $finalPath 'exefs') -PathType Container)
        if (-not $looksLikeMod) {
            throw ('mods\' + $Name + ' does not look like the mod folder (no romfs or exefs inside), so it was not deleted.')
        }
        Write-ZgwLog $Log ('Removing mods\' + $Name + '...') 'step'
        Remove-ZgwTree $finalPath
        $result.ModRemoved = $true
        Write-ZgwLog $Log ('Removed mods\' + $Name) 'info'
    } elseif ($RemoveMod) {
        Write-ZgwLog $Log ('mods\' + $Name + ' is not there; nothing to remove.') 'info'
    }

    if ($RestorePatch) {
        $spec = Get-ZgwPatchSpec -ScriptRoot $ScriptRoot
        $state = Test-ZgwPatchState -Game $gamePath -Spec $spec
        if ($state.Overall -eq 'Patched' -or $state.Overall -eq 'Outdated' -or $state.Overall -eq 'Mixed') {
            try {
                Invoke-ZgwBuildPatch -Game $gamePath -Spec $spec -Log $Log -Restore | Out-Null
                $result.PatchState = 'Restored'
                Write-ZgwLog $Log 'Restored the build files this install had before the patch.' 'step'
            } catch {
                $result.PatchState = 'NotRestored'
                $message = 'TotK Recomp''s build files were not restored: ' + $_.Exception.Message
                $warnings.Add($message)
                Write-ZgwLog $Log $message 'warn'
            }
        } elseif ($state.Overall -in @('Original', 'BuiltIn')) {
            $result.PatchState = 'AlreadyOriginal'
            Write-ZgwLog $Log 'TotK Recomp''s build files were already the originals.' 'info'
        } else {
            $result.PatchState = 'NotRestored'
            $message = 'TotK Recomp''s build files were not restored: ' + $state.Reason
            $warnings.Add($message)
            Write-ZgwLog $Log $message 'warn'
        }
    }

    # Only a removal or a restore changes what the build has to accept; an uninstall that did neither leaves the last
    # verdict alone, so it cannot disable a mod that is still installed and working.
    if ($result.ModRemoved -or $result.PatchState -eq 'Restored' -or $result.PatchState -eq 'Patched') {
        Clear-ZgwBuildCache -Game $gamePath -Log $Log
    }

    $result.Ok = $true
    $result.Warnings = $warnings.ToArray()
    $result.Seconds = [int]$stopwatch.Elapsed.TotalSeconds
    $pieces = @()
    if ($result.ModRemoved) { $pieces += 'ZGW was removed from the game.' } else { $pieces += 'There was no ZGW mod folder to remove.' }
    switch ($result.PatchState) {
        'Restored' { $pieces += 'The build files this install had before the patch are back; the next start rebuilds the game without ZGW''s code.' }
        'AlreadyOriginal' { $pieces += 'TotK Recomp''s build files were already the originals.' }
        default { $pieces += $warnings[0] }
    }
    $result.Message = ($pieces -join ' ')
    return $result
}

# ---------------------------------------------------------------------------
# Checking an install: is ZGW there, and did TotK Recomp accept it?
# ---------------------------------------------------------------------------

# build-cache\plugins.status is the build's verdict on every mod plugin it read. tools/exefs_plugins.py writes one line
# per plugin, tab separated:
#   <file hash>  <content hash>  plugin|unsupported  <built-in sets>  <module, N hooks | the first reason>
function Get-ZgwPluginVerdict {
    param(
        [string]$Game,
        [string]$Name = $script:ZgwDefaultName
    )

    $verdict = [pscustomobject]@{
        Present   = $false
        Path      = ''
        Kind      = ''
        Note      = ''
        Modules   = @()
        Hooks     = 0
        Reason    = ''
        Text      = ''
        Written   = $null
        Outdated  = $false
        Stale     = $false
        StaleText = ''
        Exefs     = ''
        Plugins   = @()
        Newest    = $null
    }
    $verdict.Path = Join-Path (Join-Path $Game 'build-cache') 'plugins.status'
    $verdict.Exefs = Join-Path (Join-Path (Join-Path $Game 'mods') $Name) 'exefs'

    # tools/exefs_plugins.py writes one row per plugin across all mods.
    # Match the FNV-1a path key used by runtime/mods_exefs.c.
    $keys = @{}
    if (Test-Path -LiteralPath $verdict.Exefs -PathType Container) {
        $plugins = New-Object System.Collections.Generic.List[string]
        foreach ($file in @(Get-ChildItem -LiteralPath $verdict.Exefs -File -Force -ErrorAction SilentlyContinue)) {
            if ($file.Name -notmatch '^subsdk\d*$' -or (Get-ZgwPluginKind -Path $file.FullName) -ne 'ZGW') { continue }
            $plugins.Add($file.Name)
            $hash = 2166136261L
            foreach ($byte in [Text.Encoding]::UTF8.GetBytes("$Name/exefs/$($file.Name)")) {
                $hash = (($hash -bxor $byte) * 16777619L) -band 4294967295L
            }
            $keys[$hash.ToString('X8')] = $true
            if ($null -eq $verdict.Newest -or $file.LastWriteTime -gt $verdict.Newest) { $verdict.Newest = $file.LastWriteTime }
        }
        $verdict.Plugins = @($plugins | Sort-Object)
    }

    if (Test-Path -LiteralPath $verdict.Path -PathType Leaf) {
        try { $verdict.Written = (Get-Item -LiteralPath $verdict.Path).LastWriteTime } catch { }
        $lines = @()
        try { $lines = @(Get-Content -LiteralPath $verdict.Path -ErrorAction Stop) } catch { $lines = @() }
        $lines = @($lines | Where-Object { $keys.ContainsKey(($_ -split "\t", 2)[0]) })
        $verdict.Present = $lines.Count -gt 0
        $verdict.Text = ($lines -join ' | ')
        $sawPlugin = $false
        $sawUnsupported = $false
        foreach ($line in $lines) {
            $fields = @($line -split "`t")
            if ($fields.Count -lt 3) { continue }
            $kind = $fields[2].Trim()
            $note = ''
            if ($fields.Count -ge 5) { $note = $fields[4].Trim() }
            if ($kind -eq 'plugin') {
                $sawPlugin = $true
                if (-not $verdict.Note) { $verdict.Note = $note }
                if ($note -match '^([^,]+),\s*(\d+)\s+hooks?$') {
                    $verdict.Modules += $Matches[1].Trim()
                    $verdict.Hooks += [int]$Matches[2]
                }
            } elseif ($kind -eq 'unsupported') {
                $sawUnsupported = $true
                if (-not $verdict.Reason -and $note) { $verdict.Reason = $note }
            }
        }
        if ($sawUnsupported) { $verdict.Kind = 'unsupported' }
        elseif ($sawPlugin) { $verdict.Kind = 'plugin' }
        elseif ($lines.Count -gt 0) { $verdict.Kind = 'unknown' }
        # A verdict written before the mod's plugin files changed does not describe the code that is there now.
        if ($verdict.Written -and $verdict.Newest -and $verdict.Newest -gt $verdict.Written.AddSeconds(2)) {
            $verdict.Outdated = $true
        }
    }

    # The build lists a plugin whose start differed from it, and the next start re-checks that one.
    $stalePath = Join-Path (Join-Path $Game 'build-cache') 'plugins.stale'
    if (Test-Path -LiteralPath $stalePath -PathType Leaf) {
        $staleText = ''
        try {
            $staleText = @(Get-Content -LiteralPath $stalePath -ErrorAction Stop |
                Where-Object { $keys.ContainsKey(($_ -split "\t", 2)[0]) }) -join ' '
        } catch { $staleText = '' }
        if ($staleText) {
            $verdict.Stale = $true
            $verdict.StaleText = $staleText
        }
    }

    return $verdict
}

# The installed mod folder: which game update it is for, how big it is, and whether it carries ZGW's code.
function Get-ZgwModState {
    param(
        [string]$Game,
        [string]$Name = $script:ZgwDefaultName
    )

    $mod = [pscustomobject]@{
        Installed = $false
        Path      = ''
        Files     = 0
        Bytes     = [int64]0
        Update    = $null
        Evidence  = ''
        Product   = ''
        BuildId   = ''
        Shader    = ''
        Plugins   = @()
        HasPlugin = $false
    }
    $mod.Path = Join-Path (Join-Path $Game 'mods') $Name
    if (-not (Test-Path -LiteralPath $mod.Path -PathType Container)) { return $mod }
    $mod.Installed = $true

    $files = 0
    $bytes = [int64]0
    try {
        foreach ($file in @(Get-ChildItem -LiteralPath $mod.Path -Recurse -File -Force -ErrorAction SilentlyContinue)) {
            $files++
            $bytes += [int64]$file.Length
        }
    } catch { }
    $mod.Files = $files
    $mod.Bytes = $bytes

    # Which game update the installed mod is for: the same two signals a TKMM merge is recognised by, read from the mod.
    $romfsSignals = New-Object System.Collections.Generic.List[object]
    $shaderDir = Join-Path (Join-Path $mod.Path 'romfs') 'Shader'
    if (Test-Path -LiteralPath $shaderDir -PathType Container) {
        foreach ($file in @(Get-ChildItem -LiteralPath $shaderDir -File -ErrorAction SilentlyContinue)) {
            if ($file.Name -match $script:ZgwShaderProbePattern) {
                $romfsSignals.Add([pscustomobject]@{ Rel = 'Shader\' + $file.Name; Name = $file.Name })
                if (-not $mod.Shader) { $mod.Shader = $file.Name }
            }
        }
    }
    $exefsSignals = New-Object System.Collections.Generic.List[object]
    $exefsDir = Join-Path $mod.Path 'exefs'
    $plugins = New-Object System.Collections.Generic.List[string]
    if (Test-Path -LiteralPath $exefsDir -PathType Container) {
        foreach ($file in @(Get-ChildItem -LiteralPath $exefsDir -File -ErrorAction SilentlyContinue)) {
            $kind = 'Other'
            if ($file.Name -match '^subsdk\d+$') {
                $kind = Get-ZgwPluginKind -Path $file.FullName
                $plugins.Add($file.Name)
                if ($kind -eq 'ZGW') { $mod.HasPlugin = $true }
            }
            $exefsSignals.Add([pscustomobject]@{ Rel = $file.Name; Name = $file.Name; Kind = $kind })
        }
    }
    $mod.Plugins = @($plugins | Sort-Object)
    $target = Get-ZgwMergeTarget -ExefsFiles $exefsSignals.ToArray() -RomfsFiles $romfsSignals.ToArray()
    $mod.Update = $target.GameVersion
    $mod.Evidence = $target.Evidence
    $mod.Product = $target.Product
    $mod.BuildId = $target.BuildId
    return $mod
}

# Everything one install needs, in the order that decides it: the folder, its release, the build files, the mod and the
# verdict the build recorded. Read-only: nothing here changes a file.
function Get-ZgwInstallState {
    param(
        [string]$Game,
        [string]$Name = $script:ZgwDefaultName,
        [string]$ScriptRoot = $PSScriptRoot
    )

    $state = [pscustomobject]@{
        Ok               = $false
        Path             = ''
        Exists           = $false
        Exe              = ''
        Release          = ''
        ReleaseSupported = $false
        GameUpdate       = ''
        Running          = @()
        Checks           = @()
        Patch            = $null
        Mod              = $null
        Verdict          = $null
        CanLaunch        = $false
        NextStep         = ''
        NextKind         = 'todo'
    }
    $checks = New-Object System.Collections.Generic.List[object]

    $full = ConvertTo-ZgwFullPath $Game
    $state.Path = $full
    $folderOk = $false
    if (-not $full) {
        $checks.Add([pscustomobject]@{ Name = 'Folder'; State = 'fail'; Text = 'Choose your TotK Recomp folder.' })
    } elseif (-not (Test-Path -LiteralPath $full -PathType Container)) {
        $checks.Add([pscustomobject]@{ Name = 'Folder'; State = 'fail'; Text = ('That folder does not exist: ' + $full) })
    } else {
        $folderOk = $true
    }

    if ($folderOk) {
        $state.Exists = $true
        $gameInfo = Test-ZgwGameFolder -Path $full -Name $Name
        $state.Exe = $gameInfo.TotkExe
        $state.Release = $gameInfo.Version
        $state.ReleaseSupported = [bool]$gameInfo.VersionSupported
        $state.Running = @($gameInfo.Running)

        if ($gameInfo.TotkExe) {
            $checks.Add([pscustomobject]@{ Name = 'Folder'; State = 'ok'; Text = ($full + ' has totk.exe and build-kit') })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Folder'; State = 'fail'; Text = 'No totk.exe in that folder. Pick the TotK Recomp folder itself (the one with totk.exe in it).' })
        }

        if (-not $state.Release) {
            $checks.Add([pscustomobject]@{ Name = 'Release'; State = 'fail'; Text = 'No build-kit\VERSION: that does not look like a TotK Recomp install.' })
        } elseif ($state.ReleaseSupported) {
            $checks.Add([pscustomobject]@{ Name = 'Release'; State = 'ok'; Text = ($state.Release + ', which this tool patches') })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Release'; State = 'fail'; Text = ($state.Release + ' is not a release this tool patches (' + $script:ZgwSupportedText + ')') })
        }

        $installJson = Join-Path $full 'totk-install.json'
        if (Test-Path -LiteralPath $installJson -PathType Leaf) {
            try {
                $json = Get-Content -LiteralPath $installJson -Raw -ErrorAction Stop | ConvertFrom-Json
                if ($json.version) { $state.GameUpdate = ([string]$json.version).Trim() }
            } catch { }
        }
        if ($state.GameUpdate) {
            $checks.Add([pscustomobject]@{ Name = 'Game update'; State = 'ok'; Text = ($state.GameUpdate + ' (totk-install.json)') })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Game update'; State = 'note'; Text = 'this install does not record which game update it runs' })
        }

        if ($gameInfo.BaseExefsStrays.Count -gt 0) {
            $checks.Add([pscustomobject]@{ Name = 'Game exefs'; State = 'fail'; Text = ('the game''s own exefs folder has mod files in it (' + ($gameInfo.BaseExefsStrays -join ', ') + '): they break the memory layout') })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Game exefs'; State = 'ok'; Text = 'only the base modules' })
        }

        if ($state.Running.Count -gt 0) {
            $names = @($state.Running | ForEach-Object { $_ + '.exe' })
            $checks.Add([pscustomobject]@{ Name = 'Game'; State = 'todo'; Text = ('running (' + ($names -join ', ') + '): close it before changing anything') })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Game'; State = 'ok'; Text = 'not running' })
        }

        $spec = Get-ZgwPatchSpec -ScriptRoot $ScriptRoot
        $state.Patch = Test-ZgwPatchState -Game $full -Spec $spec
        switch ([string]$state.Patch.Overall) {
            'BuiltIn' {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'ok'; Text = 'ZGW support included with this release' })
            }
            'Patched' {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'ok'; Text = 'patched with this tool''s files' })
            }
            'Outdated' {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'todo'; Text = 'older build files (an older ZGW patch, or the 1.3.5.3 / 1.3.5.4 plugin start): this tool replaces them' })
            }
            'Original' {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'todo'; Text = 'the release''s own files: the patch has not been applied' })
            }
            'Mixed' {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'todo'; Text = 'only partly patched' })
            }
            'Missing' {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'fail'; Text = $state.Patch.Reason })
            }
            default {
                $checks.Add([pscustomobject]@{ Name = 'Build files'; State = 'fail'; Text = 'not ones this tool can patch (' + $state.Patch.Reason + ')' })
            }
        }

        $state.Mod = Get-ZgwModState -Game $full -Name $Name
        if (-not $state.Mod.Installed) {
            $checks.Add([pscustomobject]@{ Name = 'Mod folder'; State = 'todo'; Text = ('mods\' + $Name + ' is not there') })
        } else {
            $modText = 'mods\' + $Name + ', ' + $state.Mod.Files + ' files (' + (Format-ZgwSize $state.Mod.Bytes) + ')'
            if ($state.Mod.Update) {
                $modText += ', made for game ' + $state.Mod.Update + ' (' + $state.Mod.Evidence + ')'
                if ($state.GameUpdate -and $state.Mod.Update -ne $state.GameUpdate) {
                    $checks.Add([pscustomobject]@{ Name = 'Mod folder'; State = 'fail'; Text = ($modText + ', but this install runs ' + $state.GameUpdate) })
                } else {
                    $checks.Add([pscustomobject]@{ Name = 'Mod folder'; State = 'ok'; Text = $modText })
                }
            } else {
                $checks.Add([pscustomobject]@{ Name = 'Mod folder'; State = 'note'; Text = ($modText + '; ' + $state.Mod.Evidence) })
            }
            if ($state.Mod.HasPlugin) {
                $checks.Add([pscustomobject]@{ Name = 'Mod plugin'; State = 'ok'; Text = ('yes: ' + ($state.Mod.Plugins -join ', ')) })
            } else {
                $checks.Add([pscustomobject]@{ Name = 'Mod plugin'; State = 'fail'; Text = ('no ZGW plugin in mods\' + $Name + '\exefs. TotK Recomp crashes on ZGW''s romfs without its code: merge again with ZGW ticked in TKMM.') })
            }
        }

        $state.Verdict = Get-ZgwPluginVerdict -Game $full -Name $Name
        $when = ''
        if ($state.Verdict.Written) { $when = ' (recorded ' + $state.Verdict.Written.ToString('dd/MM/yyyy HH:mm') + ')' }
        if (-not $state.Verdict.Present) {
            $checks.Add([pscustomobject]@{ Name = 'Plugin'; State = 'todo'; Text = 'no ZGW entry yet in build-cache\plugins.status' })
        } elseif ($state.Verdict.Kind -eq 'plugin') {
            $detail = ($state.Verdict.Modules -join ', ')
            if ($state.Verdict.Hooks -gt 0) { $detail += ', ' + $state.Verdict.Hooks + ' hooks' }
            if ($state.Verdict.Outdated) {
                $checks.Add([pscustomobject]@{ Name = 'Plugin'; State = 'todo'; Text = ('accepted as ' + $detail + $when + ', but the mod''s plugin files changed after that') })
            } else {
                $checks.Add([pscustomobject]@{ Name = 'Plugin'; State = 'ok'; Text = ('accepted as ' + $detail + $when) })
            }
        } elseif ($state.Verdict.Kind -eq 'unsupported') {
            $checks.Add([pscustomobject]@{ Name = 'Plugin'; State = 'fail'; Text = ('refused: ' + $state.Verdict.Reason) })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Plugin'; State = 'note'; Text = ('build-cache\plugins.status says: ' + $state.Verdict.Text) })
        }
        if ($state.Verdict.Stale) {
            $checks.Add([pscustomobject]@{ Name = 'Plugin start'; State = 'todo'; Text = ('the build recorded a plugin whose start differed and the next start re-checks it (' + $state.Verdict.StaleText + ')') })
        }

        # The older ZGW patch still runs ZGW on game 1.2.1: it only needs upgrading for 1.4.3, so on a working 1.2.1
        # install the line above is a note, not a job.
        if ($state.Patch.Overall -eq 'Outdated' -and $state.Verdict.Kind -eq 'plugin' -and $state.GameUpdate -eq '1.2.1') {
            $buildCheck = @($checks | Where-Object { $_.Name -eq 'Build files' })
            if ($buildCheck.Count -gt 0) {
                $buildCheck[0].State = 'note'
                $buildCheck[0].Text = 'the older ZGW patch: fine on game 1.2.1, refuses the 1.4.3 plugin'
            }
        }

        $skip = Join-Path (Join-Path $full 'build-cache') 'rebuild.skip'
        if (Test-Path -LiteralPath $skip -PathType Leaf) {
            $checks.Add([pscustomobject]@{ Name = 'Rebuild gate'; State = 'todo'; Text = 'build-cache\rebuild.skip is there: a previous cancellation or failure can block a retry for the same code' })
        } else {
            $checks.Add([pscustomobject]@{ Name = 'Rebuild gate'; State = 'ok'; Text = 'no rebuild.skip' })
        }
    }

    # What to do next, in the order that clears the way: the folder and its release, the build files, the mod, then the
    # verdict the build writes once the game has started.
    $nextKind = 'ok'
    $startGame = $false
    $next = ''
    if (-not $folderOk) {
        $nextKind = 'fail'
        $next = 'Point the tool at your TotK Recomp folder (the one with totk.exe in it).'
    } elseif (-not $state.Exe) {
        $nextKind = 'fail'
        $next = 'No totk.exe in that folder, so it is not a TotK Recomp install. Point the tool at the folder that has totk.exe and build-kit in it.'
    } elseif (-not $state.ReleaseSupported) {
        $nextKind = 'fail'
        $next = 'This tool patches TotK Recomp ' + $script:ZgwSupportedText + ' only; this install is ' + $state.Release + '. Put a supported release here, or apply zgw-port.diff to it by hand.'
    } elseif ($state.Running.Count -gt 0) {
        $nextKind = 'todo'
        $next = 'Close TotK Recomp (and its rebuild window), then check again.'
    } elseif (@($checks | Where-Object { $_.Name -eq 'Game exefs' -and $_.State -eq 'fail' }).Count -gt 0) {
        $nextKind = 'fail'
        $next = 'Move the mod files out of the game''s own exefs folder first: they break the game''s memory layout.'
    } elseif ($state.Patch.Overall -eq 'Missing' -or $state.Patch.Overall -eq 'Unsupported') {
        $nextKind = 'fail'
        $next = $state.Patch.Reason
    } elseif ($state.Patch.Overall -eq 'Original' -or $state.Patch.Overall -eq 'Mixed') {
        $nextKind = 'todo'
        $next = 'Patch TotK Recomp''s build files, then start the game: ' + (Get-ZgwPatchCommand $state.Path)
    } elseif (-not $state.Mod.Installed) {
        $nextKind = 'todo'
        $next = 'Install ZGW into ' + $state.Path + ': ' + (Get-ZgwInstallCommand $state.Path)
    } elseif ($state.Mod.Installed -and $state.GameUpdate -and $state.Mod.Update -and $state.Mod.Update -ne $state.GameUpdate) {
        $nextKind = 'fail'
        $next = 'mods\' + $Name + ' is made for game ' + $state.Mod.Update + ' but this install runs ' + $state.GameUpdate + '. Merge ZGW again in TKMM for ' + $state.GameUpdate + ', then install that merge.'
    } elseif (-not $state.Mod.HasPlugin) {
        $nextKind = 'fail'
        $next = 'mods\' + $Name + ' has no ZGW plugin, and ZGW''s romfs crashes TotK Recomp without its code. Merge again with ZGW ticked in TKMM, then install that merge.'
    } elseif (Test-Path -LiteralPath (Join-Path (Join-Path $state.Path 'build-cache') 'rebuild.skip') -PathType Leaf) {
        $nextKind = 'todo'
        $next = 'Delete build-cache\rebuild.skip (the game is closed), then start totk.exe: it rebuilds the game and records the plugin verdict.'
    } elseif (-not $state.Verdict.Present) {
        $nextKind = 'todo'
        $startGame = $true
        $next = 'Start totk.exe. By default, setup rebuilds changed code and relaunches the game on success. Allow a few minutes.'
    } elseif ($state.Verdict.Kind -eq 'unsupported') {
        if ($state.Patch.Overall -eq 'Outdated') {
            $nextKind = 'todo'
            $next = 'These build files are older ones that refuse this plugin. Replace them, then start the game: ' + (Get-ZgwPatchCommand $state.Path)
        } else {
            $nextKind = 'fail'
            $next = 'TotK Recomp refused ZGW''s plugin: ' + $state.Verdict.Reason + ' Do not switch on "Use ZGW without its code": ZGW''s romfs crashes the game without its code.'
        }
    } elseif ($state.Verdict.Kind -ne 'plugin') {
        $nextKind = 'fail'
        $next = 'Could not verify ZGW in build-cache\plugins.status. Check the rebuild log and retry. [ZGW-STATUS]'
    } elseif ($state.Verdict.Outdated -or $state.Verdict.Stale) {
        $nextKind = 'todo'
        $startGame = $true
        $next = 'Start totk.exe once so the game re-checks the mod''s plugin files; then check again.'
    } elseif ($state.Patch.Overall -eq 'Outdated') {
        $nextKind = 'ok'
        $next = 'TotK Recomp accepted the ZGW plugin. (The build files are older ones that still accept this plugin; replace them before you switch game updates, or the plugin may be refused.)'
    } else {
        $nextKind = 'ok'
        $detail = ($state.Verdict.Modules -join ', ')
        if ($state.Verdict.Hooks -gt 0) { $detail += ', ' + $state.Verdict.Hooks + ' hooks' }
        $next = 'TotK Recomp accepted the ZGW plugin (' + $detail + ').'
    }

    $state.CanLaunch = ($nextKind -eq 'ok' -or $startGame)
    if ($state.CanLaunch) {
        $next += ' In F1 > Mods, enable ' + $Name + ' if needed and restart after changing it. Leave "Use ' + $Name + ' without its code" off. After the first run with the mod enabled, restart once for the UI fixes.'
    }
    $state.Checks = $checks.ToArray()
    $state.NextKind = $nextKind
    $state.NextStep = $next
    $state.Ok = ($nextKind -eq 'ok')
    return $state
}

# The command that patches one install, printed so the next step can be copied.
function Get-ZgwPatchCommand {
    param([string]$Game)
    return ('powershell -ExecutionPolicy Bypass -File ".\2-Patch-Recomp.ps1" -Game "' + $Game + '"')
}

function Get-ZgwInstallCommand {
    param([string]$Game)
    return ('powershell -ExecutionPolicy Bypass -File ".\1-Build-ZGW-Mod.ps1" -Source "<the folder TKMM merged into>" -Game "' + $Game + '"')
}

# The report: one line per check, then the next step. The command line prints it; the window writes it into its log.
function Format-ZgwInstallState {
    param($State)

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('ZGW check: ' + $State.Path)
    foreach ($check in $State.Checks) {
        $marker = 'OK  '
        switch ([string]$check.State) {
            'note' { $marker = 'NOTE' }
            'todo' { $marker = 'TODO' }
            'fail' { $marker = 'FAIL' }
        }
        $name = [string]$check.Name
        if ($name.Length -lt 11) { $name = $name.PadRight(11) }
        $lines.Add('  ' + $marker + ' ' + $name + ' ' + [string]$check.Text)
    }
    $lines.Add('')
    $lines.Add('Next: ' + $State.NextStep)
    return $lines.ToArray()
}

# ---------------------------------------------------------------------------
# Remembering the user's folders
# ---------------------------------------------------------------------------

function Get-ZgwSettingsPath {
    param([string]$Override)
    if ($Override) { return $Override }
    $base = $env:LOCALAPPDATA
    if (-not $base) { $base = $env:APPDATA }
    if (-not $base) { return '' }
    return (Join-Path (Join-Path $base 'ZGW-TotK-Recomp') 'settings.json')
}

function Get-ZgwSettings {
    param([string]$Path)
    $settings = [pscustomobject]@{
        Source     = ''
        Game       = ''
        LaunchGame = $false
    }
    $file = Get-ZgwSettingsPath -Override $Path
    if (-not $file -or -not (Test-Path -LiteralPath $file -PathType Leaf)) { return $settings }
    try {
        $json = Get-Content -LiteralPath $file -Raw -ErrorAction Stop | ConvertFrom-Json
        if ($json.PSObject.Properties.Name -contains 'Source' -and $json.Source) { $settings.Source = [string]$json.Source }
        if ($json.PSObject.Properties.Name -contains 'Game' -and $json.Game) { $settings.Game = [string]$json.Game }
        if ($json.PSObject.Properties.Name -contains 'LaunchGame') { $settings.LaunchGame = [bool]$json.LaunchGame }
    } catch { }
    return $settings
}

function Save-ZgwSettings {
    param(
        [string]$Path,
        [string]$Source,
        [string]$Game,
        [bool]$LaunchGame
    )
    $file = Get-ZgwSettingsPath -Override $Path
    if (-not $file) { return }
    try {
        $folder = [IO.Path]::GetDirectoryName($file)
        if ($folder) { New-ZgwDirectory $folder }
        $json = [pscustomobject]@{
            Source     = [string]$Source
            Game       = [string]$Game
            LaunchGame = [bool]$LaunchGame
        } | ConvertTo-Json
        Set-Content -LiteralPath $file -Value $json -Encoding UTF8 -Force
    } catch { }
}
