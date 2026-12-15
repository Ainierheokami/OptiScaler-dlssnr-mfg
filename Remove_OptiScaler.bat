@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" >nul 2>&1
if errorlevel 1 goto folder_error

for /f "tokens=2 delims=:" %%A in ('chcp') do set "PREVIOUS_CODEPAGE=%%A"
set "PREVIOUS_CODEPAGE=%PREVIOUS_CODEPAGE: =%"
chcp 65001 >nul 2>&1
REM BEGIN LOCALIZED TEXT LOADER
set "OPTI_UI_SCRIPT=%~f0"
set "OS_UI_READY="
for /f "tokens=1,* delims==" %%A in ('%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -Command "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8; foreach ($line in [IO.File]::ReadAllLines($env:OPTI_UI_SCRIPT)) { if ($line.StartsWith('REM @ui ')) { $p=$line.Substring(8).Split(' '); [Console]::WriteLine('OS_UI_'+$p[0]+'='+[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($p[1]))) } }; [Console]::WriteLine('OS_UI_READY=1')"') do set "%%A=%%B"
if not defined OS_UI_READY (
    echo Failed to load installer language text. Windows PowerShell is required.
    if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
    popd
    endlocal
    exit /b 1
)
REM END LOCALIZED TEXT LOADER
set "UI_LANG=en"
set "CLEANUP_FAILED=0"

cls
:chooseLanguage
echo Select uninstaller language / %OS_UI_0001%:
echo [1] English
echo [2] %OS_UI_0002%
echo Press 1 or 2 / %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
REM Use the system executable explicitly so a game-folder file cannot shadow the choice command.
"%SystemRoot%\System32\choice.exe" /c 12 /n
if errorlevel 3 goto inputError
if not errorlevel 1 goto inputError
if errorlevel 2 goto languageChinese
goto languageEnglish

:languageEnglish
set "UI_LANG=en"
goto chooseRemoval

:languageChinese
set "UI_LANG=zh"

:chooseRemoval
cls
if "%UI_LANG%"=="zh" (
    echo %OS_UI_0006% OptiScaler%OS_UI_0007%
    echo [1] %OS_UI_0008%
    echo [2] %OS_UI_0009%
    echo [3] %OS_UI_0010%
    echo %OS_UI_0003% 1%OS_UI_0011%2 %OS_UI_0004% 3%OS_UI_0005%:
) else (
    echo Remove OptiScaler from this game folder.
    echo [1] Full cleanup: remove program files, OptiScaler.ini, logs and MFG settings
    echo [2] Remove program files but keep settings and logs
    echo [3] Cancel
    echo Press 1, 2 or 3 ^(no Enter needed^):
)
"%SystemRoot%\System32\choice.exe" /c 123 /n
if errorlevel 4 goto inputError
if not errorlevel 1 goto inputError
if errorlevel 3 goto cancelled
if errorlevel 2 (
    set "removeChoice=2"
) else (
    set "removeChoice=1"
)
if "%removeChoice%"=="3" goto cancelled

echo.
if "%UI_LANG%"=="zh" (
    echo %OS_UI_0012% OptiScaler %OS_UI_0013%
) else (
    echo Removing known OptiScaler files...
)

REM Remove proxy DLLs only when their version resource identifies OptiScaler.dll.
for %%F in (dxgi.dll winmm.dll d3d12.dll dbghelp.dll version.dll wininet.dll winhttp.dll nvapi64.dll nvngx.dll OptiScaler.dll) do call :deleteOptiScalerProxy "%%F"
call :deleteFile "OptiScaler.asi"
call :deleteFile "Remove OptiScaler.bat"

