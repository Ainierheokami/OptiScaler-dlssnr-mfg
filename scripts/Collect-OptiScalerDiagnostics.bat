@echo off
setlocal EnableExtensions DisableDelayedExpansion

rem ======================= User settings =======================
rem Change only this path when switching games.
rem The collector automatically checks <GAME_ROOT>\OptiScaler.log.
set "GAME_ROOT=H:\game\Wuthering Waves\Wuthering Waves Game\Client\Binaries\Win64"
set "EVENT_HOURS=72"
rem ==============================================================

set "SCRIPT_PATH=%~dp0Collect-OptiScalerDiagnostics.ps1"

if not defined GAME_ROOT (
    echo GAME_ROOT is empty. Edit this file and set the game folder.
    pause
    exit /b 2
)

if not exist "%GAME_ROOT%\." (
    echo Game folder not found:
    echo "%GAME_ROOT%"
    pause
    exit /b 2
)

if not exist "%SCRIPT_PATH%" (
    echo Collector script not found:
    echo "%SCRIPT_PATH%"
    pause
    exit /b 2
)

echo Collecting OptiScaler diagnostics...
echo Game root: "%GAME_ROOT%"
echo Log path:  "%GAME_ROOT%\OptiScaler.log" (auto-detected)
echo.

powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_PATH%" -GameRoot "%GAME_ROOT%" -EventHours %EVENT_HOURS% -IncludeDumpInventory -Zip
set "EXIT_CODE=%ERRORLEVEL%"

echo.
if not "%EXIT_CODE%"=="0" (
    echo Diagnostic collection failed with exit code %EXIT_CODE%.
) else (
    echo Diagnostic collection finished.
)
pause
exit /b %EXIT_CODE%
