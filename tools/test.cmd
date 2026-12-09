@echo off
rem tools\test.cmd <preset> [label]
setlocal
call "%~dp0env.cmd" || exit /b 1
cd /d "%~dp0.."
if "%~2"=="" (ctest --preset %1 -LE "bench|fakehost-stress|matrix") else (ctest --preset %1 -L "^%2$")