REM Package files at the game-folder root. The NVIDIA-supplied nvngx_dlssnr.dll is deliberately kept.
call :deleteFile "nvngx.dll_dlssnr.dll"
call :deleteFile "READ ME - DLSS Neural Rendering.txt"
call :deleteFile "!! EXTRACT ALL FILES TO GAME FOLDER !!"
call :deleteFile "setup_windows.bat"
call :deleteFile "Diagnose_Installer.bat"
call :deleteFile "Collect-OptiScalerDiagnostics.bat"
call :deleteFile "Collect-OptiScalerDiagnostics.ps1"
call :deleteFile "set_menu_language.ps1"
call :deleteFile "setup_linux.sh"

REM Remove bundles made by Collect-OptiScalerDiagnostics.bat. Only the exact generated prefix is targeted.
call :removeGeneratedDiagnostics

REM Runtime files shipped in the release package.
call :deleteFile "OptiScaler\amd_fidelityfx_framegeneration_dx12.dll"
call :deleteFile "OptiScaler\amd_fidelityfx_loader_dx12.dll"
call :deleteFile "OptiScaler\amd_fidelityfx_upscaler_dx12.dll"
call :deleteFile "OptiScaler\amd_fidelityfx_vk.dll"
call :deleteFile "OptiScaler\libxell.dll"
call :deleteFile "OptiScaler\libxess_dx11.dll"
call :deleteFile "OptiScaler\libxess_fg.dll"
call :deleteFile "OptiScaler\libxess.dll"
call :deleteFile "OptiScaler\nvngx_dlss.dll"
call :deleteFile "OptiScaler\nvngx_dlssd.dll"
call :deleteFile "OptiScaler\nvngx_dlssg.dll"
call :deleteFile "OptiScaler\D3D12_OptiScaler\D3D12Core.dll"
call :deleteFile "OptiScaler\streamline\nvngx_dlssg.dll"
call :deleteFile "OptiScaler\streamline\sl.common.dll"
call :deleteFile "OptiScaler\streamline\sl.deepdvc.dll"
call :deleteFile "OptiScaler\streamline\sl.dlss_g.dll"
call :deleteFile "OptiScaler\streamline\sl.interposer.dll"
call :deleteFile "OptiScaler\streamline\sl.pcl.dll"
call :deleteFile "OptiScaler\streamline\sl.reflex.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\backend\sm86_backend.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\kernels\fg_kernels.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\rr\nvngx_dlssd.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\rr\rr_kernels.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\runtime\nvngx_dlssg.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\sr\nvngx_dlss.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\sr\sr_kernels.dll"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86\xefg\xefg_kernels.dll"
call :deleteFile "OptiScaler\plugins\MFGUnlocker.asi"
call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86.manifest"
call :deleteFile "OptiScaler\dlssg_sm86\THIRD_PARTY_NOTICES.txt"
call :deleteFile "OptiScaler\Licenses\FidelityFX_v1_LICENSE.md"
call :deleteFile "OptiScaler\plugins\OptiPatcher.asi"

REM License/readme/config files owned by this package.
call :deleteFile "Licenses\DirectX_LICENSE.txt"
call :deleteFile "Licenses\FidelityFX_v2_LICENSE.md"
call :deleteFile "Licenses\RenoDX_ATTRIBUTION.txt"
call :deleteFile "Licenses\XeSS_LICENSE.txt"
call :deleteFile "docs\DEFERRED-NR-DLSS.md"
call :deleteFile "docs\ISSUE-REVIEW-2026-09-10.md"
call :deleteFile "docs\NR-COMPATIBILITY.md"
call :deleteFile "docs\PADDED-PRESR.md"
call :deleteFile "docs\RELEASE-v0.7.7.md"
call :deleteFile "docs\RESIDUAL-ACROSS-RR.md"
call :deleteFile "docs\RESIDUAL-FG-PROTOTYPE.md"
call :deleteFile "docs\RTX40-MFG.md"

