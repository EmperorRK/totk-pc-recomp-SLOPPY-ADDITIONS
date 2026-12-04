@echo off
rem Opens the ZGW for TotK Recomp window.
setlocal
set "ZGW_GUI_HIDE_CONSOLE=1"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS%" set "PS=powershell.exe"
"%PS%" -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0ZGW-GUI.ps1" %*
endlocal
