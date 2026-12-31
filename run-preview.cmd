@echo off
setlocal
pushd "%~dp0" || exit /b 1
call "%~dp0run.cmd" -NoBuild -BuildRoot "%~dp0build\formats" -RamMiB 64 -Cores 4 -Ahci
set "rc=%errorlevel%"
popd
if not "%rc%"=="0" pause
exit /b %rc%
