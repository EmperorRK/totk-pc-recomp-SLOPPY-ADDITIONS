#requires -Version 5.1
# ZGW-GUI.ps1 - the window for installing ZGW into TotK Recomp.
#
#   Double-click ZGW-GUI.cmd (or run: powershell -STA -ExecutionPolicy Bypass -File ZGW-GUI.ps1)
#
# "Check this install" says whether that install can run ZGW right now: the release, the build files, the mod folder and
# which game update it is for, the plugin verdict TotK Recomp recorded, and the next step.
#
# There is also a small console mode for testing and for power users:
#
#   powershell -ExecutionPolicy Bypass -File .\ZGW-GUI.ps1 -Console -Source "<merge folder>" -Game "<TotK Recomp folder>"
#   ... -CheckOnly      only report what would happen
#   ... -Uninstall      remove ZGW and restore TotK Recomp's build files
#   ... -RestorePatch   put TotK Recomp's original build files back, keep the mod folder
#
# Nothing here touches a game folder until a button is pressed.

param(
    [string]$Source,
    [string]$Game,
    [switch]$Console,
    [switch]$CheckOnly,
    [switch]$Uninstall,
    [switch]$RestorePatch,
    [switch]$WorkerTest,
    [switch]$SelfTest
)

$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
. (Join-Path $here 'ZGW-Core.ps1')

# ---------------------------------------------------------------------------
# Console mode (also used by the tests)
# ---------------------------------------------------------------------------

