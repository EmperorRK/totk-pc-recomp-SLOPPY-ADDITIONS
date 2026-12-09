#requires -Version 5.1
# Tests for ZGW-Core.ps1. Everything runs in a temporary folder with fake game
# and fake TKMM export folders; your real TotK Recomp install is never touched.
#
#   powershell -ExecutionPolicy Bypass -File .\tests\Test-ZgwCore.ps1
#   pwsh -File .\tests\Test-ZgwCore.ps1

param(
    [string]$CorePath = (Join-Path (Split-Path -Parent $PSScriptRoot) 'ZGW-Core.ps1')
)

$ErrorActionPreference = 'Stop'
. $CorePath

$script:passed = 0
$script:failed = 0
$script:testLog = New-Object System.Collections.Generic.List[object]
$script:testLogSink = { param($Message) $script:testLog.Add($Message) }

function Assert-True {
    param($Condition, [string]$Message = 'expected true')
    if (-not $Condition) { throw $Message }
}

function Assert-Equal {
    param($Expected, $Actual, [string]$What = 'value')
    if ($Expected -ne $Actual) {
        throw ($What + ': expected [' + $Expected + '], got [' + $Actual + ']')
    }
}

function Assert-Contains {
    param([string]$Haystack, [string]$Needle)
    if (-not $Haystack.Contains($Needle)) {
        throw ('expected text containing [' + $Needle + '], got [' + $Haystack + ']')
    }
}

function Assert-Throws {
    param([scriptblock]$Body, [string]$ExpectedText = '')
    $threw = $false
    $message = ''
    try { & $Body } catch { $threw = $true; $message = $_.Exception.Message }
    if (-not $threw) { throw 'expected an error, but nothing was thrown' }
    if ($ExpectedText -and -not $message.Contains($ExpectedText)) {
        throw ('expected an error containing [' + $ExpectedText + '], got [' + $message + ']')
    }
}

function Test-ZgwCase {
    param([string]$Name, [scriptblock]$Body)
    try {
        & $Body
        $script:passed++
        Write-Host ('  PASS  ' + $Name) -ForegroundColor Green
    } catch {
        $script:failed++
        Write-Host ('  FAIL  ' + $Name + ' - ' + $_.Exception.Message) -ForegroundColor Red
    }
}

function Set-TestFile {
    param([string]$Path, [string]$Text)
    $folder = Split-Path -Parent $Path
    if ($folder -and -not (Test-Path -LiteralPath $folder)) {
        New-Item -ItemType Directory -Force -Path $folder | Out-Null
    }
    Set-Content -LiteralPath $Path -Value $Text -NoNewline -Encoding ASCII
}

function Get-TestFile {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    return (Get-Content -LiteralPath $Path -Raw)
}