if "%removeChoice%"=="1" (
    call :deleteFile "OptiScaler.ini"
    call :deleteFile "OptiScaler.log"
    call :deleteFile "dlssg_sm86.ini"
    call :deleteFile "OptiScaler\dlssg_sm86.ini"
    call :deleteFile "OptiScaler\dlssg_sm86\dlssg_sm86.ini"
) else (
    if "%UI_LANG%"=="zh" (
        echo %OS_UI_0014% OptiScaler.ini%OS_UI_0015%
    ) else (
        echo Kept OptiScaler.ini, logs and MFG settings as requested.
    )
)

REM Remove only empty package directories. Unknown files, plugins, and user-supplied models are preserved.
call :removeIfEmpty "OptiScaler\D3D12_OptiScaler"
call :removeIfEmpty "OptiScaler\streamline"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86\runtime"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86\kernels"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86\rr"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86\backend"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86\xefg"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86\sr"
call :removeIfEmpty "OptiScaler\dlssg_sm86\dlssg_sm86"
call :removeIfEmpty "OptiScaler\dlssg_sm86"
call :removeIfEmpty "OptiScaler\Licenses"
call :removeIfEmpty "OptiScaler\plugins"
call :removeIfEmpty "OptiScaler"
call :removeIfEmpty "Licenses"
call :removeIfEmpty "docs"

echo.
if "%CLEANUP_FAILED%"=="1" (
    if "%UI_LANG%"=="zh" (
        echo %OS_UI_0016%
        echo %OS_UI_0017%
        echo %OS_UI_0018%
    ) else (
        echo Some files could not be removed, possibly because the game is running or access was denied.
        echo Close the game and rerun this uninstaller. It has been kept for retry.
    )
    call :pauseForKey
    goto finish
)

if "%UI_LANG%"=="zh" (
    echo OptiScaler %OS_UI_0019%
    echo %OS_UI_0020% nvngx_dlssnr.dll %OS_UI_0021%/%OS_UI_0022%
    echo %OS_UI_0023%
    echo %OS_UI_0024% Remove_OptiScaler.bat%OS_UI_0007%
) else (
    echo OptiScaler cleanup completed.
    echo Your nvngx_dlssnr.dll and unrecognized user files/plugins were preserved.
    echo This uninstaller is kept for future use; delete Remove_OptiScaler.bat manually if no longer needed.
)
call :pauseForKey
goto finish

