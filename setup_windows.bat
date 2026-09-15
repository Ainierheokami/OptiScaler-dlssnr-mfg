REM Setup OptiScaler for your game
@echo off
setlocal EnableExtensions EnableDelayedExpansion
pushd "%~dp0" >nul 2>&1
if errorlevel 1 (
    echo Failed to open the folder containing this installer.
    pause
    exit /b 1
)
for /f "tokens=2 delims=:" %%A in ('chcp') do set "PREVIOUS_CODEPAGE=%%A"
set "PREVIOUS_CODEPAGE=!PREVIOUS_CODEPAGE: =!"
chcp 65001 >nul 2>&1
cls
echo  ::::::::  :::::::::  ::::::::::: :::::::::::  ::::::::   ::::::::      :::     :::        :::::::::: :::::::::  
echo :+:    :+: :+:    :+:     :+:         :+:     :+:    :+: :+:    :+:   :+: :+:   :+:        :+:        :+:    :+: 
echo +:+    +:+ +:+    +:+     +:+         +:+     +:+        +:+         +:+   +:+  +:+        +:+        +:+    +:+ 
echo +#+    +:+ +#++:++#+      +#+         +#+     +#++:++#++ +#+        +#++:++#++: +#+        +#++:++#   +#++:++#:  
echo +#+    +#+ +#+            +#+         +#+            +#+ +#+        +#+     +#+ +#+        +#+        +#+    +#+ 
echo #+#    #+# #+#            #+#         #+#     #+#    #+# #+#    #+# #+#     #+# #+#        #+#        #+#    #+# 
echo  ########  ###            ###     ###########  ########   ########  ###     ### ########## ########## ###    ### 
echo.
echo Coping is strong with this one...
echo v3.0-pre1
echo.

:selectInstallerLanguage
echo Select installer language / 选择安装程序语言:
echo [1] English
echo [2] 简体中文
set /p "installerLanguageChoice=Enter 1 or 2 / 输入 1 或 2: "
if "%installerLanguageChoice%"=="1" (
    set "INSTALL_LANG=en"
) else if "%installerLanguageChoice%"=="2" (
    set "INSTALL_LANG=zh"
) else (
    echo Invalid choice / 选择无效，请输入 1 或 2。
    echo.
    goto selectInstallerLanguage
)
echo.

setlocal DisableDelayedExpansion
del "!! README_EXTRACT ALL FILES TO GAME FOLDER !!.txt" 2>nul
endlocal
set "configFile=OptiScaler.ini"

if exist OptiScaler.sln (
    if /i "!INSTALL_LANG!"=="zh" (
        echo 检测到 OptiScaler.sln 或 .git 文件^^!
        echo 这看起来是源代码目录，请从 GitHub Releases 下载已编译的安装包。
    ) else (
        echo Detected OptiScaler.sln or .git files^^!
        echo This looks like the source tree. Please download a compiled package from GitHub Releases.
    )
    echo.
    goto end
)

if not exist OptiScaler.dll (
    if /i "!INSTALL_LANG!"=="zh" (
        echo 未找到 OptiScaler.dll。请确认已将完整安装包解压到游戏目录。
        echo 如果文件确实存在，请检查文件夹权限；也可以手动将其重命名为 dxgi.dll 或 winmm.dll。
    ) else (
        echo OptiScaler.dll was not found. Extract the complete package into the game folder.
        echo If the file exists, check folder permissions or manually rename it to dxgi.dll or winmm.dll.
    )
    echo.
    goto end
)

:selectAppLanguage
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo 选择安装后游戏内菜单语言:
    echo [1] English
    echo [2] 简体中文
    set /p "appLanguageChoice=输入 1 或 2: "
) else (
    echo Choose the in-game menu language after installation:
    echo [1] English
    echo [2] Simplified Chinese
    set /p "appLanguageChoice=Enter 1 or 2: "
)
if "!appLanguageChoice!"=="1" (
    set "OPTI_MENU_LANGUAGE=0"
) else if "!appLanguageChoice!"=="2" (
    set "OPTI_MENU_LANGUAGE=1"
) else (
    if /i "!INSTALL_LANG!"=="zh" (echo 选择无效，请输入 1 或 2。) else echo Invalid choice. Enter 1 or 2.
    set "appLanguageChoice="
    goto selectAppLanguage
)