function New-TestGame {
    param(
        [string]$Root,
        [string]$Version = '0.5.1+889da4e7',
        [string]$PluginContent = 'ORIGINAL-PLUGIN',
        [string]$PluginsContent = 'ORIGINAL-PLUGINS',
        [switch]$Blocked
    )
    Set-TestFile (Join-Path $Root 'totk.exe') 'stub'
    Set-TestFile (Join-Path $Root 'build-kit\VERSION') $Version
    Set-TestFile (Join-Path $Root 'build-kit\runtime\plugin_init.c') $PluginContent
    Set-TestFile (Join-Path $Root 'build-kit\tools\exefs_plugins.py') $PluginsContent
    Set-TestFile (Join-Path $Root 'build-kit\recomp\patches.py') 'ORIGINAL-PATCHES'
    Set-TestFile (Join-Path $Root 'build-kit\recomp\gen.py') 'ORIGINAL-GEN'
    Set-TestFile (Join-Path $Root 'build-cache\plugins.status') 'stale'
    # rebuild.skip is the port's "the last rebuild failed" marker: only the tests that check it ask for it.
    if ($Blocked) { Set-TestFile (Join-Path $Root 'build-cache\rebuild.skip') 'stale' }
    foreach ($name in @('main', 'main.npdm', 'rtld', 'sdk', 'subsdk0')) {
        Set-TestFile (Join-Path $Root ('exefs\' + $name)) ('BASE-' + $name)
    }
    Set-TestFile (Join-Path $Root 'mods\Cheats\keep.txt') 'KEEP'
    Set-TestFile (Join-Path $Root 'logs\totk.log') 'log'
    return $Root
}

function New-TestExport {
    param([string]$Root, [switch]$NoShader, [switch]$OnlyExefs)
    $title = Join-Path $Root 'atmosphere\contents\0100F2C0115B6000'
    if (-not $OnlyExefs) {
        Set-TestFile (Join-Path $title 'RomfsLiteEX\TKMM001\Data\a.bin') 'A1'
        Set-TestFile (Join-Path $title 'RomfsLiteEX\TKMM001\Data\same.bin') 'FIRST'
        Set-TestFile (Join-Path $title 'RomfsLiteEX\TKMM002\Data\b.bin') 'B2'
        Set-TestFile (Join-Path $title 'RomfsLiteEX\TKMM002\Data\same.bin') 'SECOND'
        if (-not $NoShader) {
            Set-TestFile (Join-Path $title 'RomfsLiteEX\TKMM003\Shader\material.Product.110.product.Nin_NX_NVN.bfsha.zs') 'SHADER'
        }
    }
    Set-TestFile (Join-Path $title 'exefs\subsdk1') 'this plugin mentions UltraCam only'
    Set-TestFile (Join-Path $title 'exefs\subsdk2') 'this one loads wxlm'
    Set-TestFile (Join-Path $title 'exefs\subsdk3') 'ZGW plugin that also mentions UltraCam'
    Set-TestFile (Join-Path $title 'exefs\main.npdm') 'NPDM'
    Set-TestFile (Join-Path $title 'exefs\9B4E43650501A4D4489B4BBFDB740F26AF3CF850.ips') 'IPS'
    Set-TestFile (Join-Path $title 'cheats\abc.txt') 'CHEAT'
    Set-TestFile (Join-Path $title 'updates or DLC\junk.bin') 'JUNK'
    return $title
}

function New-TestMod {
    param([string]$Game, [string]$Product = '110', [string]$BuildId = '9B4E43650501A4D4', [switch]$NoPlugin)
    $mod = Join-Path $Game 'mods\ZGW'
    Set-TestFile (Join-Path $mod ('romfs\Shader\material.Product.' + $Product + '.product.Nin_NX_NVN.bfsha.zs')) 'SHADER'
    Set-TestFile (Join-Path $mod 'romfs\Data\a.bin') 'A'
    if (-not $NoPlugin) { Set-TestFile (Join-Path $mod 'exefs\subsdk3') 'ZGW plugin' }
    Set-TestFile (Join-Path $mod 'exefs\main.npdm') 'NPDM'
    Set-TestFile (Join-Path $mod ('exefs\' + $BuildId + '489B4BBFDB740F26AF3CF850.ips')) 'IPS'
    return $mod
}

# The build files as this tool leaves them: copying the tool's own patch copies gives the exact hashes it checks for.
function Copy-TestPatchFiles {
    param([string]$Game, [string]$ScriptRoot)
    foreach ($rel in @('runtime\plugin_init.c', 'tools\exefs_plugins.py', 'recomp\patches.py', 'recomp\gen.py')) {
        Copy-Item -LiteralPath (Join-Path (Join-Path $ScriptRoot 'patch') $rel) -Destination (Join-Path (Join-Path $Game 'build-kit') $rel) -Force
    }
}

$scriptRoot = Split-Path -Parent $CorePath
$tempRoot = Join-Path ([IO.Path]::GetTempPath()) ('zgw-core-tests-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null

Write-Host ''
Write-Host 'ZGW-Core tests' -ForegroundColor Cyan
Write-Host ('Working in ' + $tempRoot)
Write-Host ''

try {
    $exportParent = Join-Path $tempRoot 'export'
    $titleRoot = New-TestExport -Root $exportParent
    $emptyFolder = Join-Path $tempRoot 'empty'
    New-Item -ItemType Directory -Force -Path $emptyFolder | Out-Null

    Test-ZgwCase 'title folder is found from the parent folder' {
        Assert-Equal $titleRoot (Get-ZgwTitleRoot -Path $exportParent) 'title root'
    }
    Test-ZgwCase 'title folder is found from the title folder itself' {
        Assert-Equal $titleRoot (Get-ZgwTitleRoot -Path $titleRoot) 'title root'
    }
    Test-ZgwCase 'title folder is found from a RomfsLiteEX part' {
        Assert-Equal $titleRoot (Get-ZgwTitleRoot -Path (Join-Path $titleRoot 'RomfsLiteEX\TKMM002')) 'title root'
    }
    Test-ZgwCase 'title folder is found from the exefs folder' {
        Assert-Equal $titleRoot (Get-ZgwTitleRoot -Path (Join-Path $titleRoot 'exefs')) 'title root'
    }
    Test-ZgwCase 'an empty folder has no title folder' {
        Assert-Equal $null (Get-ZgwTitleRoot -Path $emptyFolder) 'title root'
    }
    Test-ZgwCase 'ZGW is recognised before UltraCam (its plugin mentions both)' {
        Assert-Equal 'ZGW' (Get-ZgwPluginKind -Path (Join-Path $titleRoot 'exefs\subsdk3')) 'kind'
    }
    Test-ZgwCase 'the UltraCam-only plugin is recognised' {
        Assert-Equal 'UltraCam' (Get-ZgwPluginKind -Path (Join-Path $titleRoot 'exefs\subsdk1')) 'kind'
    }
    Test-ZgwCase 'the WiiXLaunch plugin is recognised' {
        Assert-Equal 'WiiXLaunch' (Get-ZgwPluginKind -Path (Join-Path $titleRoot 'exefs\subsdk2')) 'kind'
    }

    Test-ZgwCase 'inventory merges the parts and resolves conflicts' {
        $inv = Get-ZgwSourceInventory -Path $exportParent
        Assert-Equal 3 $inv.RomfsParts.Count 'parts'
        Assert-Equal 4 $inv.RomfsFiles.Count 'romfs files'
        Assert-Equal 1 $inv.ConflictingFiles.Count 'conflicts'
        Assert-Equal 'Data\same.bin' $inv.ConflictingFiles[0].Rel 'conflict file'
        Assert-Equal 'RomfsLiteEX\TKMM001' $inv.ConflictingFiles[0].KeptFrom 'kept from'
        Assert-Equal 8 $inv.TotalFiles 'total files'
        Assert-True $inv.HasZgwPlugin 'ZGW plugin flag'
        Assert-True $inv.ShaderPresent 'shader flag'
        Assert-True $inv.HasCheats 'cheats flag'
    }
    Test-ZgwCase 'inventory leaves out UltraCam and WiiXLaunch plugins' {
        $inv = Get-ZgwSourceInventory -Path $exportParent
        Assert-Equal 3 $inv.ExefsFiles.Count 'kept exefs files'
        Assert-Equal 2 $inv.ExefsSkipped.Count 'skipped exefs files'
        Assert-Equal 'subsdk1,subsdk2' ((($inv.ExefsSkipped | ForEach-Object { $_.Name }) | Sort-Object) -join ',') 'skipped names'
        $kept = @($inv.ExefsFiles | ForEach-Object { $_.Name })
        Assert-Equal 3 $kept.Count 'kept count'
        Assert-True ($kept -contains 'subsdk3') 'ZGW plugin kept'
        Assert-True ($kept -contains 'main.npdm') 'main.npdm kept'
        Assert-True ($kept -contains '9B4E43650501A4D4489B4BBFDB740F26AF3CF850.ips') 'ips kept'
    }
    Test-ZgwCase 'quick inventory skips the file walk but keeps the folders' {
        $quick = Get-ZgwSourceInventory -Path $exportParent -Quick
        Assert-Equal 3 $quick.RomfsParts.Count 'parts'
        Assert-Equal 0 $quick.RomfsFiles.Count 'romfs files are not listed'
        Assert-True $quick.HasZgwPlugin 'ZGW plugin flag'
        Assert-Equal 3 $quick.ExefsFiles.Count 'exefs files'
        Assert-True $quick.HasRomfs 'has romfs'
    }
    Test-ZgwCase 'a merge without the shader file warns instead of failing' {
        $noShaderExport = Join-Path $tempRoot 'export-noshader'
        New-TestExport -Root $noShaderExport -NoShader | Out-Null
        $inv = Get-ZgwSourceInventory -Path $noShaderExport
        Assert-Equal $false $inv.ShaderPresent 'shader flag'
        Assert-Contains (($inv.Warnings) -join ' ') 'Shader'
    }
    Test-ZgwCase 'a merge with only exefs warns about missing romfs' {
        $exefsOnly = Join-Path $tempRoot 'export-exefs-only'
        New-TestExport -Root $exefsOnly -OnlyExefs | Out-Null
        $inv = Get-ZgwSourceInventory -Path $exefsOnly
        Assert-Equal $false $inv.HasRomfs 'has romfs'
        Assert-Contains (($inv.Warnings) -join ' ') 'RomfsLiteEX'
    }
    Test-ZgwCase 'a folder without a merge result throws a helpful error' {
        Assert-Throws { Get-ZgwSourceInventory -Path $emptyFolder } 'No TKMM merge result'
    }

    Test-ZgwCase 'game folder check accepts a clean install' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-clean')
        $info = Test-ZgwGameFolder -Path $game
        Assert-True $info.Ok 'Ok'
        Assert-Equal '0.5.1+889da4e7' $info.Version 'version'
        Assert-True $info.VersionSupported 'version supported'
        Assert-Equal 0 $info.Blocking.Count 'blocking reasons'
    }
    Test-ZgwCase 'game folder check rejects mod files in the base exefs' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-strays')
        Set-TestFile (Join-Path $game 'exefs\subsdk7') 'stray plugin'
        $info = Test-ZgwGameFolder -Path $game
        Assert-Equal $false $info.Ok 'Ok'
        Assert-Contains (($info.Blocking) -join ' ') 'memory layout'
    }
    Test-ZgwCase 'game folder check rejects a folder that is not TotK Recomp' {
        $info = Test-ZgwGameFolder -Path $emptyFolder
        Assert-Equal $false $info.Ok 'Ok'
        Assert-Contains (($info.Blocking) -join ' ') 'totk.exe'
    }
    Test-ZgwCase 'an install is recovered from an unsupported version with a warning' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-custom') -Version '9.9.9+deadbeef'
        $info = Test-ZgwGameFolder -Path $game
        Assert-True $info.Ok 'Ok'
        Assert-Equal $false $info.VersionSupported 'supported'
        Assert-Contains (($info.Warnings) -join ' ') '0.5.1+889da4e7'
    }

    Test-ZgwCase 'every SLOPPY ADDITIONS build is a supported release' {
        foreach ($v in @('0.5.1-custom+3f00e4c', '1.2-custom+c27f65a', '1.3-custom+55dd81e')) {
            $game = New-TestGame -Root (Join-Path $tempRoot ('game-fork-' + ($v -replace '[^0-9a-z]', ''))) -Version $v
            $info = Test-ZgwGameFolder -Path $game
            Assert-Equal $true $info.VersionSupported ("supported: " + $v)
        }
    }

    Test-ZgwCase 'install builds mods\ZGW and clears the rebuild cache' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-install') -Blocked
        $oldMod = Join-Path $game 'mods\ZGW\romfs'
        New-Item -ItemType Directory -Force -Path $oldMod | Out-Null
        Set-TestFile (Join-Path $oldMod 'stale.txt') 'OLD'
        $script:testLog.Clear()
        $result = Invoke-ZgwInstall -Source $exportParent -Game $game -Log $script:testLogSink -ScriptRoot $scriptRoot
        $mod = Join-Path $game 'mods\ZGW'
        Assert-True $result.Ok 'Ok'
        Assert-Equal 8 $result.Files 'files copied'
        Assert-Equal 1 $result.Conflicts 'conflicts'
        Assert-Equal 'FIRST' (Get-TestFile (Join-Path $mod 'romfs\Data\same.bin')) 'conflict winner'
        Assert-Equal 'B2' (Get-TestFile (Join-Path $mod 'romfs\Data\b.bin')) 'second part file'
        Assert-Equal $null (Get-TestFile (Join-Path $mod 'romfs\stale.txt')) 'old file removed'
        Assert-True (Test-Path -LiteralPath (Join-Path $mod 'romfs\Shader\material.Product.110.product.Nin_NX_NVN.bfsha.zs')) 'shader copied'
        Assert-True (Test-Path -LiteralPath (Join-Path $mod 'exefs\subsdk3')) 'ZGW plugin copied'
        Assert-True (Test-Path -LiteralPath (Join-Path $mod 'exefs\main.npdm')) 'main.npdm copied'
        Assert-True (Test-Path -LiteralPath (Join-Path $mod 'exefs\9B4E43650501A4D4489B4BBFDB740F26AF3CF850.ips')) 'ips copied'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $mod 'exefs\subsdk1'))) 'UltraCam plugin left out'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $mod 'exefs\subsdk2'))) 'WiiXLaunch plugin left out'
        Assert-Equal 'CHEAT' (Get-TestFile (Join-Path $mod 'cheats\abc.txt')) 'cheats copied'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $mod 'updates or DLC'))) 'updates or DLC not copied'
        Assert-True (Test-Path -LiteralPath (Join-Path $game 'mods\Cheats\keep.txt')) 'other mods untouched'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $game 'build-cache\plugins.status'))) 'plugins.status cleared'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $game 'build-cache\rebuild.skip'))) 'rebuild.skip cleared'
        Assert-True ($script:testLog.Count -gt 0) 'log messages'
        Assert-Contains (($script:testLog | ForEach-Object { $_.Text }) -join ' ') 'Checking the TotK Recomp folder'
    }
    Test-ZgwCase 'install from the title folder directly works' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-install-title')
        $result = Invoke-ZgwInstall -Source $titleRoot -Game $game -Log $null -ScriptRoot $scriptRoot
        Assert-True $result.Ok 'Ok'
        Assert-True (Test-Path -LiteralPath (Join-Path $game 'mods\ZGW\exefs\subsdk3')) 'plugin copied'
    }
    Test-ZgwCase 'install refuses to replace an existing mod when asked not to' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-noreplace')
        New-Item -ItemType Directory -Force -Path (Join-Path $game 'mods\ZGW') | Out-Null
        Assert-Throws { Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot -ReplaceExisting $false } 'already exists'
    }
    Test-ZgwCase 'install refuses a source that is the game folder' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-same')
        Assert-Throws { Invoke-ZgwInstall -Source $game -Game $game -Log $null -ScriptRoot $scriptRoot } 'same'
    }
    Test-ZgwCase 'install refuses the existing mod folder as the source' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-selfsource')
        Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot | Out-Null
        Assert-Throws { Invoke-ZgwInstall -Source (Join-Path $game 'mods\ZGW') -Game $game -Log $null -ScriptRoot $scriptRoot } 'ZGW mod folder'
    }
    Test-ZgwCase 'install refuses a game with mod files in its base exefs' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-strays-install')
        Set-TestFile (Join-Path $game 'exefs\subsdk7') 'stray plugin'
        Assert-Throws { Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot } 'memory layout'
    }
    Test-ZgwCase 'a failed copy leaves the old mod and no half-built folder' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-atomic')
        $oldMod = Join-Path $game 'mods\ZGW\romfs'
        New-Item -ItemType Directory -Force -Path $oldMod | Out-Null
        Set-TestFile (Join-Path $oldMod 'keep.txt') 'KEEP'
        $lockedFile = Join-Path $titleRoot 'RomfsLiteEX\TKMM001\Data\a.bin'
        $lock = [IO.File]::Open($lockedFile, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::None)
        try {
            Assert-Throws { Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot } 'a.bin'
        } finally {
            $lock.Dispose()
        }
        Assert-Equal 'KEEP' (Get-TestFile (Join-Path $oldMod 'keep.txt')) 'old mod kept'
        $leftovers = @(Get-ChildItem -LiteralPath (Join-Path $game 'mods') -Directory -Force | Where-Object { $_.Name -like '.ZGW.*' })
        Assert-Equal 0 $leftovers.Count 'staging leftovers'
    }
    Test-ZgwCase 'install reports a patch it could not apply but keeps the mod' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-patch-other')
        $result = Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot
        Assert-True $result.Ok 'Ok'
        Assert-Equal 'NotApplied' $result.PatchState 'patch state'
        Assert-Contains $result.PatchMessage 'not patched'
        Assert-True (Test-Path -LiteralPath (Join-Path $game 'mods\ZGW')) 'mod still installed'
    }

    Test-ZgwCase 'patch applies, verifies and is idempotent' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-patch')
        $specRoot = Join-Path $tempRoot 'patchsrc'
        Set-TestFile (Join-Path $specRoot 'runtime\plugin_init.c') 'NEW-PLUGIN'
        Set-TestFile (Join-Path $specRoot 'tools\exefs_plugins.py') 'NEW-PLUGINS'
        $spec = @(
            [pscustomobject]@{
                Rel = 'runtime\plugin_init.c'; Orig = (Get-ZgwFileSha256 (Join-Path $game 'build-kit\runtime\plugin_init.c')); New = (Get-ZgwFileSha256 (Join-Path $specRoot 'runtime\plugin_init.c'))
                SourcePath = (Join-Path $specRoot 'runtime\plugin_init.c'); SourceOk = $true
            },
            [pscustomobject]@{
                Rel = 'tools\exefs_plugins.py'; Orig = (Get-ZgwFileSha256 (Join-Path $game 'build-kit\tools\exefs_plugins.py')); New = (Get-ZgwFileSha256 (Join-Path $specRoot 'tools\exefs_plugins.py'))
                SourcePath = (Join-Path $specRoot 'tools\exefs_plugins.py'); SourceOk = $true
            }
        )
        Assert-Equal 'Original' (Test-ZgwPatchState -Game $game -Spec $spec).Overall 'before'
        Assert-Equal 'Patched' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null) 'apply'
        Assert-Equal 'NEW-PLUGIN' (Get-TestFile (Join-Path $game 'build-kit\runtime\plugin_init.c')) 'patched file'
        Assert-Equal 'ORIGINAL-PLUGIN' (Get-TestFile (Join-Path $game 'build-kit\runtime\plugin_init.c.orig')) 'backup'
        Assert-Equal 'Patched' (Test-ZgwPatchState -Game $game -Spec $spec).Overall 'after'
        Assert-Equal 'AlreadyPatched' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null) 'second apply'
        Assert-Equal 'Restored' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null -Restore) 'restore'
        Assert-Equal 'ORIGINAL-PLUGIN' (Get-TestFile (Join-Path $game 'build-kit\runtime\plugin_init.c')) 'restored file'
        Assert-Equal 'AlreadyOriginal' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null -Restore) 'second restore'
    }
    Test-ZgwCase 'patch refuses hand-edited build files and changes nothing' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-patch-other-file')
        Set-TestFile (Join-Path $game 'build-kit\runtime\plugin_init.c') 'HAND-EDITED'
        $specRoot = Join-Path $tempRoot 'patchsrc'
        $spec = @(
            [pscustomobject]@{
                Rel = 'runtime\plugin_init.c'; Orig = 'ORIGINALHASH'; New = (Get-ZgwFileSha256 (Join-Path $specRoot 'runtime\plugin_init.c'))
                SourcePath = (Join-Path $specRoot 'runtime\plugin_init.c'); SourceOk = $true
            }
        )
        Assert-Equal 'Unsupported' (Test-ZgwPatchState -Game $game -Spec $spec).Overall 'state'
        Assert-Throws { Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null } 'not the original'
        Assert-Equal 'HAND-EDITED' (Get-TestFile (Join-Path $game 'build-kit\runtime\plugin_init.c')) 'untouched'
    }
    Test-ZgwCase 'restore refuses when the original backup is missing' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-patch-nobackup')
        $specRoot = Join-Path $tempRoot 'patchsrc'
        $spec = @(
            [pscustomobject]@{
                Rel = 'runtime\plugin_init.c'; Orig = (Get-ZgwFileSha256 (Join-Path $game 'build-kit\runtime\plugin_init.c')); New = (Get-ZgwFileSha256 (Join-Path $specRoot 'runtime\plugin_init.c'))
                SourcePath = (Join-Path $specRoot 'runtime\plugin_init.c'); SourceOk = $true
            }
        )
        Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null | Out-Null
        Remove-Item -LiteralPath (Join-Path $game 'build-kit\runtime\plugin_init.c.orig') -Force
        Assert-Throws { Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null -Restore } 'backup'
    }

    Test-ZgwCase 'uninstall removes the mod and keeps other mods' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-uninstall')
        Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot | Out-Null
        Assert-True (Test-Path -LiteralPath (Join-Path $game 'mods\ZGW')) 'installed'
        $result = Invoke-ZgwUninstall -Game $game -Log $null -ScriptRoot $scriptRoot
        Assert-True $result.Ok 'Ok'
        Assert-True $result.ModRemoved 'removed'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $game 'mods\ZGW'))) 'mod folder gone'
        Assert-True (Test-Path -LiteralPath (Join-Path $game 'mods\Cheats\keep.txt')) 'other mods untouched'
        Assert-Equal 'NotRestored' $result.PatchState 'patch state for fake build files'
    }
    Test-ZgwCase 'uninstall refuses to delete a folder that is not the mod' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-uninstall-odd')
        New-Item -ItemType Directory -Force -Path (Join-Path $game 'mods\ZGW') | Out-Null
        Set-TestFile (Join-Path $game 'mods\ZGW\notes.txt') 'not a mod'
        Assert-Throws { Invoke-ZgwUninstall -Game $game -Log $null -ScriptRoot $scriptRoot } 'does not look like'
        Assert-True (Test-Path -LiteralPath (Join-Path $game 'mods\ZGW\notes.txt')) 'folder kept'
    }
    Test-ZgwCase 'uninstall needs a game folder' {
        Assert-Throws { Invoke-ZgwUninstall -Game '' -Log $null -ScriptRoot $scriptRoot } 'Choose your TotK Recomp folder'
    }

    Test-ZgwCase 'settings survive a save and load' {
        $settingsPath = Join-Path $tempRoot 'settings\settings.json'
        Save-ZgwSettings -Path $settingsPath -Source 'S:\merge' -Game 'G:\TotK' -LaunchGame $true
        $settings = Get-ZgwSettings -Path $settingsPath
        Assert-Equal 'S:\merge' $settings.Source 'source'
        Assert-Equal 'G:\TotK' $settings.Game 'game'
        Assert-Equal $true $settings.LaunchGame 'launch'
    }
    Test-ZgwCase 'free space is reported for a real folder' {
        $free = Get-ZgwFreeSpace -Path $tempRoot
        Assert-True ($null -ne $free) 'free space object'
        Assert-True ($free.Free -gt 0) 'free bytes'
    }
    Test-ZgwCase 'sizes are formatted' {
        Assert-Contains (Format-ZgwSize 12345678) 'MB'
        Assert-Contains (Format-ZgwSize 1234567890) 'GB'
    }
    Test-ZgwCase 'the last TKMM merge folder is read from TKMM settings' {
        $savedLocalAppData = $env:LOCALAPPDATA
        try {
            $env:LOCALAPPDATA = $tempRoot
            $tkmmFolder = Join-Path $tempRoot 'tkmm2'
            New-Item -ItemType Directory -Force -Path $tkmmFolder | Out-Null
            $config = @{ MergeOutput = $exportParent } | ConvertTo-Json
            Set-Content -LiteralPath (Join-Path $tkmmFolder 'Config.json') -Value $config -Encoding UTF8
            Assert-Equal $titleRoot (Get-ZgwTkmmMergeOutput) 'merge output'
        } finally {
            $env:LOCALAPPDATA = $savedLocalAppData
        }
    }
    Test-ZgwCase 'install info reads the game version' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'game-info')
        $info = Get-ZgwInstallInfo -Path $game
        Assert-Equal '0.5.1+889da4e7' $info.Version 'version'
        Assert-True $info.VersionSupported 'supported'
        Assert-Equal $false $info.HasMod 'mod flag'
    }

    # --- the release matrix and the four build-file states ------------------------------------------------

    Test-ZgwCase 'release matrix: every supported release is accepted, others are refused' {
        foreach ($v in @('0.5.1+889da4e7', '0.5.1-custom+3f00e4c', '1.2-custom+c27f65a', '1.3-custom+55dd81e')) {
            Assert-True (Test-ZgwRelease $v) ('supported: ' + $v)
        }
        foreach ($v in @('0.5.2+0123abc', '0.5.2', '0.5.1', '1.3', 'custom', '')) {
            Assert-Equal $false (Test-ZgwRelease $v) ('refused: ' + $v)
        }
    }
    Test-ZgwCase 'the patch spec carries the older ZGW file, so it can be upgraded' {
        $spec = Get-ZgwPatchSpec -ScriptRoot $scriptRoot
        $row = @($spec | Where-Object { $_.Rel -eq 'tools\exefs_plugins.py' })[0]
        Assert-Equal $true (@($row.Old) -contains 'b5971a3e759754b783482a2a647bd999544600e99777e3ea0c3adb92dea06e59') 'old checker hash'
        $pi = @($spec | Where-Object { $_.Rel -eq 'runtime\plugin_init.c' })[0]
        Assert-Equal $true (@($pi.Old) -contains '576147c38637c22c61ceb99c6e3cd17ac824998799294cb5f61d2ed1c34f188e') 'the 1.3.5.3 file is put back'
    }
    Test-ZgwCase 'build files: original, older ZGW patch, patched and unknown are told apart' {
        $probe = Join-Path $tempRoot 'probe.bin'
        Set-TestFile $probe 'ORIGINAL-CONTENT'
        $hOrig = Get-ZgwFileSha256 $probe
        Set-TestFile $probe 'OLDER-ZGW-CONTENT'
        $hOld = Get-ZgwFileSha256 $probe
        Set-TestFile $probe 'THIS-TOOL-CONTENT'
        $hNew = Get-ZgwFileSha256 $probe
        $states = @{ 'ORIGINAL-CONTENT' = 'Original'; 'OLDER-ZGW-CONTENT' = 'Outdated'; 'THIS-TOOL-CONTENT' = 'Patched'; 'HAND-EDITED' = 'Unsupported' }
        $index = 0
        foreach ($content in $states.Keys) {
            $index++
            $game = New-TestGame -Root (Join-Path $tempRoot ('state-' + $index))
            Set-TestFile (Join-Path $game 'build-kit\runtime\plugin_init.c') $content
            $spec = @([pscustomobject]@{
                Rel = 'runtime\plugin_init.c'; Orig = $hOrig; Old = $hOld; New = $hNew
                SourcePath = (Join-Path $tempRoot 'patchsrc\runtime\plugin_init.c'); SourceOk = $true
            })
            Assert-Equal $states[$content] (Test-ZgwPatchState -Game $game -Spec $spec).Overall ('state of ' + $content)
        }
    }
    Test-ZgwCase 'an older ZGW checker is upgraded, not called already patched' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'upgrade')
        $specRoot = Join-Path $tempRoot 'upgrade-src'
        Set-TestFile (Join-Path $specRoot 'tools\exefs_plugins.py') 'THIS-TOOL-CHECKER'
        $probe = Join-Path $tempRoot 'upgrade-probe'
        Set-TestFile $probe 'OLDER-ZGW-CHECKER'
        $hOld = Get-ZgwFileSha256 $probe
        Set-TestFile $probe 'THIS-TOOL-CHECKER'
        $hNew = Get-ZgwFileSha256 $probe
        Set-TestFile (Join-Path $game 'build-kit\tools\exefs_plugins.py') 'OLDER-ZGW-CHECKER'
        $spec = @([pscustomobject]@{
            Rel = 'tools\exefs_plugins.py'; Orig = 'NOT-THE-RELEASE-FILE'; Old = $hOld; New = $hNew
            SourcePath = (Join-Path $specRoot 'tools\exefs_plugins.py'); SourceOk = $true
        })
        Assert-Equal 'Outdated' (Test-ZgwPatchState -Game $game -Spec $spec).Overall 'before'
        Assert-Equal 'Upgraded' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null) 'upgrade'
        Assert-Equal 'THIS-TOOL-CHECKER' (Get-TestFile (Join-Path $game 'build-kit\tools\exefs_plugins.py')) 'upgraded file'
        Assert-Equal 'OLDER-ZGW-CHECKER' (Get-TestFile (Join-Path $game 'build-kit\tools\exefs_plugins.py.orig')) 'the older file kept'
        Assert-Equal 'Patched' (Test-ZgwPatchState -Game $game -Spec $spec).Overall 'after'
        Assert-Equal 'AlreadyPatched' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null) 'second run writes nothing'
    }
    Test-ZgwCase 'restore accepts a backup that holds the older ZGW file' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'restore-older')
        $specRoot = Join-Path $tempRoot 'restore-older-src'
        Set-TestFile (Join-Path $specRoot 'tools\exefs_plugins.py') 'THIS-TOOL-CHECKER'
        $probe = Join-Path $tempRoot 'restore-probe'
        Set-TestFile $probe 'OLDER-ZGW-CHECKER'
        $hOld = Get-ZgwFileSha256 $probe
        Set-TestFile $probe 'THIS-TOOL-CHECKER'
        $hNew = Get-ZgwFileSha256 $probe
        Set-TestFile (Join-Path $game 'build-kit\tools\exefs_plugins.py') 'OLDER-ZGW-CHECKER'
        $spec = @([pscustomobject]@{
            Rel = 'tools\exefs_plugins.py'; Orig = 'NOT-THE-RELEASE-FILE'; Old = $hOld; New = $hNew
            SourcePath = (Join-Path $specRoot 'tools\exefs_plugins.py'); SourceOk = $true
        })
        Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null | Out-Null
        Assert-Equal 'Restored' (Invoke-ZgwBuildPatch -Game $game -Spec $spec -Log $null -Restore) 'restore'
        Assert-Equal 'OLDER-ZGW-CHECKER' (Get-TestFile (Join-Path $game 'build-kit\tools\exefs_plugins.py')) 'the older file is back'
    }

    # --- the installed mod and the plugin verdict ---------------------------------------------------------

    Test-ZgwCase 'the plugin verdict is read: accepted plugins, their hooks and the module names' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'verdict-ok')
        Set-TestFile (Join-Path $game 'build-cache\plugins.status') ("AAAA1111`tBBBB2222`tplugin`t-`tplugin0, 142 hooks")
        $verdict = Get-ZgwPluginVerdict -Game $game
        Assert-True $verdict.Present 'present'
        Assert-Equal 'plugin' $verdict.Kind 'kind'
        Assert-Equal 142 $verdict.Hooks 'hooks'
        Assert-Equal 'plugin0' ($verdict.Modules -join ',') 'modules'
    }
    Test-ZgwCase 'the plugin verdict is read: a refused plugin keeps its reason' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'verdict-bad')
        Set-TestFile (Join-Path $game 'build-cache\plugins.status') ("AAAA1111`tBBBB2222`tunsupported`t-`tthe code cave at main+2B19FD0 has a branch or pc-relative instruction")
        $verdict = Get-ZgwPluginVerdict -Game $game
        Assert-Equal 'unsupported' $verdict.Kind 'kind'
        Assert-Contains $verdict.Reason 'code cave' 
    }
    Test-ZgwCase 'the plugin verdict is read: no file means no verdict' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'verdict-none')
        Remove-Item -LiteralPath (Join-Path $game 'build-cache\plugins.status') -Force
        $verdict = Get-ZgwPluginVerdict -Game $game
        Assert-Equal $false $verdict.Present 'present'
        Assert-Equal '' $verdict.Kind 'kind'
    }
    Test-ZgwCase 'the installed mod names its game update from the product number' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'mod-143')
        New-TestMod -Game $game -Product '140' -BuildId '277178B7DBA1B6D4' | Out-Null
        $mod = Get-ZgwModState -Game $game
        Assert-True $mod.Installed 'installed'
        Assert-Equal '1.4.3' $mod.Update 'game update'
        Assert-True $mod.HasPlugin 'has plugin'
        Assert-Equal 5 $mod.Files 'files'
    }
    Test-ZgwCase 'the installed mod names its game update without an ips file too' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'mod-121')
        $mod = New-TestMod -Game $game -Product '110'
        Remove-Item -LiteralPath (Join-Path $mod 'exefs\9B4E43650501A4D4489B4BBFDB740F26AF3CF850.ips') -Force
        $state = Get-ZgwModState -Game $game
        Assert-Equal '1.2.1' $state.Update 'game update'
        Assert-Contains $state.Evidence 'product number 110'
    }

    # --- the check report ---------------------------------------------------------------------------------

    Test-ZgwCase 'check: a healthy 1.4.3 install needs nothing' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-ok') -Version '1.2-custom+c27f65a'
        Set-TestFile (Join-Path $game 'totk-install.json') '{"version":"1.4.3","release":"1.2-custom+c27f65a"}'
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        New-TestMod -Game $game -Product '140' -BuildId '277178B7DBA1B6D4' | Out-Null
        Set-TestFile (Join-Path $game 'build-cache\plugins.status') ("895F7E08`tB5574096`tplugin`t-`tplugin0, 142 hooks")
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-True $state.Ok 'Ok'
        Assert-Equal 'ok' $state.NextKind 'next kind'
        Assert-Equal '1.4.3' $state.GameUpdate 'game update'
        Assert-Equal '1.4.3' $state.Mod.Update 'mod update'
        Assert-Contains $state.NextStep 'Nothing to do'
        $text = (@(Format-ZgwInstallState -State $state)) -join "`n"
        Assert-Contains $text 'accepted as plugin0, 142 hooks'
        Assert-Contains $text 'Next:'
    }
    Test-ZgwCase 'check: an install with no verdict yet says to start the game' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-todo') -Version '0.5.1-custom+3f00e4c'
        Set-TestFile (Join-Path $game 'totk-install.json') '{"version":"1.2.1"}'
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        New-TestMod -Game $game -Product '110' | Out-Null
        Remove-Item -LiteralPath (Join-Path $game 'build-cache\plugins.status') -Force
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal $false $state.Ok 'Ok'
        Assert-Equal 'todo' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep 'Start totk.exe'
    }
    Test-ZgwCase 'check: a mod made for another game update fails' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-mismatch')
        Set-TestFile (Join-Path $game 'totk-install.json') '{"version":"1.2.1"}'
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        New-TestMod -Game $game -Product '140' -BuildId '277178B7DBA1B6D4' | Out-Null
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal 'fail' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep 'made for game 1.4.3'
    }
    Test-ZgwCase 'check: an install without the mod says how to install it' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-nomod')
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal 'todo' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep '1-Build-ZGW-Mod.ps1'
    }
    Test-ZgwCase 'check: content without the plugin is a failure, not a note' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-noplugin')
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        New-TestMod -Game $game -NoPlugin | Out-Null
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal 'fail' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep 'crashes'
    }
    Test-ZgwCase 'check: a refused plugin says so and offers no workaround' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-refused')
        Set-TestFile (Join-Path $game 'totk-install.json') '{"version":"1.2.1"}'
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        New-TestMod -Game $game -Product '110' | Out-Null
        Set-TestFile (Join-Path $game 'build-cache\plugins.status') ("AAAA1111`tBBBB2222`tunsupported`t-`tthe code cave at main+2B19FD0 has a branch")
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal 'fail' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep 'refused'
        Assert-Contains $state.NextStep 'crashes the game without its code'
    }
    Test-ZgwCase 'check: the rebuild gate is reported and cleared first' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-gate')
        Copy-TestPatchFiles -Game $game -ScriptRoot $scriptRoot
        New-TestMod -Game $game -Product '110' | Out-Null
        Set-TestFile (Join-Path $game 'build-cache\rebuild.skip') 'blocked'
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal 'todo' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep 'rebuild.skip'
    }
    Test-ZgwCase 'check: an unsupported release fails before anything else' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'check-release') -Version '0.5.2+0123abc'
        $state = Get-ZgwInstallState -Game $game -ScriptRoot $scriptRoot
        Assert-Equal 'fail' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep '0.5.1+889da4e7'
    }
    Test-ZgwCase 'check: a folder that is not an install fails with the reason' {
        $state = Get-ZgwInstallState -Game $emptyFolder -ScriptRoot $scriptRoot
        Assert-Equal 'fail' $state.NextKind 'next kind'
        Assert-Contains $state.NextStep 'totk.exe'
    }

    # --- what an install keeps and what it clears ---------------------------------------------------------

    Test-ZgwCase 'a romfs-only re-install keeps the plugin verdict' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'keep-verdict')
        Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot | Out-Null
        Set-TestFile (Join-Path $game 'build-cache\plugins.status') ("AAAA1111`tBBBB2222`tplugin`t-`tplugin0, 103 hooks")
        # A new merge with one more romfs file and the same code.
        $second = Join-Path $tempRoot 'export-more'
        New-TestExport -Root $second | Out-Null
        Set-TestFile (Join-Path (Join-Path $second 'atmosphere\contents\0100F2C0115B6000') 'RomfsLiteEX\TKMM001\Data\new.bin') 'NEW'
        $result = Invoke-ZgwInstall -Source $second -Game $game -Log $null -ScriptRoot $scriptRoot
        Assert-Equal $false $result.PluginsChanged 'plugins changed'
        Assert-Equal 'plugin0, 103 hooks' ((Get-Content -LiteralPath (Join-Path $game 'build-cache\plugins.status') -Raw).Split("`t")[4].Trim()) 'verdict kept'
        Assert-Contains $result.Message 'no rebuild'
    }
    Test-ZgwCase 'a new plugin clears the plugin verdict' {
        $game = New-TestGame -Root (Join-Path $tempRoot 'clear-verdict')
        Invoke-ZgwInstall -Source $exportParent -Game $game -Log $null -ScriptRoot $scriptRoot | Out-Null
        Set-TestFile (Join-Path $game 'build-cache\plugins.status') ("AAAA1111`tBBBB2222`tplugin`t-`tplugin0, 103 hooks")
        $second = Join-Path $tempRoot 'export-newcode'
        New-TestExport -Root $second | Out-Null
        Set-TestFile (Join-Path (Join-Path $second 'atmosphere\contents\0100F2C0115B6000') 'exefs\subsdk3') 'ZGW plugin, a newer build'
        $result = Invoke-ZgwInstall -Source $second -Game $game -Log $null -ScriptRoot $scriptRoot
        Assert-Equal $true $result.PluginsChanged 'plugins changed'
        Assert-True (-not (Test-Path -LiteralPath (Join-Path $game 'build-cache\plugins.status'))) 'verdict cleared'
    }

    # --- the command line -----------------------------------------------------------------------------------

    Test-ZgwCase 'the Check command exits 0 on a healthy install and 1 when work is left' {
        $powershellExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
        $build = Join-Path $scriptRoot '1-Build-ZGW-Mod.ps1'
        $healthy = New-TestGame -Root (Join-Path $tempRoot 'cli-ok') -Version '1.2-custom+c27f65a'
        Set-TestFile (Join-Path $healthy 'totk-install.json') '{"version":"1.4.3"}'
        Copy-TestPatchFiles -Game $healthy -ScriptRoot $scriptRoot
        New-TestMod -Game $healthy -Product '140' -BuildId '277178B7DBA1B6D4' | Out-Null
        Set-TestFile (Join-Path $healthy 'build-cache\plugins.status') ("895F7E08`tB5574096`tplugin`t-`tplugin0, 142 hooks")
        $out = @(& $powershellExe -NoProfile -ExecutionPolicy Bypass -File $build -Check $healthy 2>&1 | ForEach-Object { [string]$_ })
        Assert-Equal 0 $LASTEXITCODE ('exit code for a healthy install: ' + ($out -join ' '))
        Assert-Contains ($out -join "`n") 'accepted as plugin0, 142 hooks'

        $todo = New-TestGame -Root (Join-Path $tempRoot 'cli-todo')
        Copy-TestPatchFiles -Game $todo -ScriptRoot $scriptRoot
        New-TestMod -Game $todo -Product '110' | Out-Null
        Remove-Item -LiteralPath (Join-Path $todo 'build-cache\plugins.status') -Force
        $out = @(& $powershellExe -NoProfile -ExecutionPolicy Bypass -File $build -Check -Game $todo 2>&1 | ForEach-Object { [string]$_ })
        Assert-Equal 1 $LASTEXITCODE ('exit code when work is left: ' + ($out -join ' '))
        Assert-Contains ($out -join "`n") 'Next: Start totk.exe'
    }
    Test-ZgwCase 'the DetectOnly command names the game update and changes nothing' {
        $powershellExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
        $build = Join-Path $scriptRoot '1-Build-ZGW-Mod.ps1'
        $out = @(& $powershellExe -NoProfile -ExecutionPolicy Bypass -File $build -Source $exportParent -DetectOnly 2>&1 | ForEach-Object { [string]$_ })
        Assert-Equal 0 $LASTEXITCODE 'exit code'
        Assert-Contains ($out -join "`n") 'game update 1.2.1'
    }
} finally {
    if (Test-Path -LiteralPath $tempRoot) {
        try { Remove-Item -LiteralPath $tempRoot -Recurse -Force -ErrorAction Stop } catch { }
    }
}

Write-Host ''
if ($script:failed -eq 0) {
    Write-Host ('All ' + $script:passed + ' tests passed.') -ForegroundColor Green
    exit 0
}
Write-Host ($script:failed.ToString() + ' of ' + ($script:passed + $script:failed) + ' tests failed.') -ForegroundColor Red
exit 1