:deleteOptiScalerProxy
if not exist "%~1" exit /b 0
set "OPTI_UNINSTALL_CANDIDATE=%~1"
set "proxyIsOptiScaler="
for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command "$f=Get-Item -LiteralPath $env:OPTI_UNINSTALL_CANDIDATE -ErrorAction SilentlyContinue; if ($f -and $f.VersionInfo.OriginalFilename -ieq 'OptiScaler.dll') { 'YES' }"`) do set "proxyIsOptiScaler=%%P"
if /i not "%proxyIsOptiScaler%"=="YES" exit /b 0
call :deleteFile "%~1"
exit /b 0

:deleteFile
if not exist "%~1" exit /b 0
del /f /q "%~1" >nul 2>&1
if exist "%~1" (
    set "CLEANUP_FAILED=1"
    if "%UI_LANG%"=="zh" (echo [%OS_UI_0025%] %~1) else echo [not removed] %~1
) else (
    if "%UI_LANG%"=="zh" (echo [%OS_UI_0026%] %~1) else echo [removed] %~1
)
exit /b 0

:removeIfEmpty
if not exist "%~1" exit /b 0
rd "%~1" >nul 2>&1
if exist "%~1" (
    if "%UI_LANG%"=="zh" (echo [%OS_UI_0027%] %~1) else echo [kept non-empty folder] %~1
)
exit /b 0

:cancelled
if "%UI_LANG%"=="zh" (echo %OS_UI_0028%) else echo Cancelled. No files were removed.
call :pauseForKey
goto finish

:folder_error
echo Could not open the folder containing this uninstaller.
echo Press any key to exit...
pause >nul
exit /b 1

:pauseForKey
if "%UI_LANG%"=="zh" (
    echo %OS_UI_0029%
) else (
    echo Press any key to continue...
)
pause >nul
exit /b 0

:inputError
echo Input failed or was cancelled. No option was selected.
if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
popd
endlocal
exit /b 1

:finish
if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
popd
endlocal
exit /b 0

REM BEGIN LOCALIZED TEXT DATA
REM @ui 0001 6YCJ5oup5Y246L2956iL5bqP6K+t6KiA
REM @ui 0002 566A5L2T5Lit5paH
REM @ui 0003 5oyJ
REM @ui 0004 5oiW
REM @ui 0005 77yI5peg6ZyA5Zue6L2m77yJ
REM @ui 0006 5Y2z5bCG5Y246L29
REM @ui 0007 44CC
REM @ui 0008 5a6M5YWo5riF55CG77ya56iL5bqP5paH5Lu244CB6YWN572u44CB5pel5b+X5ZKM5aSa5bin6K6+572u
REM @ui 0009 5Y246L2956iL5bqP5paH5Lu277yM5L+d55WZ6YWN572u5ZKM5pel5b+X
REM @ui 0010 5Y+W5raI
REM @ui 0011 44CB
REM @ui 0012 5q2j5Zyo5riF55CG
REM @ui 0013 5paH5Lu24oCm4oCm
REM @ui 0014 5bey5oyJ6YCJ5oup5L+d55WZ
REM @ui 0015 44CB5pel5b+X5ZKM5aSa5bin55Sf5oiQ6YWN572u44CC
REM @ui 0016 6YOo5YiG5paH5Lu25peg5rOV5Yig6Zmk77yM5Y+v6IO95q2j5Zyo6KKr5ri45oiP5Y2g55So5oiW5p2D6ZmQ5LiN6Laz44CC
REM @ui 0017 5YWz6Zet5ri45oiP5ZCO5Y+v5YaN5qyh6L+Q6KGM5Y246L2956iL5bqP44CC
REM @ui 0018 5Y246L2956iL5bqP5bey5L+d55WZ77yM5pa55L6/6YeN6K+V44CC
REM @ui 0019 5paH5Lu25riF55CG5a6M5oiQ44CC
REM @ui 0020 5rOo5oSP77ya6Ieq5aSH55qE
REM @ui 0021 5ZKM5pyq6K+G5Yir55qE55So5oi35paH5Lu2
REM @ui 0022 5o+S5Lu25Z2H5bey5L+d55WZ44CC
REM @ui 0023 5Y246L2956iL5bqP5Lya5L+d55WZ77yM5pa55L6/5YaN5qyh6L+Q6KGM44CC
REM @ui 0024 5aaC5LiN6ZyA6KaB77yM5Y+v5omL5Yqo5Yig6Zmk
REM @ui 0025 5pyq5Yig6Zmk
REM @ui 0026 5bey5Yig6Zmk
REM @ui 0027 5L+d55WZ6Z2e56m655uu5b2V
REM @ui 0028 5bey5Y+W5raI77yM5pyq5Yig6Zmk5Lu75L2V5paH5Lu244CC
REM @ui 0029 5oyJ5Lu75oSP6ZSu57un57ut4oCm4oCm

:removeGeneratedDiagnostics
for /d %%D in ("OptiScaler-Diagnostics-*") do call :deleteDiagnosticPath "%%~fD"
for %%F in ("OptiScaler-Diagnostics-*.zip") do call :deleteDiagnosticPath "%%~fF"
exit /b 0

:deleteDiagnosticPath
if not exist "%~1" exit /b 0
if exist "%~1\NUL" (
    rd /s /q "%~1" >nul 2>&1
) else (
    del /f /q "%~1" >nul 2>&1
)
if exist "%~1" (
    set "CLEANUP_FAILED=1"
    if "%UI_LANG%"=="zh" (echo [%OS_UI_0025%] %~1) else echo [not removed] %~1
) else (
    if "%UI_LANG%"=="zh" (echo [%OS_UI_0026%] %~1) else echo [removed] %~1
)
exit /b 0