REM Check if old pre-0.9 additional files exist, along with an existing Opti installation
set "OLD_FILES_FOUND=0"
set "OPTI_DLL_LIST="
if exist OptiScaler.asi set "OLD_FILES_FOUND=1"
if exist "Remove OptiScaler.bat" set "OLD_FILES_FOUND=1"

for %%F in (dxgi.dll winmm.dll d3d12.dll dbghelp.dll version.dll wininet.dll winhttp.dll nvapi64.dll nvngx.dll) do (
    if exist "%%F" (
        set "origname="
        for /f "tokens=*" %%P in ('powershell -NoProfile -Command "(Get-Item '%%F').VersionInfo.OriginalFilename"') do (
            set "origname=%%P"
        )
        if /i "!origname!"=="OptiScaler.dll" (
            set "OLD_FILES_FOUND=1"
            set "OPTI_DLL_LIST=!OPTI_DLL_LIST! %%F"
        )
    )
)

if "!OLD_FILES_FOUND!"=="1" (
    if /i "!INSTALL_LANG!"=="zh" (echo 检测到旧版 OptiScaler 文件：) else echo Possible old OptiScaler files were detected:
    if exist OptiScaler.asi echo   - OptiScaler.asi
    if exist "Remove OptiScaler.bat" echo   - Remove OptiScaler.bat
    for %%F in (!OPTI_DLL_LIST!) do echo   - %%F ^(original filename: OptiScaler.dll^)
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo 删除这些旧版文件可避免冲突；未确认属于 OptiScaler 的 NVIDIA 文件会保留。
        echo 是否删除上面列出的旧版文件？
        echo [1] 是
        echo [2] 否
        set /p "USER_CHOICE=输入 1 或 2: "
    ) else (
        echo These files may conflict with this version. NVIDIA files not identified as OptiScaler are kept.
        echo Delete the listed old OptiScaler files?
        echo [1] Yes
        echo [2] No
        set /p "USER_CHOICE=Enter 1 or 2: "
    )
    echo.
    if /i "!USER_CHOICE!"=="1" (
        if exist OptiScaler.asi (
            del OptiScaler.asi
            echo Deleted OptiScaler.asi
        )
		if exist "Remove OptiScaler.bat" (
            del "Remove OptiScaler.bat"
            echo Deleted Remove OptiScaler.bat
        )
        for %%F in (!OPTI_DLL_LIST!) do (
            del "%%F"
            echo Deleted %%F
        )
        echo Done^^!
    ) else (
        if /i "!INSTALL_LANG!"=="zh" (echo 已跳过旧版文件清理。) else echo Skipping old-file cleanup.
    )
    echo.
)

REM Set paths based on current directory

set "optiScalerFile=.\OptiScaler.dll"
set setupSuccess=false

REM Check if the Engine folder exists
if exist ".\Engine" (
    if /i "!INSTALL_LANG!"=="zh" (
        echo 检测到 Engine 文件夹。如果这是虚幻引擎游戏，请解压到游戏目录下的 #CODENAME#\Binaries\Win64。
        echo 不要解压到 Engine 文件夹本身。示例：游戏名\Binaries\Win64。
        echo 是否仍在当前文件夹继续安装？
        echo [1] 是
        echo [2] 否
        set /p "continueChoice=输入 1 或 2: "
    ) else (
        echo Found an Engine folder. For Unreal Engine games, extract to #CODENAME#\Binaries\Win64, not Engine.
        echo Continue installation in this folder?
        echo [1] Yes
        echo [2] No
        set /p "continueChoice=Enter 1 or 2: "
    )
	echo.
    set continueChoice=!continueChoice: =!

    if "!continueChoice!"=="1" (
        goto selectFilename
    )

    goto end
)

