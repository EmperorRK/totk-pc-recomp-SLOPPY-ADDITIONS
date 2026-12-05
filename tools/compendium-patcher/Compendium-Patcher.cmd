@echo off
setlocal
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Compendium-Patcher.ps1" %*
exit /b %ERRORLEVEL%
