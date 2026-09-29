@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" >nul 2>&1
if errorlevel 1 exit /b 1
cls
echo OptiScaler diagnostic collection
 echo.
echo This will collect from the installation folder:
echo   - the last 1 hour of Windows application/system crash events
 echo   - names and metadata of EXE files found under this folder
 echo   - nearby OptiScaler/game logs and configuration text files
 echo   - recent matching user-mode crash dumps and WER reports
 echo   - system, display adapter, process and dxdiag information
 echo.
for /f "delims=" %%D in ('%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -Command "[Environment]::GetFolderPath('Desktop')"') do set "DIAG_DESKTOP=%%D"
if not defined DIAG_DESKTOP set "DIAG_DESKTOP=%USERPROFILE%\Desktop"
echo Output folder: "%DIAG_DESKTOP%"
echo   OptiScaler-Diagnostics-YYYYMMDD-HHMMSS
echo   plus a ZIP with the same name
 echo.
echo Privacy: paths, Windows user name and computer name are redacted by default.
echo No files are uploaded. Complete MEMORY.DMP files are never copied.
echo Review the bundle before sharing it.
echo.
choice /C YN /N /M "Start collection now? [Y/N] "
if errorlevel 2 goto :cancelled
if not errorlevel 1 goto :cancelled
where powershell.exe >nul 2>&1
if errorlevel 1 (
 echo Windows PowerShell is required but was not found.
 pause
 popd
 exit /b 2
)
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Collect-OptiScalerDiagnostics.ps1" -InstallRoot "%~dp0" -EventHours 1 -Zip
set "EXIT_CODE=%ERRORLEVEL%"
echo.
if "%EXIT_CODE%"=="0" (echo Diagnostic collection finished.) else (echo Diagnostic collection failed with exit code %EXIT_CODE%.)
pause
popd
exit /b %EXIT_CODE%
:cancelled
echo Collection cancelled. No diagnostic files were collected.
pause
popd
exit /b 0