REM Prompt user to select a filename for OptiScaler
:selectFilename
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo 选择 OptiScaler 的代理文件名（默认 dxgi.dll，兼容性较好）：
    echo Vulkan 通常选择 winmm.dll；XGP / Microsoft Store 可尝试 winmm.dll 或 version.dll。
) else (
    echo Choose a proxy filename for OptiScaler ^(default: dxgi.dll, most compatible^):
    echo For Vulkan, use winmm.dll. For XGP / Microsoft Store, try winmm.dll or version.dll.
)
echo.
echo  [1] dxgi.dll
echo  [2] winmm.dll
echo  [3] version.dll
echo  [4] dbghelp.dll
echo  [5] d3d12.dll
echo  [6] wininet.dll
echo  [7] winhttp.dll
echo  [8] OptiScaler.asi
echo.
if /i "!INSTALL_LANG!"=="zh" (
    set /p "filenameChoice=输入 1-8（直接回车使用默认项）: "
) else (
    set /p "filenameChoice=Enter 1-8 (or press Enter for default): "
)

if "%filenameChoice%"=="" (
    set selectedFilename="dxgi.dll"
) else if "%filenameChoice%"=="1" (
    set selectedFilename="dxgi.dll"
) else if "%filenameChoice%"=="2" (
    set selectedFilename="winmm.dll"
) else if "%filenameChoice%"=="3" (
    set selectedFilename="version.dll"
) else if "%filenameChoice%"=="4" (
    set selectedFilename="dbghelp.dll"
) else if "%filenameChoice%"=="5" (
    set selectedFilename="d3d12.dll"
) else if "%filenameChoice%"=="6" (
    set selectedFilename="wininet.dll"
) else if "%filenameChoice%"=="7" (
    set selectedFilename="winhttp.dll"
) else if "%filenameChoice%"=="8" (
    set selectedFilename="OptiScaler.asi"
) else (
    if /i "!INSTALL_LANG!"=="zh" (echo 选择无效，请输入 1-8。) else echo Invalid choice. Please select a valid option.
    echo.
    goto selectFilename
)

if exist %selectedFilename% (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo 警告：当前目录已存在 %selectedFilename%。
        echo 覆盖该文件？
        echo [1] 是
        echo [2] 否
        set /p "overwriteChoice=输入 1 或 2: "
    ) else (
        echo WARNING: %selectedFilename% already exists in this folder.
        echo Overwrite it?
        echo [1] Yes
        echo [2] No
        set /p "overwriteChoice=Enter 1 or 2: "
    )
    set overwriteChoice=!overwriteChoice: =!
    
    echo.
    if "!overwriteChoice!"=="1" (
        goto checkWine
    )

    goto selectFilename
)

REM Wine doesn't support powershell
:checkWine
if /i %selectedFilename%=="d3d12.dll" (
    if /i "!INSTALL_LANG!"=="zh" (
        echo 警告：此代理在部分游戏中可能与 Streamline 冲突，导致 Cyberpunk 的光线重建选项变灰。
        echo 若遇到问题，请尝试 dxgi.dll 等代理，并先备份 ReShade 或其他加载器。
        echo 详情请参阅 INSTALL-DLSSNR.md。
    ) else (
        echo WARNING: This proxy may conflict with Streamline in some games and grey out
        echo Cyberpunk's Ray Reconstruction option. Try dxgi.dll if that happens and back up other loaders.
        echo See INSTALL-DLSSNR.md for details.
    )
)
reg query HKEY_CURRENT_USER\Software\Wine\DllOverrides >nul 2>&1
if %errorlevel%==0 (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo 检测到 Wine，跳过伪装检查。
        echo 如需关闭伪装，可在 OptiScaler.ini 中设置 Dxgi=false。
    ) else (
        echo Wine detected; skipping spoofing checks.
        echo To disable spoofing later, set Dxgi=false in OptiScaler.ini.
    )
    echo.
    pause
    goto completeSetup
) 

