@echo off
rem Runs setup.ps1 once. Open that file to see exactly what it does.
if not exist "%~dp0setup.ps1" (
  echo Unzip the whole folder first, then double-click this again.
  pause
  exit /b 1
)
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1"
pause
