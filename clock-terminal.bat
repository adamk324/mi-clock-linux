@echo off
rem Opens a command line on the clock, over its USB cable. Double-click it.
powershell -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\terminal.ps1" %*
echo.
pause