if exist %windir%\system32\nvapi64.dll (
    if /i "!INSTALL_LANG!"=="zh" (echo 检测到 NVIDIA 驱动文件。) else echo NVIDIA driver files detected.
    set isNvidia=true
) else (
    set isNvidia=false
)

REM Query user for GPU type
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo 你使用的是哪种显卡？
    echo [1] AMD / Intel
    echo [2] NVIDIA
) else (
    echo Which GPU are you using?
    echo [1] AMD / Intel
    echo [2] NVIDIA
)
echo.

:gpuPrompt
if /i "!INSTALL_LANG!"=="zh" (
    if "%isNvidia%"=="true" (set /p "gpuChoice=输入 1 或 2（检测到 NVIDIA）: ") else set /p "gpuChoice=输入 1 或 2（检测到 AMD / Intel）: "
) else (
    if "%isNvidia%"=="true" (set /p "gpuChoice=Enter 1 or 2 (NVIDIA detected): ") else set /p "gpuChoice=Enter 1 or 2 (AMD/Intel detected): "
)

if "%gpuChoice%"=="1" goto gpuValid
if "%gpuChoice%"=="2" goto gpuValid
if /i "!INSTALL_LANG!"=="zh" (echo 输入无效，请输入 1 或 2。) else echo Invalid input. Please enter 1 or 2.
echo.
goto gpuPrompt

:gpuValid

REM Skip spoofing if Nvidia
if "%gpuChoice%"=="2" (
    goto completeSetup
)

REM Query user for DLSS
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo 是否尝试将 DLSS 输入替换为 FSR / XeSS？这会启用 NVIDIA 伪装，DLSS-FG 和 Reflex-^>Anti-Lag 2 需要此选项。
    echo 之后可在 OptiScaler.ini 中将 Dxgi 设为 false 关闭伪装。
    echo [1] 是
    echo [2] 否
    set /p "enablingSpoofing=输入 1 或 2（直接回车默认是）: "
) else (
    echo Try replacing DLSS inputs with FSR/XeSS? This enables Nvidia spoofing, required for DLSS-FG and Reflex-^>AL2.
    echo Later, set Dxgi=false in OptiScaler.ini to disable spoofing.
    echo [1] Yes
    echo [2] No
    set /p "enablingSpoofing=Enter 1 or 2 (press Enter for Yes): "
)

if "%enablingSpoofing%"=="2" (
    if not exist "%configFile%" (
        if /i "!INSTALL_LANG!"=="zh" (echo 未找到配置文件：%configFile%) else echo Config file not found: %configFile%
        pause
    )

    powershell -Command "(Get-Content '%configFile%') -replace 'Dxgi=auto', 'Dxgi=false' | Set-Content '%configFile%'"
)

REM Decide whether to run OptiPatcher
echo.
if "%gpuChoice%"=="1" (
    if /i "!INSTALL_LANG!"=="zh" (echo 检测到 AMD / Intel 显卡，正在检查 OptiPatcher 支持。) else echo AMD/Intel GPU detected - checking OptiPatcher support.
    goto checkExistingOptiPatcher
)

:checkExistingOptiPatcher
set "foundOptiPatcher="
for %%F in (OptiScaler\plugins\*OptiPatcher*.asi) do (
    set "foundOptiPatcher=%%F"
)

