@echo off
setlocal
pushd "%~dp0" || exit /b 1
if exist "%~dp0..\OS-Formats\.tools\qemu\qemu-system-i386.exe" set "PATH=%~dp0..\OS-Formats\.tools\qemu;%PATH%"
call "%~dp0run.cmd" -NoBuild -BuildRoot "%~dp0build\uifx" -RamMiB 64 -Cores 4 -Ahci
set "rc=%errorlevel%"
popd
if not "%rc%"=="0" pause
exit /b %rc%
