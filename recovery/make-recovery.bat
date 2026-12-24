@echo off
rem Drag the backup of your clock's recovery partition onto this file, or double-click it.
powershell -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0make-recovery.ps1" %1
echo.
pause