if defined foundOptiPatcher (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo 已找到 OptiPatcher：!foundOptiPatcher!
        echo 如果当前版本运行正常，建议保留。是否重新下载？
        echo [1] 是
        echo [2] 否
        set /p "optiRedownload=输入 1 或 2: "
    ) else (
        echo OptiPatcher found: !foundOptiPatcher!
        echo Keep it if the current version works. Download it again?
        echo [1] Yes
        echo [2] No
        set /p "optiRedownload=Enter 1 or 2: "
    )
        
    if /i "!optiRedownload!"=="1" (
        echo.
        echo Deleting !foundOptiPatcher!...
        del "!foundOptiPatcher!"
        goto checkOptiPatcher
    ) else (
        echo.
        if /i "!INSTALL_LANG!"=="zh" (echo 保留现有 OptiPatcher，跳过下载。) else echo Keeping existing OptiPatcher - skipping download.
        goto completeSetup
    )
)

REM Not installed - continue to download
goto checkOptiPatcher

:checkOptiPatcher
REM Check connectivity
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo 正在检查此游戏是否兼容 OptiPatcher……
    echo 若检查卡住，可按 Ctrl+C 跳过。
) else (
    echo Checking for OptiPatcher compatibility...
    echo Press Ctrl+C if this gets stuck to skip to setup completion.
)

ping -n 1 -w 3000 github.com >nul 2>&1
if %errorlevel% neq 0 (
    if /i "!INSTALL_LANG!"=="zh" (echo 当前离线或 GitHub 无法访问，跳过 OptiPatcher 检查。) else echo Offline or GitHub blocked. Skipping OptiPatcher check.
    goto completeSetup
)

set "OPTI_MATCH=NO"
for /f "usebackq tokens=*" %%A in (`powershell -Command "& { $rawUrl = 'https://raw.githubusercontent.com/optiscaler/OptiPatcher/main/OptiPatcher/dllmain.cpp'; try { $code = (Invoke-WebRequest -Uri $rawUrl -UseBasicParsing).Content } catch { return 'ERR' }; $supported = @(); $ueMatches = [Regex]::Matches($code, 'CHECK_UE\s*\(\s*([a-zA-Z0-9_]+)\s*\)'); foreach ($m in $ueMatches) { $base = $m.Groups[1].Value; $supported += ($base + '-win64-shipping.exe').ToLower(); $supported += ($base + '-wingdk-shipping.exe').ToLower(); }; $directMatches = [Regex]::Matches($code, 'exeName\s*==\s*[\x22\x27]([^\x22\x27]+)[\x22\x27]'); foreach ($m in $directMatches) { $supported += $m.Groups[1].Value.ToLower(); }; $localFiles = Get-ChildItem *.exe | Select-Object -ExpandProperty Name; foreach ($file in $localFiles) { if ($supported -contains $file.ToLower()) { Write-Output 'YES'; exit; } }; Write-Output 'NO'; }"`) do (
    set "OPTI_MATCH=%%A"
)

