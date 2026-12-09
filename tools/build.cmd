@echo off
rem tools\build.cmd <preset> [targets...]
setlocal
call "%~dp0env.cmd" || exit /b 1
cd /d "%~dp0.."
cmake --preset %1 || exit /b 1
if "%~2"=="" (cmake --build --preset %1) else (cmake --build --preset %1 --target %2 %3 %4 %5 %6 %7 %8 %9)
