@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" >nul 2>&1
if errorlevel 1 goto folder_error

for /f "tokens=2 delims=:" %%A in ('chcp') do set "PREVIOUS_CODEPAGE=%%A"
set "PREVIOUS_CODEPAGE=%PREVIOUS_CODEPAGE: =%"
chcp 65001 >nul 2>&1
set "UI_LANG=en"
set "CLEANUP_FAILED=0"

cls
:chooseLanguage
echo Select uninstaller language / 选择卸载程序语言:
echo [1] English
echo [2] 简体中文
echo Press 1 or 2 / 按 1 或 2（无需回车）:
REM Use the system executable explicitly so a game-folder file cannot shadow the choice command.
"%SystemRoot%\System32\choice.exe" /c 12 /n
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
    echo 即将卸载 OptiScaler。
    echo [1] 完全清理：程序文件、配置、日志和多帧设置
    echo [2] 卸载程序文件，保留配置和日志
    echo [3] 取消
    echo 按 1、2 或 3（无需回车）:
) else (
    echo Remove OptiScaler from this game folder.
    echo [1] Full cleanup: remove program files, OptiScaler.ini, logs and MFG settings
    echo [2] Remove program files but keep settings and logs
    echo [3] Cancel
    echo Press 1, 2 or 3 ^(no Enter needed^):
)
"%SystemRoot%\System32\choice.exe" /c 123 /n
if errorlevel 3 goto cancelled
if errorlevel 2 (
    set "removeChoice=2"
) else (
    set "removeChoice=1"
)
if "%removeChoice%"=="3" goto cancelled

echo.
if "%UI_LANG%"=="zh" (
    echo 正在清理 OptiScaler 文件……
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
call :deleteFile "set_menu_language.ps1"
call :deleteFile "setup_linux.sh"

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
        echo 已按选择保留 OptiScaler.ini、日志和多帧生成配置。
    ) else (
        echo Kept OptiScaler.ini, logs and MFG settings as requested.
    )
)

REM Remove only empty package directories. Unknown files, plugins, and user-supplied models are preserved.
call :removeIfEmpty "OptiScaler\D3D12_OptiScaler"
call :removeIfEmpty "OptiScaler\streamline"
call :removeIfEmpty "OptiScaler\dlssg_sm86"
call :removeIfEmpty "OptiScaler\Licenses"
call :removeIfEmpty "OptiScaler\plugins"
call :removeIfEmpty "OptiScaler"
call :removeIfEmpty "Licenses"
call :removeIfEmpty "docs"

echo.
if "%CLEANUP_FAILED%"=="1" (
    if "%UI_LANG%"=="zh" (
        echo 部分文件无法删除，可能正在被游戏占用或权限不足。
        echo 关闭游戏后可再次运行卸载程序。
        echo 卸载程序已保留，方便重试。
    ) else (
        echo Some files could not be removed, possibly because the game is running or access was denied.
        echo Close the game and rerun this uninstaller. It has been kept for retry.
    )
    call :pauseForKey
    goto finish
)

if "%UI_LANG%"=="zh" (
    echo OptiScaler 文件清理完成。
    echo 注意：自备的 nvngx_dlssnr.dll 和未识别的用户文件/插件均已保留。
    echo 卸载程序会保留，方便再次运行。
    echo 如不需要，可手动删除 Remove_OptiScaler.bat。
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
    if "%UI_LANG%"=="zh" (echo [未删除] %~1) else echo [not removed] %~1
) else (
    if "%UI_LANG%"=="zh" (echo [已删除] %~1) else echo [removed] %~1
)
exit /b 0

:removeIfEmpty
if not exist "%~1" exit /b 0
rd "%~1" >nul 2>&1
if exist "%~1" (
    if "%UI_LANG%"=="zh" (echo [保留非空目录] %~1) else echo [kept non-empty folder] %~1
)
exit /b 0

:cancelled
if "%UI_LANG%"=="zh" (echo 已取消，未删除任何文件。) else echo Cancelled. No files were removed.
call :pauseForKey
goto finish

:folder_error
echo Could not open the folder containing this uninstaller.
echo Press any key to exit...
pause >nul
exit /b 1

:pauseForKey
if "%UI_LANG%"=="zh" (
    echo 按任意键继续……
) else (
    echo Press any key to continue...
)
pause >nul
exit /b 0

:finish
if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
popd
endlocal
exit /b 0
