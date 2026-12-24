@echo off
rem Use the clock with this PC's mouse and keyboard, over its USB cable. Double-click it.
powershell -NoLogo -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0tools\control.ps1" %*
if errorlevel 1 pause
