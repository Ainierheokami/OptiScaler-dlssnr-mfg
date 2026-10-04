@echo off
setlocal
cd /d "%~dp0"
where pwsh.exe >nul 2>nul
if %errorlevel%==0 (
  pwsh.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0pull-and-build.ps1" %*
) else (
  powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0pull-and-build.ps1" %*
)
set "exitCode=%errorlevel%"
echo.
if not "%exitCode%"=="0" echo Build failed with exit code %exitCode%.
pause
exit /b %exitCode%