function Write-ZgwConsoleLog {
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

function Invoke-ZgwConsoleMode {
    if (-not $Source -or -not $Game) {
        Write-Host 'Usage: ZGW-GUI.ps1 -Console -Source "<TKMM merge folder>" -Game "<TotK Recomp folder>"'
        Write-Host '       add -CheckOnly, -Uninstall or -RestorePatch for the other actions.'
        return 2
    }
    $log = { param($Message) Write-ZgwConsoleLog $Message }

    try {
        if ($CheckOnly) {
            $quick = Get-ZgwSourceInventory -Path $Source -Quick
            $gameInfo = Test-ZgwGameFolder -Path $Game
            Write-Host ('Source: ' + $quick.TitleRoot)
            $sourceBits = @()
            if ($quick.RomfsParts.Count -gt 0) { $sourceBits += ($quick.RomfsParts.Count.ToString() + ' RomfsLiteEX parts') }
            if ($quick.HasRomfs -and $quick.RomfsParts.Count -eq 0) { $sourceBits += 'romfs folder' }
            if ($quick.ExefsFiles.Count -gt 0) { $sourceBits += ($quick.ExefsFiles.Count.ToString() + ' exefs files') }
            if ($quick.HasCheats) { $sourceBits += 'cheats' }
            $sourceBits += ('ZGW plugin: ' + $(if ($quick.HasZgwPlugin) { 'yes' } else { 'no' }))
            Write-Host ('  ' + ($sourceBits -join ', '))
            Write-Host ('Game: ' + $gameInfo.Path)
            Write-Host ('  Version: ' + $gameInfo.Version + ' (supported: ' + $(if ($gameInfo.VersionSupported) { 'yes' } else { 'no' }) + ')')
            if ($gameInfo.Version) {
                $spec = Get-ZgwPatchSpec -ScriptRoot $here
                $patch = Test-ZgwPatchState -Game $gameInfo.Path -Spec $spec
                Write-Host ('  Patch: ' + $patch.Overall)
            }
            Write-Host ('  ZGW installed: ' + $(if ($gameInfo.ModInstalled) { 'yes' } else { 'no' }))
            $verdict = Get-ZgwPluginVerdict -Game $gameInfo.Path
            if ($verdict.Kind -eq 'plugin') {
                $detail = ($verdict.Modules -join ', ')
                if ($verdict.Hooks -gt 0) { $detail += ', ' + $verdict.Hooks + ' hooks' }
                Write-Host ('  Plugin: accepted as ' + $detail)
            } elseif ($verdict.Kind -eq 'unsupported') {
                Write-Host ('  Plugin: refused (' + $verdict.Reason + ')') -ForegroundColor Yellow
            } else {
                Write-Host '  Plugin: no verdict yet (start the game so it rebuilds)'
            }
            foreach ($blocking in $gameInfo.Blocking) { Write-Host ('  ! ' + $blocking) -ForegroundColor Yellow }
            foreach ($warning in $quick.Warnings) { Write-Host ('  ! ' + $warning) -ForegroundColor Yellow }
            foreach ($warning in $gameInfo.Warnings) { Write-Host ('  ! ' + $warning) -ForegroundColor Yellow }
            if ($gameInfo.Ok -and $quick.HasZgwPlugin) { return 0 }
            return 1
        }

        if ($Uninstall) {
            $result = Invoke-ZgwUninstall -Game $Game -Log $log -ScriptRoot $here
            Write-Host ''
            Write-Host $result.Message -ForegroundColor Green
            foreach ($warning in $result.Warnings) { Write-Host ('! ' + $warning) -ForegroundColor Yellow }
            return 0
        }

        if ($RestorePatch) {
            $spec = Get-ZgwPatchSpec -ScriptRoot $here
            $state = Invoke-ZgwBuildPatch -Game $Game -Spec $spec -Log $log -Restore
            Clear-ZgwBuildCache -Game $Game -Log $log
            Write-Host ''
            Write-Host ('Build files: ' + $state) -ForegroundColor Green
            return 0
        }

        $result = Invoke-ZgwInstall -Source $Source -Game $Game -Log $log -ScriptRoot $here
        Write-Host ''
        Write-Host $result.Message -ForegroundColor Green
        foreach ($warning in $result.Warnings) { Write-Host ('! ' + $warning) -ForegroundColor Yellow }
        return 0
    } catch {
        Write-Host ('x ' + $_.Exception.Message) -ForegroundColor Red
        return 1
    }
}

# ---------------------------------------------------------------------------
# GUI helpers
# ---------------------------------------------------------------------------

function New-ZgwFont {
    param(
        [single]$Size = 9,
        [string]$Family = 'Segoe UI',
        [System.Drawing.FontStyle]$Style = [System.Drawing.FontStyle]::Regular
    )
    return (New-Object System.Drawing.Font -ArgumentList $Family, $Size, $Style)
}

function New-ZgwUiLabel {
    param(
        [string]$Text,
        [int]$X, [int]$Y, [int]$W, [int]$H,
        [System.Drawing.Font]$Font,
        [System.Drawing.Color]$Color,
        [string]$Align = 'MiddleLeft'
    )
    $label = New-Object System.Windows.Forms.Label
    $label.Text = $Text
    $label.Location = New-Object System.Drawing.Point -ArgumentList $X, $Y
    $label.Size = New-Object System.Drawing.Size -ArgumentList $W, $H
    $label.Font = $Font
    $label.ForeColor = $Color
    $label.BackColor = [System.Drawing.Color]::Transparent
    $label.AutoSize = $false
    $label.AutoEllipsis = $true
    if ($Align -eq 'TopLeft') { $label.TextAlign = [System.Drawing.ContentAlignment]::TopLeft }
    else { $label.TextAlign = [System.Drawing.ContentAlignment]::MiddleLeft }
    return $label
}

function New-ZgwUiButton {
    param(
        [string]$Text,
        [int]$X, [int]$Y, [int]$W, [int]$H,
        [System.Drawing.Font]$Font = $null,
        [bool]$Primary = $false
    )
    $button = New-Object System.Windows.Forms.Button
    $button.Text = $Text
    $button.Location = New-Object System.Drawing.Point -ArgumentList $X, $Y
    $button.Size = New-Object System.Drawing.Size -ArgumentList $W, $H
    $button.FlatStyle = [System.Windows.Forms.FlatStyle]::Flat
    $button.UseVisualStyleBackColor = $false
    $button.Cursor = [System.Windows.Forms.Cursors]::Hand
    if (-not $Font) { $Font = New-ZgwFont -Size 9 }
    $button.Font = $Font
    if ($Primary) {
        $button.BackColor = [System.Drawing.Color]::FromArgb(37, 99, 235)
        $button.ForeColor = [System.Drawing.Color]::White
        $button.FlatAppearance.BorderSize = 0
        $button.FlatAppearance.MouseOverBackColor = [System.Drawing.Color]::FromArgb(29, 78, 216)
        $button.FlatAppearance.MouseDownBackColor = [System.Drawing.Color]::FromArgb(30, 64, 175)
    } else {
        $button.BackColor = [System.Drawing.Color]::FromArgb(243, 244, 246)
        $button.ForeColor = [System.Drawing.Color]::FromArgb(17, 24, 39)
        $button.FlatAppearance.BorderColor = [System.Drawing.Color]::FromArgb(209, 213, 219)
        $button.FlatAppearance.BorderSize = 1
        $button.FlatAppearance.MouseOverBackColor = [System.Drawing.Color]::FromArgb(229, 231, 235)
    }
    return $button
}

function Show-ZgwMessage {
    param(
        [string]$Text,
        [string]$Title = 'ZGW for TotK Recomp',
        [string]$Icon = 'Information',
        [string]$Buttons = 'OK',
        [string]$Default = 'Button1'
    )
    $iconValue = [System.Windows.Forms.MessageBoxIcon]::$Icon
    $buttonValue = [System.Windows.Forms.MessageBoxButtons]::$Buttons
    $defaultValue = [System.Windows.Forms.MessageBoxDefaultButton]::$Default
    return [System.Windows.Forms.MessageBox]::Show($Text, $Title, $buttonValue, $iconValue, $defaultValue)
}

function Enable-ZgwDpiAwareness {    try {
        Add-Type -Namespace ZgwNative -Name DpiV2 -MemberDefinition @'
[DllImport("user32.dll")]
public static extern bool SetProcessDpiAwarenessContext(IntPtr value);
'@ -ErrorAction Stop
        $pointer = New-Object System.IntPtr -ArgumentList ([int]-4)
        if ([ZgwNative.DpiV2]::SetProcessDpiAwarenessContext($pointer)) { return }
    } catch { }
    try {
        Add-Type -Namespace ZgwNative -Name DpiBasic -MemberDefinition @'
[DllImport("user32.dll")]
public static extern bool SetProcessDPIAware();
'@ -ErrorAction Stop
        [void][ZgwNative.DpiBasic]::SetProcessDPIAware()
    } catch { }
}

# Keeps the black PowerShell window out of sight when ZGW-GUI.cmd started us.
function Hide-ZgwConsole {
    if ($env:ZGW_GUI_HIDE_CONSOLE -ne '1') { return }
    try {
        Add-Type -Namespace ZgwNative -Name ConsoleHost -MemberDefinition @'
[DllImport("kernel32.dll")]
public static extern IntPtr GetConsoleWindow();
[DllImport("user32.dll")]
public static extern bool ShowWindow(IntPtr hWnd, int n);
'@ -ErrorAction Stop
        $handle = [ZgwNative.ConsoleHost]::GetConsoleWindow()
        if ($handle -ne [IntPtr]::Zero) { [void][ZgwNative.ConsoleHost]::ShowWindow($handle, 0) }
    } catch { }
}

function Write-ZgwUiLog {
    param([string]$Text, [string]$Kind = 'info')
    $ui = $script:ui
    if (-not $ui -or -not $ui.LogBox) { return }
    $prefix = '  '
    switch ($Kind) {
        'warn' { $prefix = '! ' }
        'error' { $prefix = 'x ' }
        'step' { $prefix = '> ' }
        default { $prefix = '  ' }
    }
    $ui.LogBox.AppendText($prefix + $Text + "`r`n")
    if ($ui.LogBox.Lines.Count -gt 4000) {
        $keepFrom = $ui.LogBox.Lines.Count - 2500
        $keep = $ui.LogBox.Lines[$keepFrom..($ui.LogBox.Lines.Count - 1)]
        $ui.LogBox.Text = ($keep -join "`r`n") + "`r`n"
    }
    $ui.LogBox.SelectionStart = $ui.LogBox.Text.Length
    $ui.LogBox.ScrollToCaret()
}

function Set-ZgwBusy {
    param([bool]$Busy)
    $ui = $script:ui
    if (-not $ui -or -not $ui.Form) { return }
    $ui.InstallBtn.Enabled = -not $Busy
    $ui.RemoveBtn.Enabled = -not $Busy
    if ($ui.CheckBtn) { $ui.CheckBtn.Enabled = -not $Busy }
    $ui.BrowseSource.Enabled = -not $Busy
    $ui.BrowseGame.Enabled = -not $Busy
    $ui.FindGameBtn.Enabled = -not $Busy
    $ui.SourceBox.ReadOnly = $Busy
    $ui.GameBox.ReadOnly = $Busy
    $ui.LaunchCheck.Enabled = -not $Busy
    $ui.StopBtn.Visible = $Busy
    if (-not $Busy) { Update-ZgwPathHints }
}

function Update-ZgwPathHints {
    $ui = $script:ui
    if (-not $ui -or -not $ui.Form) { return }
    if ($ui.Job) { return }

    $sourceText = $ui.SourceBox.Text.Trim()
    $gameText = $ui.GameBox.Text.Trim()
    $sourceOk = $false
    $gameOk = $false

    if (-not $sourceText) {
        $ui.SourceHint.ForeColor = $ui.MutedColor
        $ui.SourceHint.Text = 'The folder TKMM merged into: it holds a RomfsLiteEX (or romfs) folder and an exefs folder.'
    } else {
        try {
            $quick = Get-ZgwSourceInventory -Path $sourceText -Quick
            $sourceOk = $true
            $bits = New-Object System.Collections.Generic.List[string]
            if ($quick.RomfsParts.Count -gt 0) { $bits.Add($quick.RomfsParts.Count.ToString() + ' RomfsLiteEX parts') }
            elseif ($quick.HasRomfs) { $bits.Add('romfs folder') }
            if ($quick.ExefsFiles.Count -gt 0) { $bits.Add($quick.ExefsFiles.Count.ToString() + ' exefs files') }
            if ($quick.HasCheats) { $bits.Add('cheats') }
            $line = 'TKMM merge result found: ' + ($bits -join ' - ')
            if ($quick.HasZgwPlugin) {
                $line += ' - ZGW plugin found'
                $ui.SourceHint.ForeColor = $ui.GoodColor
            } else {
                $line += ' - no ZGW plugin (is ZGW ticked in TKMM?)'
                $ui.SourceHint.ForeColor = $ui.WarnColor
            }
            if ($quick.ExefsSkipped.Count -gt 0) {
                $names = @($quick.ExefsSkipped | ForEach-Object { $_.Name })
                $line += ' - leaving out ' + ($names -join ', ')
            }
            $ui.SourceHint.Text = $line
        } catch {
            $ui.SourceHint.ForeColor = $ui.BadColor
            $ui.SourceHint.Text = $_.Exception.Message
        }
    }

    if (-not $gameText) {
        $ui.GameHint.ForeColor = $ui.MutedColor
        $ui.GameHint.Text = 'The TotK Recomp folder: the one with totk.exe and build-kit in it.'
    } else {
        try {
            $gameInfo = Test-ZgwGameFolder -Path $gameText
            $gameOk = $gameInfo.Ok
            if (-not $gameInfo.Ok) {
                $ui.GameHint.ForeColor = $ui.BadColor
                $ui.GameHint.Text = ($gameInfo.Blocking -join ' ')
            } else {
                $bits = New-Object System.Collections.Generic.List[string]
                $bits.Add('TotK Recomp ' + $gameInfo.Version)
                try {
                    $spec = Get-ZgwPatchSpec -ScriptRoot $ui.ScriptRoot
                    $patch = Test-ZgwPatchState -Game $gameInfo.Path -Spec $spec
                    switch ($patch.Overall) {
                        'Patched' { $bits.Add('patch applied') }
                        'Outdated' { $bits.Add('older ZGW patch: fine for game 1.2.1, not for 1.4.3 - it will be upgraded') }
                        'Original' { $bits.Add('patch will be applied on install') }
                        'Unsupported' { $bits.Add('patch not applied for this version (see README)') }
                        'Missing' { $bits.Add('build files missing') }
                        default { $bits.Add('patch state mixed') }
                    }
                } catch { }
                if ($gameInfo.ModInstalled) { $bits.Add('ZGW installed - it will be replaced') }
                $ui.GameHint.Text = ($bits -join ' - ')
                $ui.GameHint.ForeColor = $ui.MutedColor
                if ($gameInfo.Warnings.Count -gt 0) { $ui.GameHint.ForeColor = $ui.WarnColor }
            }
        } catch {
            $ui.GameHint.ForeColor = $ui.BadColor
            $ui.GameHint.Text = $_.Exception.Message
        }
    }

    $ui.InstallBtn.Enabled = ($sourceOk -and $gameOk)
    $ui.RemoveBtn.Enabled = $gameOk
}

function Confirm-ZgwInstall {
    $ui = $script:ui
    try { $quick = Get-ZgwSourceInventory -Path $ui.SourceBox.Text.Trim() -Quick }
    catch { Show-ZgwMessage -Text $_.Exception.Message -Icon 'Warning' | Out-Null; return $false }

    $gameInfo = Test-ZgwGameFolder -Path $ui.GameBox.Text.Trim()
    if (-not $gameInfo.Ok) {
        Show-ZgwMessage -Text ($gameInfo.Blocking -join "`r`n") -Icon 'Warning' | Out-Null
        return $false
    }

    $lines = New-Object System.Collections.Generic.List[string]
    $lines.Add('Build ZGW from:')
    $lines.Add('  ' + $quick.TitleRoot)
    $lines.Add('')
    $lines.Add('Into:')
    $lines.Add('  ' + (Join-Path $gameInfo.ModsPath 'ZGW'))
    $lines.Add('')
    if ($gameInfo.ModInstalled) { $lines.Add('This replaces the ZGW folder that is in the game now.') }
    try {
        $spec = Get-ZgwPatchSpec -ScriptRoot $ui.ScriptRoot
        $patch = Test-ZgwPatchState -Game $gameInfo.Path -Spec $spec
        if ($patch.Overall -eq 'Original') {
            $lines.Add('It also patches TotK Recomp''s build files (the originals are kept as .orig).')
        } elseif ($patch.Overall -eq 'Outdated') {
            $lines.Add('It also upgrades TotK Recomp''s older ZGW patch (the files it has are kept as .orig).')
        } elseif ($patch.Overall -eq 'Patched') {
            $lines.Add('TotK Recomp''s build files are already patched.')
        } else {
            $lines.Add('Note: TotK Recomp''s build files will not be patched. ' + $patch.Reason)
        }
    } catch { }
    $lines.Add('')
    $lines.Add('The game must stay closed until this finishes. It usually takes a minute or two.')
    $lines.Add('')
    $lines.Add('Continue?')

    $answer = Show-ZgwMessage -Text ($lines -join "`r`n") -Icon 'Question' -Buttons 'YesNo' -Default 'Button2'
    return ($answer -eq [System.Windows.Forms.DialogResult]::Yes)
}

function Start-ZgwWorker {
    param(
        [string]$Action,
        [string]$Source,
        [string]$Game,
        [string]$Name,
        [string]$CorePath,
        [string]$ScriptRoot
    )
    $queue = New-Object 'System.Collections.Concurrent.ConcurrentQueue[object]'
    $powerShell = [PowerShell]::Create()
    $null = $powerShell.AddScript({
        param($CorePath, $Queue, $Action, $Source, $Game, $Name, $ScriptRoot)
        $ErrorActionPreference = 'Stop'
        . $CorePath
        $log = { param($Message) $Queue.Enqueue($Message) }
        try {
            if ($Action -eq 'install') {
                $result = Invoke-ZgwInstall -Source $Source -Game $Game -Name $Name -Log $log -ScriptRoot $ScriptRoot
                return @{ Ok = $true; Action = $Action; Result = $result; Error = '' }
            }
            if ($Action -eq 'uninstall') {
                $result = Invoke-ZgwUninstall -Game $Game -Name $Name -Log $log -ScriptRoot $ScriptRoot
                return @{ Ok = $true; Action = $Action; Result = $result; Error = '' }
            }
            return @{ Ok = $false; Action = $Action; Result = $null; Error = 'Unknown action.' }
        } catch {
            return @{ Ok = $false; Action = $Action; Result = $null; Error = $_.Exception.Message }
        }
    })
    $null = $powerShell.AddArgument($CorePath).AddArgument($queue).AddArgument($Action).AddArgument($Source).AddArgument($Game).AddArgument($Name).AddArgument($ScriptRoot)
    $handle = $powerShell.BeginInvoke()
    return @{ PowerShell = $powerShell; Handle = $handle; Queue = $queue; Action = $Action }
}

function Drain-ZgwWorkerQueue {
    $ui = $script:ui
    if (-not $ui -or -not $ui.Job) { return }
    [object]$message = $null
    $count = 0
    while ($ui.Job.Queue.TryDequeue([ref]$message)) {
        if ($message) {
            Write-ZgwUiLog -Text ([string]$message.Text) -Kind ([string]$message.Kind)
            if ($message.Percent -ge 0) {
                $value = [int]$message.Percent
                if ($value -lt 0) { $value = 0 }
                if ($value -gt 100) { $value = 100 }
                $ui.Progress.Value = $value
            }
            if ($message.Kind -eq 'step') { $ui.StatusLabel.Text = [string]$message.Text }
        }
        $message = $null
        $count++
        if ($count -ge 400) { break }
    }
}

function Complete-ZgwWorker {
    $ui = $script:ui
    if (-not $ui -or -not $ui.Job) { return }
    $job = $ui.Job
    $state = $job.PowerShell.InvocationStateInfo.State
    if ($state -eq 'Running' -or $state -eq 'NotStarted') { return }

    Drain-ZgwWorkerQueue

    $outcome = $null
    $errorText = ''
    try {
        $output = @($job.PowerShell.EndInvoke($job.Handle))
        if ($output.Count -gt 0) { $outcome = $output[$output.Count - 1] }
    } catch {
        $errorText = $_.Exception.Message
    }
    if (-not $errorText -and $job.PowerShell.Streams.Error.Count -gt 0) {
        $errorText = (@($job.PowerShell.Streams.Error | ForEach-Object { $_.ToString() }) -join ' ')
    }
    try { $job.PowerShell.Dispose() } catch { }
    $ui.Job = $null
    Set-ZgwBusy $false

    if ($state -eq 'Stopped') {
        $ui.Progress.Value = 0
        $ui.StatusLabel.Text = 'Stopped.'
        Write-ZgwUiLog -Text 'Stopped. Nothing was left half-installed.' -Kind 'warn'
        Show-ZgwMessage -Text 'Stopped. Nothing was left half-installed.' -Icon 'Information' | Out-Null
        return
    }
    if ($errorText) {
        $ui.Progress.Value = 0
        $ui.StatusLabel.Text = 'Something went wrong.'
        Write-ZgwUiLog -Text $errorText -Kind 'error'
        Show-ZgwMessage -Text $errorText -Icon 'Error' | Out-Null
        return
    }
    if (-not $outcome) {
        $text = 'The work stopped without a result. Check the log above.'
        $ui.StatusLabel.Text = 'Something went wrong.'
        Write-ZgwUiLog -Text $text -Kind 'error'
        Show-ZgwMessage -Text $text -Icon 'Error' | Out-Null
        return
    }
    if (-not $outcome.Ok) {
        $text = [string]$outcome.Error
        if (-not $text) { $text = 'The work stopped without a result. Check the log above.' }
        $ui.Progress.Value = 0
        $ui.StatusLabel.Text = 'Something went wrong.'
        Write-ZgwUiLog -Text $text -Kind 'error'
        Show-ZgwMessage -Text $text -Icon 'Error' | Out-Null
        return
    }

    $result = $outcome.Result
    $ui.Progress.Value = 100
    Save-ZgwSettings -Source $ui.SourceBox.Text.Trim() -Game $ui.GameBox.Text.Trim() -LaunchGame $ui.LaunchCheck.Checked

    if ($outcome.Action -eq 'install') {
        $ui.StatusLabel.Text = 'Done.'
        Write-ZgwUiLog -Text $result.Message -Kind 'info'
        foreach ($warning in $result.Warnings) { Write-ZgwUiLog -Text $warning -Kind 'warn' }
        if ($result.Skipped.Count -gt 0) {
            foreach ($skipped in $result.Skipped) {
                Write-ZgwUiLog -Text ('Left out ' + $skipped.Name + ': ' + $skipped.Reason) -Kind 'info'
            }
        }
        $gameInfo = Test-ZgwGameFolder -Path $ui.GameBox.Text.Trim()
        # What the install looks like now, and what is left: the verdict itself only appears once the game has rebuilt.
        $state = $null
        try { $state = Get-ZgwInstallState -Game $ui.GameBox.Text.Trim() -Name 'ZGW' -ScriptRoot $ui.ScriptRoot } catch { $state = $null }
        if ($state) {
            Write-ZgwUiLog -Text '' -Kind 'info'
            foreach ($line in @(Format-ZgwInstallState -State $state)) { Write-ZgwUiLog -Text $line -Kind 'info' }
        }
        $lines = New-Object System.Collections.Generic.List[string]
        $lines.Add('ZGW is installed in mods\ZGW.')
        $lines.Add($result.Files.ToString() + ' files, ' + (Format-ZgwSize $result.Bytes) + ' copied.')
        $lines.Add('')
        $lines.Add($result.PatchMessage)
        if ($result.Warnings.Count -gt 0) {
            $lines.Add('')
            $lines.Add('Read the log above: there are ' + $result.Warnings.Count + ' warning(s).')
        }
        $lines.Add('')
        if ($state) { $lines.Add('Next: ' + $state.NextStep) }
        else { $lines.Add('Next: start totk.exe. It rebuilds the game first (a few minutes), then starts with ZGW.') }
        $lines.Add('Keep the resolution at 1080p for this first run.')
        $lines.Add('In the game, open the mods tab (F1): "Use ZGW without its code" must be off.')
        $icon = 'Information'
        if ($result.PatchState -ne 'Patched') { $icon = 'Warning' }
        Show-ZgwMessage -Text ($lines -join "`r`n") -Icon $icon | Out-Null

        if ($ui.LaunchCheck.Checked -and $gameInfo.Ok -and $gameInfo.TotkExe) {
            try {
                Start-Process -FilePath $gameInfo.TotkExe -WorkingDirectory $gameInfo.Path
                Write-ZgwUiLog -Text 'Started totk.exe. The game rebuilds first (a few minutes).' -Kind 'info'
            } catch {
                Write-ZgwUiLog -Text ('Could not start totk.exe: ' + $_.Exception.Message) -Kind 'warn'
            }
        }
    } else {
        $ui.StatusLabel.Text = 'Done.'
        Write-ZgwUiLog -Text $result.Message -Kind 'info'
        foreach ($warning in $result.Warnings) { Write-ZgwUiLog -Text $warning -Kind 'warn' }
        $lines = New-Object System.Collections.Generic.List[string]
        $lines.Add($result.Message)
        $lines.Add('')
        $lines.Add('Start totk.exe once to rebuild the game without ZGW.')
        Show-ZgwMessage -Text ($lines -join "`r`n") -Icon 'Information' | Out-Null
    }
}

function Start-ZgwUiWork {
    param([string]$Action)
    $ui = $script:ui
    if ($ui.Job) { return }
    $ui.LogBox.Clear()
    $ui.Progress.Value = 0
    if ($Action -eq 'install') { $ui.StatusLabel.Text = 'Installing ZGW...' }
    else { $ui.StatusLabel.Text = 'Removing ZGW...' }
    Set-ZgwBusy $true
    $ui.Job = Start-ZgwWorker -Action $Action -Source $ui.SourceBox.Text.Trim() -Game $ui.GameBox.Text.Trim() -Name 'ZGW' -CorePath $ui.CorePath -ScriptRoot $ui.ScriptRoot
    $ui.WorkTimer.Start()
}

function Show-ZgwInstallPicker {
    param($Items)

    $form = New-Object System.Windows.Forms.Form
    $form.AutoScaleMode = 'None'
    $form.Text = 'Choose your TotK Recomp folder'
    $form.ClientSize = New-Object System.Drawing.Size -ArgumentList 720, 300
    $form.StartPosition = 'CenterScreen'
    $form.MinimizeBox = $false
    $form.MaximizeBox = $false
    $form.FormBorderStyle = [System.Windows.Forms.FormBorderStyle]::FixedDialog
    $form.Font = New-ZgwFont -Size 9

    $list = New-Object System.Windows.Forms.ListBox
    $list.Location = New-Object System.Drawing.Point -ArgumentList 14, 14
    $list.Size = New-Object System.Drawing.Size -ArgumentList 692, 210
    $list.Font = New-ZgwFont -Size 9

    $paths = @()
    foreach ($item in @($Items)) {
        $details = @()
        if ($item.Version) { $details += [string]$item.Version }
        if ($item.VersionSupported) { $details += 'supported' }
        if ($item.HasMod) { $details += 'ZGW installed' }
        $label = [string]$item.Path
        if ($details.Count -gt 0) { $label += '   -   ' + ($details -join ' - ') }
        $list.Items.Add($label) | Out-Null
        $paths += [string]$item.Path
    }
    if ($list.Items.Count -gt 0) { $list.SelectedIndex = 0 }

    $state = @{ Chosen = $null }
    $ok = New-ZgwUiButton -Text 'Use this folder' -X 500 -Y 244 -W 204 -H 36 -Primary $true
    $ok.DialogResult = [System.Windows.Forms.DialogResult]::OK
    $form.AcceptButton = $ok
    $cancel = New-ZgwUiButton -Text 'Cancel' -X 404 -Y 244 -W 84 -H 36
    $cancel.DialogResult = [System.Windows.Forms.DialogResult]::Cancel
    $form.CancelButton = $cancel
    $ok.add_Click({
        $index = $list.SelectedIndex
        if ($index -ge 0 -and $index -lt $paths.Count) { $state.Chosen = $paths[$index] }
    })

    $form.Controls.Add($list)
    $form.Controls.Add($ok)
    $form.Controls.Add($cancel)
    $measure = $form.CreateGraphics()
    $scale = 1.0
    try { $scale = [double]$measure.DpiX / 96.0 } finally { $measure.Dispose() }
    if ($scale -gt 1.01) {
        $form.Scale((New-Object System.Drawing.SizeF -ArgumentList ([single]$scale), ([single]$scale)))
    }
    $dialogResult = $form.ShowDialog()
    $form.Dispose()
    if ($dialogResult -eq [System.Windows.Forms.DialogResult]::OK) { return $state.Chosen }
    return $null
}

# ---------------------------------------------------------------------------
# The window
# ---------------------------------------------------------------------------

function New-ZgwMainForm {
    param(
        [hashtable]$Ui,
        [string]$Source = '',
        [string]$Game = '',
        [bool]$LaunchGame = $false,
        [string]$CorePath,
        [string]$ScriptRoot
    )

    $Ui.CorePath = $CorePath
    $Ui.ScriptRoot = $ScriptRoot
    $Ui.MutedColor = [System.Drawing.Color]::FromArgb(100, 116, 139)
    $Ui.GoodColor = [System.Drawing.Color]::FromArgb(4, 120, 87)
    $Ui.WarnColor = [System.Drawing.Color]::FromArgb(180, 83, 9)
    $Ui.BadColor = [System.Drawing.Color]::FromArgb(185, 28, 28)

    $form = New-Object System.Windows.Forms.Form
    # The layout below is written for 96 dpi; it is scaled for the real display
    # after all controls exist (WinForms reports DeviceDpi as 96 under Windows
    # PowerShell, so its own auto-scaling cannot be relied on).
    $form.AutoScaleMode = 'None'
    $form.Text = 'ZGW for TotK Recomp'
    $form.ClientSize = New-Object System.Drawing.Size -ArgumentList 920, 760
    $form.MinimumSize = New-Object System.Drawing.Size -ArgumentList 700, 540
    $form.StartPosition = [System.Windows.Forms.FormStartPosition]::CenterScreen
    $form.BackColor = [System.Drawing.Color]::FromArgb(248, 250, 252)
    $form.Font = New-ZgwFont -Size 9
    $form.Icon = [System.Drawing.SystemIcons]::Application
    $Ui.Form = $form

    $title = New-ZgwUiLabel -Text 'ZGW for TotK Recomp' -X 18 -Y 10 -W 700 -H 36 -Font (New-ZgwFont -Size 17.5 -Style ([System.Drawing.FontStyle]::Bold)) -Color ([System.Drawing.Color]::FromArgb(15, 23, 42))
    $subtitle = New-ZgwUiLabel -Text 'Point at the folder TKMM merged into, pick your TotK Recomp folder, then press Install.' -X 20 -Y 46 -W 880 -H 24 -Font (New-ZgwFont -Size 9.75) -Color $Ui.MutedColor

    $rule = New-Object System.Windows.Forms.Panel
    $rule.Location = New-Object System.Drawing.Point -ArgumentList 18, 82
    $rule.Size = New-Object System.Drawing.Size -ArgumentList 884, 1
    $rule.BackColor = [System.Drawing.Color]::FromArgb(226, 232, 240)

    $stepOne = New-ZgwUiLabel -Text '1.  Your TKMM merge result' -X 18 -Y 94 -W 500 -H 24 -Font (New-ZgwFont -Size 10.5 -Style ([System.Drawing.FontStyle]::Bold)) -Color ([System.Drawing.Color]::FromArgb(31, 41, 55))

    $sourceBox = New-Object System.Windows.Forms.TextBox
    $sourceBox.Location = New-Object System.Drawing.Point -ArgumentList 18, 120
    $sourceBox.Size = New-Object System.Drawing.Size -ArgumentList 786, 26
    $sourceBox.Font = New-ZgwFont -Size 9.75
    $sourceBox.BorderStyle = [System.Windows.Forms.BorderStyle]::FixedSingle
    $sourceBox.Text = $Source
    $sourceBox.Anchor = 'Top,Left,Right'
    $Ui.SourceBox = $sourceBox

    $browseSource = New-ZgwUiButton -Text 'Browse...' -X 812 -Y 119 -W 90 -H 28
    $browseSource.Anchor = 'Top,Right'
    $Ui.BrowseSource = $browseSource

    $sourceHint = New-ZgwUiLabel -Text '' -X 18 -Y 150 -W 884 -H 32 -Font (New-ZgwFont -Size 8.75) -Color $Ui.MutedColor
    $sourceHint.Anchor = 'Top,Left,Right'
    $Ui.SourceHint = $sourceHint

    $stepTwo = New-ZgwUiLabel -Text '2.  Your TotK Recomp folder' -X 18 -Y 192 -W 500 -H 24 -Font (New-ZgwFont -Size 10.5 -Style ([System.Drawing.FontStyle]::Bold)) -Color ([System.Drawing.Color]::FromArgb(31, 41, 55))

    $gameBox = New-Object System.Windows.Forms.TextBox
    $gameBox.Location = New-Object System.Drawing.Point -ArgumentList 18, 218
    $gameBox.Size = New-Object System.Drawing.Size -ArgumentList 654, 26
    $gameBox.Font = New-ZgwFont -Size 9.75
    $gameBox.BorderStyle = [System.Windows.Forms.BorderStyle]::FixedSingle
    $gameBox.Text = $Game
    $gameBox.Anchor = 'Top,Left,Right'
    $Ui.GameBox = $gameBox

    $browseGame = New-ZgwUiButton -Text 'Browse...' -X 680 -Y 217 -W 90 -H 28
    $browseGame.Anchor = 'Top,Right'
    $Ui.BrowseGame = $browseGame

    $findGame = New-ZgwUiButton -Text 'Find game folder' -X 778 -Y 217 -W 124 -H 28
    $findGame.Anchor = 'Top,Right'
    $Ui.FindGameBtn = $findGame

    $gameHint = New-ZgwUiLabel -Text '' -X 18 -Y 248 -W 884 -H 32 -Font (New-ZgwFont -Size 8.75) -Color $Ui.MutedColor
    $gameHint.Anchor = 'Top,Left,Right'
    $Ui.GameHint = $gameHint

    $installBtn = New-ZgwUiButton -Text 'Install ZGW' -X 18 -Y 292 -W 250 -H 46 -Font (New-ZgwFont -Size 11.5 -Style ([System.Drawing.FontStyle]::Bold)) -Primary $true
    $Ui.InstallBtn = $installBtn

    $removeBtn = New-ZgwUiButton -Text 'Remove ZGW' -X 280 -Y 296 -W 180 -H 38
    $Ui.RemoveBtn = $removeBtn

    $launchCheck = New-Object System.Windows.Forms.CheckBox
    $launchCheck.Text = 'Start the game when it''s done (it rebuilds first)'
    $launchCheck.Location = New-Object System.Drawing.Point -ArgumentList 488, 302
    $launchCheck.Size = New-Object System.Drawing.Size -ArgumentList 414, 24
    $launchCheck.Font = New-ZgwFont -Size 9
    $launchCheck.ForeColor = [System.Drawing.Color]::FromArgb(55, 65, 81)
    $launchCheck.Checked = $LaunchGame
    $Ui.LaunchCheck = $launchCheck

    $logLabel = New-ZgwUiLabel -Text 'What happened' -X 18 -Y 352 -W 300 -H 20 -Font (New-ZgwFont -Size 10 -Style ([System.Drawing.FontStyle]::Bold)) -Color ([System.Drawing.Color]::FromArgb(31, 41, 55))

    # Says whether the install can run ZGW right now: release, build files, mod folder, plugin verdict and the next step.
    $checkBtn = New-ZgwUiButton -Text 'Check this install' -X 326 -Y 346 -W 160 -H 26
    $Ui.CheckBtn = $checkBtn

    $logBox = New-Object System.Windows.Forms.TextBox
    $logBox.Location = New-Object System.Drawing.Point -ArgumentList 18, 374
    $logBox.Size = New-Object System.Drawing.Size -ArgumentList 884, 298
    $logBox.Multiline = $true
    $logBox.ReadOnly = $true
    $logBox.WordWrap = $false
    $logBox.ScrollBars = [System.Windows.Forms.ScrollBars]::Vertical
    $logBox.BackColor = [System.Drawing.Color]::FromArgb(15, 23, 42)
    $logBox.ForeColor = [System.Drawing.Color]::FromArgb(226, 232, 240)
    $logBox.BorderStyle = [System.Windows.Forms.BorderStyle]::FixedSingle
    $logBox.Font = New-ZgwFont -Size 9 -Family 'Consolas'
    $logBox.Anchor = 'Top,Bottom,Left,Right'
    $logBox.Text = "ZGW for TotK Recomp`r`n`r`n1. Point at the folder TKMM merged into.`r`n2. Pick the TotK Recomp folder (the one with totk.exe).`r`n3. Press Install ZGW.`r`n`r`nNothing is changed until you press a button.`r`n"
    $Ui.LogBox = $logBox

    $statusLabel = New-ZgwUiLabel -Text 'Ready.' -X 18 -Y 684 -W 760 -H 22 -Font (New-ZgwFont -Size 9) -Color $Ui.MutedColor
    $statusLabel.Anchor = 'Bottom,Left,Right'
    $Ui.StatusLabel = $statusLabel

    $progress = New-Object System.Windows.Forms.ProgressBar
    $progress.Location = New-Object System.Drawing.Point -ArgumentList 18, 710
    $progress.Size = New-Object System.Drawing.Size -ArgumentList 790, 18
    $progress.Minimum = 0
    $progress.Maximum = 100
    $progress.Style = [System.Windows.Forms.ProgressBarStyle]::Continuous
    $progress.Anchor = 'Bottom,Left,Right'
    $Ui.Progress = $progress

    $stopBtn = New-ZgwUiButton -Text 'Stop' -X 836 -Y 704 -W 66 -H 28
    $stopBtn.Anchor = 'Bottom,Right'
    $stopBtn.Visible = $false
    $Ui.StopBtn = $stopBtn

    $hintTimer = New-Object System.Windows.Forms.Timer
    $hintTimer.Interval = 600
    $hintTimer.add_Tick({
        $Ui.HintTimer.Stop()
        Update-ZgwPathHints
    })
    $Ui.HintTimer = $hintTimer

    $workTimer = New-Object System.Windows.Forms.Timer
    $workTimer.Interval = 120
    $workTimer.add_Tick({
        if (-not $Ui.Job) { $Ui.WorkTimer.Stop(); return }
        Drain-ZgwWorkerQueue
        Complete-ZgwWorker
    })
    $Ui.WorkTimer = $workTimer

    # --- events -------------------------------------------------------------
    $sourceBox.add_TextChanged({
        $Ui.HintTimer.Stop()
        $Ui.HintTimer.Start()
    })
    $gameBox.add_TextChanged({
        $Ui.HintTimer.Stop()
        $Ui.HintTimer.Start()
    })

    $browseSource.add_Click({
        $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
        $dialog.Description = 'Pick the folder TKMM merged into (it holds RomfsLiteEX or romfs, and exefs).'
        $dialog.ShowNewFolderButton = $false
        $current = ConvertTo-ZgwFullPath $Ui.SourceBox.Text
        if ($current -and (Test-Path -LiteralPath $current)) { $dialog.SelectedPath = $current }
        if ($dialog.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            $Ui.SourceBox.Text = $dialog.SelectedPath
        }
        $dialog.Dispose()
    })

    $browseGame.add_Click({
        $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
        $dialog.Description = 'Pick your TotK Recomp folder (the one with totk.exe in it).'
        $dialog.ShowNewFolderButton = $false
        $current = ConvertTo-ZgwFullPath $Ui.GameBox.Text
        if ($current -and (Test-Path -LiteralPath $current)) { $dialog.SelectedPath = $current }
        if ($dialog.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
            $Ui.GameBox.Text = $dialog.SelectedPath
        }
        $dialog.Dispose()
    })

    $findGame.add_Click({
        $Ui.Form.Cursor = [System.Windows.Forms.Cursors]::WaitCursor
        try { $found = @(Find-ZgwRecompFolders) } catch { $found = @() }
        finally { $Ui.Form.Cursor = [System.Windows.Forms.Cursors]::Default }
        if ($found.Count -eq 0) {
            Show-ZgwMessage -Text 'Could not find a TotK Recomp folder automatically. Press Browse... and pick the folder that has totk.exe in it.' -Icon 'Information' | Out-Null
            return
        }
        if ($found.Count -eq 1) {
            $Ui.GameBox.Text = $found[0].Path
            return
        }
        $picked = Show-ZgwInstallPicker -Items $found
        if ($picked) { $Ui.GameBox.Text = $picked }
    })

    $installBtn.add_Click({
        if ($Ui.Job) { return }
        if (-not $Ui.SourceBox.Text.Trim()) {
            Show-ZgwMessage -Text 'Choose the folder TKMM merged into first.' -Icon 'Information' | Out-Null
            return
        }
        if (-not $Ui.GameBox.Text.Trim()) {
            Show-ZgwMessage -Text 'Choose your TotK Recomp folder first.' -Icon 'Information' | Out-Null
            return
        }
        if (-not (Confirm-ZgwInstall)) { return }
        Start-ZgwUiWork -Action 'install'
    })

    $removeBtn.add_Click({
        if ($Ui.Job) { return }
        $gamePath = ConvertTo-ZgwFullPath $Ui.GameBox.Text
        if (-not $gamePath) {
            Show-ZgwMessage -Text 'Choose your TotK Recomp folder first.' -Icon 'Information' | Out-Null
            return
        }
        $text = "This removes mods\ZGW from the game and puts TotK Recomp's original build files back." + "`r`n`r`n" +
                'Your saves and other mods are not touched.' + "`r`n`r`n" + 'Continue?'
        $answer = Show-ZgwMessage -Text $text -Icon 'Question' -Buttons 'YesNo' -Default 'Button2'
        if ($answer -ne [System.Windows.Forms.DialogResult]::Yes) { return }
        Start-ZgwUiWork -Action 'uninstall'
    })

    $stopBtn.add_Click({
        if ($Ui.Job) {
            $Ui.StatusLabel.Text = 'Stopping...'
            try { $Ui.Job.PowerShell.Stop() } catch { }
        }
    })

    $checkBtn.add_Click({
        $gamePath = ConvertTo-ZgwFullPath $Ui.GameBox.Text
        if (-not $gamePath) {
            Show-ZgwMessage -Text 'Choose your TotK Recomp folder first.' -Icon 'Information' | Out-Null
            return
        }
        $Ui.Form.Cursor = [System.Windows.Forms.Cursors]::WaitCursor
        $state = $null
        try {
            $state = Get-ZgwInstallState -Game $gamePath -Name 'ZGW' -ScriptRoot $Ui.ScriptRoot
        } catch {
            Show-ZgwMessage -Text $_.Exception.Message -Icon 'Error' | Out-Null
            return
        } finally {
            $Ui.Form.Cursor = [System.Windows.Forms.Cursors]::Default
        }
        $report = @(Format-ZgwInstallState -State $state)
        Write-ZgwUiLog -Text '' -Kind 'info'
        foreach ($line in $report) { Write-ZgwUiLog -Text $line -Kind 'info' }
        $icon = 'Information'
        if ($state.NextKind -eq 'fail') { $icon = 'Error' }
        elseif ($state.NextKind -eq 'todo') { $icon = 'Warning' }
        Show-ZgwMessage -Text ($report -join "`r`n") -Icon $icon | Out-Null
    })

    $form.add_Shown({
        Hide-ZgwConsole
        # WinForms applies the DPI scaling when the window is first shown, so
        # fit it to the screen here, where the real size is known.
        $work = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
        if ($Ui.Form.Width -gt $work.Width - 30) { $Ui.Form.Width = $work.Width - 30 }
        if ($Ui.Form.Height -gt $work.Height - 30) { $Ui.Form.Height = $work.Height - 30 }
        $Ui.Form.Location = New-Object System.Drawing.Point -ArgumentList ([int]($work.Left + ($work.Width - $Ui.Form.Width) / 2)), ([int]($work.Top + ($work.Height - $Ui.Form.Height) / 2))
        Update-ZgwPathHints
        if (-not $Ui.GameBox.Text.Trim()) {
            $Ui.Form.Cursor = [System.Windows.Forms.Cursors]::WaitCursor
            try {
                $found = @(Find-ZgwRecompFolders)
                if ($found.Count -eq 1) {
                    $Ui.GameBox.Text = $found[0].Path
                } elseif ($found.Count -gt 1) {
                    $supported = @($found | Where-Object { $_.VersionSupported })
                    $pool = @($found)
                    if ($supported.Count -gt 0) { $pool = $supported }
                    $best = $pool | Sort-Object @{ Expression = { if ($_.LogTime) { $_.LogTime } else { [datetime]::MinValue } } } -Descending | Select-Object -First 1
                    if ($best) { $Ui.GameBox.Text = $best.Path }
                }
            } catch { }
            finally { $Ui.Form.Cursor = [System.Windows.Forms.Cursors]::Default }
            Update-ZgwPathHints
        }
    })

    $form.add_FormClosing({
        param($sender, $eventArgs)
        if ($Ui.Job) {
            $answer = Show-ZgwMessage -Text 'ZGW is still working. Stop it and close?' -Icon 'Question' -Buttons 'YesNo' -Default 'Button2'
            if ($answer -ne [System.Windows.Forms.DialogResult]::Yes) {
                $eventArgs.Cancel = $true
                return
            }
            try { $Ui.Job.PowerShell.Stop() } catch { }
        }
        $Ui.HintTimer.Stop()
        $Ui.WorkTimer.Stop()
        if (-not $Ui.SuppressSettingsSave) {
            Save-ZgwSettings -Source $Ui.SourceBox.Text.Trim() -Game $Ui.GameBox.Text.Trim() -LaunchGame $Ui.LaunchCheck.Checked
        }
    })

    # --- layout -------------------------------------------------------------
    foreach ($control in @(
            $title, $subtitle, $rule, $stepOne, $sourceBox, $browseSource, $sourceHint,
            $stepTwo, $gameBox, $browseGame, $findGame, $gameHint, $installBtn, $removeBtn,
            $launchCheck, $logLabel, $checkBtn, $logBox, $statusLabel, $progress, $stopBtn
        )) {
        $form.Controls.Add($control)
    }

    # High display scaling can otherwise make the window taller than the screen.
    $measure = [System.Drawing.Graphics]::FromHwnd([IntPtr]::Zero)
    $scale = 1.0
    try { $scale = [double]$measure.DpiX / 96.0 } finally { $measure.Dispose() }
    if ($scale -gt 1.01) {
        $form.Scale((New-Object System.Drawing.SizeF -ArgumentList ([single]$scale), ([single]$scale)))
    }
    $work = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
    $maxWidth = $work.Width - 30
    $maxHeight = $work.Height - 30
    if ($form.Width -gt $maxWidth) { $form.Width = $maxWidth }
    if ($form.Height -gt $maxHeight) { $form.Height = $maxHeight }

    return $form
}

# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------

# Runs the install in the same background worker the window uses, without the
# window. Used to test the worker path and handy when a log is all you want.
if ($WorkerTest) {
    if (-not $Source -or -not $Game) {
        Write-Host 'Usage: ZGW-GUI.ps1 -WorkerTest -Source "<TKMM merge folder>" -Game "<TotK Recomp folder>"'
        exit 2
    }
    $job = Start-ZgwWorker -Action 'install' -Source $Source -Game $Game -Name 'ZGW' -CorePath (Join-Path $here 'ZGW-Core.ps1') -ScriptRoot $here
    $deadline = [DateTime]::UtcNow.AddMinutes(10)
    while ($job.PowerShell.InvocationStateInfo.State -eq 'Running' -and [DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 200
    }
    [object]$message = $null
    while ($job.Queue.TryDequeue([ref]$message)) {
        $prefix = '  '
        if ($message.Kind -eq 'warn') { $prefix = '! ' }
        elseif ($message.Kind -eq 'error') { $prefix = 'x ' }
        Write-Host ($prefix + $message.Text)
        $message = $null
    }
    $outcome = $null
    try {
        $output = @($job.PowerShell.EndInvoke($job.Handle))
        if ($output.Count -gt 0) { $outcome = $output[$output.Count - 1] }
    } catch {
        Write-Host ('x ' + $_.Exception.Message)
    }
    try { $job.PowerShell.Dispose() } catch { }
    if ($outcome -and $outcome.Ok) {
        Write-Host ''
        Write-Host ('WORKER OK: ' + $outcome.Result.Message)
        exit 0
    }
    $errorText = 'no outcome'
    if ($outcome -and $outcome.Error) { $errorText = [string]$outcome.Error }
    Write-Host ''
    Write-Host ('WORKER FAILED: ' + $errorText)
    exit 1
}

if ($SelfTest) {
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    Enable-ZgwDpiAwareness
    $ui = @{ SuppressSettingsSave = $true }
    $form = New-ZgwMainForm -Ui $ui -Source 'C:\Example\TKMM-export' -Game 'C:\Example\TotK' -CorePath (Join-Path $here 'ZGW-Core.ps1') -ScriptRoot $here
    $required = @('Form', 'SourceBox', 'GameBox', 'SourceHint', 'GameHint', 'InstallBtn', 'RemoveBtn',
        'BrowseSource', 'BrowseGame', 'FindGameBtn', 'CheckBtn', 'LogBox', 'Progress', 'StatusLabel', 'StopBtn',
        'WorkTimer', 'HintTimer', 'CorePath', 'ScriptRoot')
    $missing = @($required | Where-Object { -not $ui.ContainsKey($_) })
    $problems = New-Object System.Collections.Generic.List[string]
    if ($missing.Count -gt 0) { $problems.Add('missing: ' + ($missing -join ', ')) }

    # Show it invisibly so WinForms applies the display scaling and the
    # sizing that the Shown handler does, then measure the real layout.
    $form.Opacity = 0
    $form.ShowInTaskbar = $false
    $form.Show()
    [System.Windows.Forms.Application]::DoEvents()
    Start-Sleep -Milliseconds 400
    [System.Windows.Forms.Application]::DoEvents()

    $count = $form.Controls.Count
    $work = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
    $dpi = 96
    $measure = $form.CreateGraphics()
    try { $dpi = $measure.DpiX } catch { } finally { if ($measure) { $measure.Dispose() } }
    $scale = $dpi / 96.0
    $designWidth = [int][Math]::Round(920 * $scale)
    $designHeight = [int][Math]::Round(760 * $scale)
    if ($count -lt 15) { $problems.Add('only ' + $count + ' controls were created') }
    if ($form.Width -gt $work.Width - 29) { $problems.Add('the window is wider than the screen') }
    if ($form.Height -gt $work.Height - 29) { $problems.Add('the window is taller than the screen') }
    if ($form.ClientSize.Width -gt $designWidth + 2) {
        $problems.Add('the window is wider than the scaled design (possible double scaling)')
    }
    if ($form.ClientSize.Height -gt $designHeight + 2) {
        $problems.Add('the window is taller than the scaled design (possible double scaling)')
    }
    if ($form.ClientSize.Width -lt [int]($designWidth * 0.9)) {
        $problems.Add('the window is too narrow (client ' + $form.ClientSize.Width + ', expected about ' + $designWidth + ')')
    }
    if ($form.ClientSize.Height -lt 420) { $problems.Add('the window is too short (client ' + $form.ClientSize.Height + ')') }
    foreach ($name in @('SourceBox', 'BrowseSource', 'GameBox', 'BrowseGame', 'FindGameBtn', 'InstallBtn',
            'RemoveBtn', 'LaunchCheck', 'LogBox', 'StatusLabel', 'Progress', 'StopBtn')) {
        $control = $ui[$name]
        if (-not $control) { continue }
        if ($control.Left -lt 0 -or $control.Top -lt 0 -or
            $control.Right -gt $form.ClientSize.Width + 1 -or $control.Bottom -gt $form.ClientSize.Height + 1) {
            $problems.Add($name + ' is outside the window')
        }
    }
    foreach ($pair in @(@('SourceBox', 'BrowseSource'), @('GameBox', 'BrowseGame'), @('GameBox', 'FindGameBtn'),
            @('BrowseGame', 'FindGameBtn'), @('InstallBtn', 'RemoveBtn'), @('RemoveBtn', 'LaunchCheck'),
            @('StatusLabel', 'Progress'), @('StatusLabel', 'StopBtn'), @('Progress', 'StopBtn'))) {
        $leftControl = $ui[$pair[0]]
        $rightControl = $ui[$pair[1]]
        if (-not $leftControl -or -not $rightControl) { continue }
        $leftRect = New-Object System.Drawing.Rectangle -ArgumentList $leftControl.Left, $leftControl.Top, $leftControl.Width, $leftControl.Height
        $rightRect = New-Object System.Drawing.Rectangle -ArgumentList $rightControl.Left, $rightControl.Top, $rightControl.Width, $rightControl.Height
        if ($leftRect.IntersectsWith($rightRect)) { $problems.Add($pair[0] + ' overlaps ' + $pair[1]) }
    }
    if ($ui.LogBox.Height -lt 100) { $problems.Add('the log area is too short') }
    $clientText = ($form.ClientSize.Width.ToString() + 'x' + $form.ClientSize.Height.ToString())
    $form.Close()
    $form.Dispose()
    if ($problems.Count -gt 0) {
        Write-Host ('GUI self-test FAILED: ' + ($problems -join '; '))
        exit 1
    }
    Write-Host ('GUI self-test OK (' + $count + ' controls, client ' + $clientText + ', dpi ' + $dpi + ', screen ' + $work.Width + 'x' + $work.Height + ').')
    exit 0
}

if ($Console) {
    $code = Invoke-ZgwConsoleMode
    exit $code
}

# The window needs an STA thread. The .cmd launcher uses -STA; this is a safety
# net for people who start the .ps1 directly with pwsh.
if ([System.Threading.Thread]::CurrentThread.ApartmentState -ne [System.Threading.ApartmentState]::STA) {
    $windowsPowerShell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    if (Test-Path -LiteralPath $windowsPowerShell) {
        $arguments = @('-NoProfile', '-STA', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $PSCommandPath + '"'))
        Start-Process -FilePath $windowsPowerShell -ArgumentList $arguments
        exit 0
    }
}

Enable-ZgwDpiAwareness
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$script:ui = @{}
$settings = Get-ZgwSettings
$initialSource = $Source
if (-not $initialSource -and $settings.Source) { $initialSource = $settings.Source }
if (-not $initialSource) {
    try { $initialSource = Get-ZgwTkmmMergeOutput } catch { $initialSource = '' }
}
if (-not $initialSource) { $initialSource = '' }
$initialGame = $Game
if (-not $initialGame -and $settings.Game) { $initialGame = $settings.Game }
if (-not $initialGame) { $initialGame = '' }

try {
    $form = New-ZgwMainForm -Ui $script:ui -Source $initialSource -Game $initialGame -LaunchGame ([bool]$settings.LaunchGame) -CorePath (Join-Path $here 'ZGW-Core.ps1') -ScriptRoot $here
    [void][System.Windows.Forms.Application]::Run($form)
} catch {
    try {
        Show-ZgwMessage -Text $_.Exception.Message -Title 'ZGW - error' -Icon 'Error' | Out-Null
    } catch {
        Write-Host $_.Exception.Message
    }
    exit 1
}