if "!OPTI_MATCH!"=="YES" (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo 此游戏支持 OptiPatcher。
        echo 它可在部分游戏中解锁 DLSS / DLSS-FG 输入，减少伪装及其性能开销。
        echo 下载 OptiPatcher.asi？
        echo [1] 是
        echo [2] 否
        set /p "downloadOptiPatcher=输入 1 或 2: "
    ) else (
        echo OptiPatcher support detected.
        echo It can unlock DLSS / DLSS-FG inputs in supported games without spoofing overhead.
        echo Download OptiPatcher.asi?
        echo [1] Yes
        echo [2] No
        set /p "downloadOptiPatcher=Enter 1 or 2: "
    )
    set downloadOptiPatcher=!downloadOptiPatcher: =!
    
    if "!downloadOptiPatcher!"=="1" (
        echo.
        if /i "!INSTALL_LANG!"=="zh" (echo 正在准备插件目录……) else echo Preparing plugins folder...
        if not exist "OptiScaler\plugins" mkdir "OptiScaler\plugins"
        
        if /i "!INSTALL_LANG!"=="zh" (
            echo 正在下载 OptiPatcher……按 Ctrl+C 可跳过。
        ) else (
            echo Downloading OptiPatcher... Press Ctrl+C to skip if it gets stuck.
        )
        echo.
        powershell -Command "Invoke-WebRequest -Uri 'https://github.com/optiscaler/OptiPatcher/releases/download/rolling/OptiPatcher.asi' -OutFile 'OptiScaler\plugins\OptiPatcher.asi'"
        if errorlevel 1 goto completeSetup
        
        if exist "OptiScaler\plugins\OptiPatcher.asi" (
            if /i "!INSTALL_LANG!"=="zh" (echo OptiPatcher.asi 下载成功。) else echo OptiPatcher.asi downloaded successfully.
            if /i "!INSTALL_LANG!"=="zh" (echo 正在 OptiScaler.ini 中启用 ASI 插件加载……) else echo Enabling ASI loading in OptiScaler.ini...
            if exist "%configFile%" (
                powershell -Command "(Get-Content '%configFile%') -replace 'LoadAsiPlugins=auto', 'LoadAsiPlugins=true' | Set-Content '%configFile%'"
                if /i "!INSTALL_LANG!"=="zh" (echo 已启用 ASI 插件加载。) else echo Successfully enabled ASI loading in OptiScaler.ini^^!
            ) else (
                if /i "!INSTALL_LANG!"=="zh" (echo 警告：未找到 OptiScaler.ini，无法启用 LoadAsiPlugins。) else echo Warning: OptiScaler.ini not found, could not enable LoadAsiPlugins.
            )
        ) else (
            if /i "!INSTALL_LANG!"=="zh" (echo OptiPatcher.asi 下载失败。) else echo Failed to download OptiPatcher.asi.
        )
     timeout /t 3
    )
)
echo.

goto completeSetup

:completeSetup
REM Rename OptiScaler file
echo.
if "!overwriteChoice!"=="1" (
    echo Removing previous %selectedFilename%...
    del /F %selectedFilename% 
)

echo Renaming OptiScaler file to %selectedFilename%...
rename "%optiScalerFile%" %selectedFilename%
if errorlevel 1 (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo 错误：无法将 OptiScaler.dll 重命名为 %selectedFilename%。请检查文件夹权限。
        echo 也可手动重命名；无需再次运行安装脚本。
    ) else (
        echo ERROR: Failed to rename OptiScaler.dll to %selectedFilename%. Check folder permissions.
        echo You can rename it manually; there is no need to run setup again.
    )
    echo.
    goto end
)

call :applyAppLanguage
goto create_uninstaller

:applyAppLanguage
if not exist "%configFile%" (
    if /i "!INSTALL_LANG!"=="zh" (
        echo 警告：未找到 OptiScaler.ini，无法设置游戏内菜单语言。
    ) else (
        echo Warning: OptiScaler.ini was not found; the in-game language was not changed.
    )
    exit /b 0
)

