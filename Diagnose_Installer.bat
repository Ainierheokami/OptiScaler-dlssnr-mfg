@echo off
setlocal EnableExtensions DisableDelayedExpansion
echo OptiScaler installer menu diagnostic - ascii-menu-20260916
echo This only tests the first language menu. It does not install or remove files.
echo If an error appears, please copy the command trace shown below.
echo.
call "%~dp0setup_windows.bat" /diagnose
echo.
echo Diagnostic finished. Please capture this window if the menu failed.
pause
endlocal
