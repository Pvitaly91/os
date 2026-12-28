@echo off
setlocal
rem Use inbox Windows PowerShell modules even when called from PowerShell 7.
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0tools\vm.ps1" %*
if errorlevel 1 (
  echo Launch failed. See the error above.
  exit /b 1
)