if not exist "%~dp0set_menu_language.ps1" (
    if /i "!INSTALL_LANG!"=="zh" (echo 警告：安装包缺少 set_menu_language.ps1。) else echo Warning: set_menu_language.ps1 is missing from this package.
    exit /b 0
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0set_menu_language.ps1" -Language !OPTI_MENU_LANGUAGE!
if errorlevel 1 (
    if /i "!INSTALL_LANG!"=="zh" (
        echo 警告：写入菜单语言失败。请在 OptiScaler.ini 的 [Menu] 中设置 Language=0（英文）或 Language=1（简体中文）。
    ) else (
        echo Warning: Could not save the in-game language. Set [Menu] Language=0 ^(English^) or 1 ^(Chinese^) in OptiScaler.ini.
    )
) else (
    if /i "!INSTALL_LANG!"=="zh" (
        if "!OPTI_MENU_LANGUAGE!"=="1" (echo 安装后的游戏内菜单语言：简体中文。) else echo 安装后的游戏内菜单语言：English。
    ) else (
        if "!OPTI_MENU_LANGUAGE!"=="1" (echo In-game menu language after installation: Simplified Chinese.) else echo In-game menu language after installation: English.
    )
)
exit /b 0

:create_uninstaller
if exist "Remove_OptiScaler.bat" (
    if /i "!INSTALL_LANG!"=="zh" (echo 卸载脚本已就绪：Remove_OptiScaler.bat) else echo Uninstaller ready: Remove_OptiScaler.bat
) else (
    if /i "!INSTALL_LANG!"=="zh" (echo 警告：安装包未包含 Remove_OptiScaler.bat。) else echo Warning: Remove_OptiScaler.bat is missing from this package.
)
goto create_uninstaller_return

:create_uninstaller_return

cls
if /i "!INSTALL_LANG!"=="zh" (echo OptiScaler 安装完成。) else echo OptiScaler setup completed successfully.
echo.
echo   ___                 
echo  (_         '        
echo  /__  /)   /  () (/  
echo          _/      /    
echo.

set setupSuccess=true

REM --- DLSS 5 Neural Rendering ---------------------------------------------------------------
REM The model ships in an NVIDIA driver package and cannot be redistributed here, so the user has
REM to supply it. Saying where it goes, and whether it is already there, heads off the single most
REM common reason for the feature to sit silently disabled.
echo.
echo  ------------------------------------------------------------------
echo   DLSS 5 Neural Rendering
echo  ------------------------------------------------------------------
echo.
if exist "nvngx_dlssnr.dll" (
    if /i "!INSTALL_LANG!"=="zh" (echo   已找到 nvngx_dlssnr.dll，可尝试启用神经渲染。) else echo   nvngx_dlssnr.dll found here. Neural Rendering can run.
) else (
    if /i "!INSTALL_LANG!"=="zh" (
        echo   当前目录未找到 nvngx_dlssnr.dll。神经渲染需要该 NVIDIA 驱动模型文件，OptiScaler 不会随包分发。
        echo   请将模型复制到此游戏目录，也就是刚才放置代理 DLL 的位置；每个游戏目录单独放置。
    ) else (
        echo   nvngx_dlssnr.dll was NOT found in this folder.
        echo   Neural Rendering needs this NVIDIA driver model, which is not distributed here.
        echo   Copy it into this game folder beside the proxy DLL. Use one copy per game.
    )
)
echo.
if /i "!INSTALL_LANG!"=="zh" (echo   注意区分下面两个名称相近的文件：) else echo   Two similarly named files matter here:
echo.
echo     nvngx.dll_dlssnr.dll   ships in this package  ^(about 13 KB^)
echo     nvngx_dlssnr.dll       you supply it          ^(about 165 MB^)
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo   正确模型的文件属性应显示 NVIDIA DLSSNR，大小约 165 MB。
    echo   不要把它误命名为 nvngx_dlssd.dll，否则会影响光线重建。
) else (
    echo   Check Properties ^> Details for "NVIDIA DLSSNR" and a size around 165 MB.
    echo   Do not rename it to nvngx_dlssd.dll; that is the Ray Reconstruction model.
)
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo   神经渲染默认关闭。可在游戏内 OptiScaler 菜单中启用，或在 OptiScaler.ini 的 [DlssNr] 下设置 Enabled=true。
) else (
    echo   Neural Rendering is OFF by default. Enable it in the OptiScaler overlay
    echo   under "DLSS Neural Rendering", or set Enabled=true under [DlssNr] in OptiScaler.ini.
)
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo   需要 RTX 50 系列显卡和包含该模型的新版驱动；若无法运行，菜单会显示原因。
) else (
    echo   Requires an RTX 50-series GPU and a driver that includes the model.
    echo   The overlay reports why if it cannot run.
)
echo.

:end
pause

if "%setupSuccess%"=="true" (
    del "setup_linux.sh"
)

if defined PREVIOUS_CODEPAGE chcp !PREVIOUS_CODEPAGE! >nul 2>&1
popd
endlocal
exit /b 0
