@echo off
REM Setup OptiScaler for your game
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
echo Installer build: ascii-menu-20260916
echo.
if /i "%~1"=="/diagnose" (
    echo Diagnostic mode: no installation or cleanup will be performed.
    echo Script: "%~f0"
    ver
    chcp
    echo on
)

:selectInstallerLanguage
echo Select installer language / %OS_UI_0001%:
echo [1] English
echo [2] %OS_UI_0002%
echo Press 1 or 2 / %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
REM Use the system executable explicitly so a game-folder file cannot shadow the choice command.
"%SystemRoot%\System32\choice.exe" /c 12 /n
if errorlevel 3 goto inputError
if not errorlevel 1 goto inputError
if errorlevel 2 (
    set "INSTALL_LANG=zh"
) else (
    set "INSTALL_LANG=en"
)
echo.
if /i "%~1"=="/diagnose" (
    echo Selected installer language: !INSTALL_LANG!
    goto diagnosticEnd
)

setlocal DisableDelayedExpansion
del "!! README_EXTRACT ALL FILES TO GAME FOLDER !!.txt" 2>nul
endlocal
set "configFile=OptiScaler.ini"

if exist OptiScaler.sln (
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0006% OptiScaler.sln %OS_UI_0004% .git %OS_UI_0007%^^!
        echo %OS_UI_0008%
        echo %OS_UI_0009% GitHub Releases %OS_UI_0010%
    ) else (
        echo Detected OptiScaler.sln or .git files^^!
        echo This looks like the source tree. Please download a compiled package from GitHub Releases.
    )
    echo.
    goto end
)

if not exist OptiScaler.dll (
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0011% OptiScaler.dll%OS_UI_0012%
        echo %OS_UI_0013%
        echo %OS_UI_0014% dxgi.dll %OS_UI_0004% winmm.dll%OS_UI_0015%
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
    echo %OS_UI_0016%:
    echo [1] English
    echo [2] %OS_UI_0002%
    echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
) else (
    echo Choose the in-game menu language after installation:
    echo [1] English
    echo [2] Simplified Chinese
    echo Press 1 or 2 ^(no Enter needed^):
)
"%SystemRoot%\System32\choice.exe" /c 12 /n
if errorlevel 3 goto inputError
if not errorlevel 1 goto inputError
if errorlevel 2 (
    set "OPTI_MENU_LANGUAGE=1"
) else (
    set "OPTI_MENU_LANGUAGE=0"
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
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0017% OptiScaler %OS_UI_0018%) else echo Possible old OptiScaler files were detected:
    if exist OptiScaler.asi echo   - OptiScaler.asi
    if exist "Remove OptiScaler.bat" echo   - Remove OptiScaler.bat
    for %%F in (!OPTI_DLL_LIST!) do (
        if /i "!INSTALL_LANG!"=="zh" (
            echo   - %%F%OS_UI_0019%OptiScaler.dll%OS_UI_0020%
        ) else (
            echo   - %%F ^(original filename: OptiScaler.dll^)
        )
    )
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0021%
        echo %OS_UI_0022% OptiScaler %OS_UI_0023% NVIDIA %OS_UI_0024%
        echo %OS_UI_0025%
        echo [1] %OS_UI_0026%
        echo [2] %OS_UI_0027%
        echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
    ) else (
        echo These files may conflict with this version. NVIDIA files not identified as OptiScaler are kept.
        echo Delete the listed old OptiScaler files?
        echo [1] Yes
        echo [2] No
        echo Press 1 or 2 ^(no Enter needed^):
    )
    "%SystemRoot%\System32\choice.exe" /c 12 /n
    if errorlevel 3 goto inputError
    if not errorlevel 1 goto inputError
    if errorlevel 2 (set "USER_CHOICE=2") else set "USER_CHOICE=1"
    echo.
    if /i "!USER_CHOICE!"=="1" (
        if exist OptiScaler.asi (
            del OptiScaler.asi
            if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0028% OptiScaler.asi%OS_UI_0015%) else echo Deleted OptiScaler.asi
        )
		if exist "Remove OptiScaler.bat" (
            del "Remove OptiScaler.bat"
            if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0028% Remove OptiScaler.bat%OS_UI_0015%) else echo Deleted Remove OptiScaler.bat
        )
        for %%F in (!OPTI_DLL_LIST!) do (
            del "%%F"
            if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0028% %%F%OS_UI_0015%) else echo Deleted %%F
        )
        if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0029%) else echo Done^^!
    ) else (
        if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0030%) else echo Skipping old-file cleanup.
    )
    echo.
)

REM Set paths based on current directory

set "optiScalerFile=.\OptiScaler.dll"
set setupSuccess=false

REM Check if the Engine folder exists
if exist ".\Engine" (
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0006% Engine %OS_UI_0031%
        echo #CODENAME#\Binaries\Win64%OS_UI_0032% Engine %OS_UI_0033%
        echo %OS_UI_0034%\Binaries\Win64%OS_UI_0015%
        echo %OS_UI_0035%
        echo [1] %OS_UI_0026%
        echo [2] %OS_UI_0027%
        echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
    ) else (
        echo Found an Engine folder. For Unreal Engine games, extract to #CODENAME#\Binaries\Win64, not Engine.
        echo Continue installation in this folder?
        echo [1] Yes
        echo [2] No
        echo Press 1 or 2 ^(no Enter needed^):
    )
    "%SystemRoot%\System32\choice.exe" /c 12 /n
    if errorlevel 3 goto inputError
    if not errorlevel 1 goto inputError
    if errorlevel 2 goto end

    goto selectFilename
)

REM Prompt user to select a filename for OptiScaler
:selectFilename
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo %OS_UI_0036% OptiScaler %OS_UI_0037% dxgi.dll%OS_UI_0038%
    echo Vulkan %OS_UI_0039% winmm.dll%OS_UI_0015%
    echo XGP / Microsoft Store %OS_UI_0040% winmm.dll %OS_UI_0004% version.dll%OS_UI_0015%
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
    echo [0] %OS_UI_0041% dxgi.dll
    echo %OS_UI_0003% 0-8 %OS_UI_0042%:
) else (
    echo [0] Use the default dxgi.dll
    echo Press one number from 0-8 ^(no Enter needed^):
)
"%SystemRoot%\System32\choice.exe" /c 012345678 /n
if errorlevel 10 goto inputError
if not errorlevel 1 goto inputError
if errorlevel 9 (
    set selectedFilename="OptiScaler.asi"
) else if errorlevel 8 (
    set selectedFilename="winhttp.dll"
) else if errorlevel 7 (
    set selectedFilename="wininet.dll"
) else if errorlevel 6 (
    set selectedFilename="d3d12.dll"
) else if errorlevel 5 (
    set selectedFilename="dbghelp.dll"
) else if errorlevel 4 (
    set selectedFilename="version.dll"
) else if errorlevel 3 (
    set selectedFilename="winmm.dll"
) else (
    set selectedFilename="dxgi.dll"
)

if exist %selectedFilename% (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0043% %selectedFilename%%OS_UI_0015%
        echo %OS_UI_0044%
        echo [1] %OS_UI_0026%
        echo [2] %OS_UI_0027%
        echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
    ) else (
        echo WARNING: %selectedFilename% already exists in this folder.
        echo Overwrite it?
        echo [1] Yes
        echo [2] No
        echo Press 1 or 2 ^(no Enter needed^):
    )
    "%SystemRoot%\System32\choice.exe" /c 12 /n
    if errorlevel 3 goto inputError
    if not errorlevel 1 goto inputError
    if errorlevel 2 goto selectFilename
    goto checkWine
)

REM Wine doesn't support powershell
:checkWine
if /i %selectedFilename%=="d3d12.dll" (
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0045% Streamline %OS_UI_0046% Cyberpunk %OS_UI_0047%
        echo %OS_UI_0048% dxgi.dll %OS_UI_0049% ReShade %OS_UI_0050%
        echo %OS_UI_0051% INSTALL-DLSSNR.md%OS_UI_0015%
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
        echo %OS_UI_0006% Wine%OS_UI_0052%
        echo %OS_UI_0053% OptiScaler.ini %OS_UI_0054% Dxgi=false%OS_UI_0015%
    ) else (
        echo Wine detected; skipping spoofing checks.
        echo To disable spoofing later, set Dxgi=false in OptiScaler.ini.
    )
    echo.
    call :pauseForKey
    goto completeSetup
) 

if exist %windir%\system32\nvapi64.dll (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0006% NVIDIA %OS_UI_0055%) else echo NVIDIA driver files detected.
    set isNvidia=true
) else (
    set isNvidia=false
)

REM Query user for GPU type
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo %OS_UI_0056%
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
    if "%isNvidia%"=="true" (echo %OS_UI_0003% 1 %OS_UI_0004% 2 %OS_UI_0057% NVIDIA%OS_UI_0058%:) else echo %OS_UI_0003% 1 %OS_UI_0004% 2 %OS_UI_0057% AMD / Intel%OS_UI_0058%:
) else (
    if "%isNvidia%"=="true" (echo Press 1 or 2 ^(NVIDIA detected; no Enter needed^):) else echo Press 1 or 2 ^(AMD/Intel detected; no Enter needed^):
)
"%SystemRoot%\System32\choice.exe" /c 12 /n
if errorlevel 3 goto inputError
if not errorlevel 1 goto inputError
set "gpuChoice=%errorlevel%"

:gpuValid

REM Skip spoofing if Nvidia
if "%gpuChoice%"=="2" (
    goto completeSetup
)

REM Query user for DLSS
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo %OS_UI_0059% DLSS %OS_UI_0060% FSR / XeSS%OS_UI_0061%
    echo %OS_UI_0062% NVIDIA %OS_UI_0063%DLSS-FG %OS_UI_0064% Reflex-^>Anti-Lag 2 %OS_UI_0065%
    echo %OS_UI_0066% OptiScaler.ini %OS_UI_0067% Dxgi %OS_UI_0068% false %OS_UI_0069%
    echo [1] %OS_UI_0026%
    echo [2] %OS_UI_0027%
    echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
) else (
    echo Try replacing DLSS inputs with FSR/XeSS? This enables Nvidia spoofing, required for DLSS-FG and Reflex-^>AL2.
    echo Later, set Dxgi=false in OptiScaler.ini to disable spoofing.
    echo [1] Yes
    echo [2] No
    echo Press 1 or 2 ^(no Enter needed^):
)
"%SystemRoot%\System32\choice.exe" /c 12 /n
if errorlevel 3 goto inputError
if not errorlevel 1 goto inputError
set "enablingSpoofing=%errorlevel%"

if "%enablingSpoofing%"=="2" (
    if not exist "%configFile%" (
        if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0070%%configFile%) else echo Config file not found: %configFile%
            call :pauseForKey
    )

    powershell -Command "(Get-Content '%configFile%') -replace 'Dxgi=auto', 'Dxgi=false' | Set-Content '%configFile%'"
)

REM Decide whether to run OptiPatcher
echo.
if "%gpuChoice%"=="1" (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0006% AMD / Intel %OS_UI_0071% OptiPatcher %OS_UI_0072%) else echo AMD/Intel GPU detected - checking OptiPatcher support.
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
        echo %OS_UI_0073% OptiPatcher%OS_UI_0074%!foundOptiPatcher!
        echo %OS_UI_0075%
        echo [1] %OS_UI_0026%
        echo [2] %OS_UI_0027%
        echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
    ) else (
        echo OptiPatcher found: !foundOptiPatcher!
        echo Keep it if the current version works. Download it again?
        echo [1] Yes
        echo [2] No
        echo Press 1 or 2 ^(no Enter needed^):
    )
    "%SystemRoot%\System32\choice.exe" /c 12 /n
    if errorlevel 3 goto inputError
    if not errorlevel 1 goto inputError
    set "optiRedownload=!errorlevel!"
        
    if /i "!optiRedownload!"=="1" (
        echo.
        if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0076% !foundOptiPatcher!%OS_UI_0077%) else echo Deleting !foundOptiPatcher!...
        del "!foundOptiPatcher!"
        goto checkOptiPatcher
    ) else (
        echo.
        if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0078% OptiPatcher%OS_UI_0079%) else echo Keeping existing OptiPatcher - skipping download.
        goto completeSetup
    )
)

REM Not installed - continue to download
goto checkOptiPatcher

:checkOptiPatcher
REM Check connectivity
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo %OS_UI_0080% OptiPatcher%OS_UI_0077%
    echo %OS_UI_0081% Ctrl+C %OS_UI_0082%
) else (
    echo Checking for OptiPatcher compatibility...
    echo Press Ctrl+C if this gets stuck to skip to setup completion.
)

ping -n 1 -w 3000 github.com >nul 2>&1
if %errorlevel% neq 0 (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0083% GitHub %OS_UI_0084% OptiPatcher %OS_UI_0085%) else echo Offline or GitHub blocked. Skipping OptiPatcher check.
    goto completeSetup
)

set "OPTI_MATCH=NO"
for /f "usebackq tokens=*" %%A in (`powershell -Command "& { $rawUrl = 'https://raw.githubusercontent.com/optiscaler/OptiPatcher/main/OptiPatcher/dllmain.cpp'; try { $code = (Invoke-WebRequest -Uri $rawUrl -UseBasicParsing).Content } catch { return 'ERR' }; $supported = @(); $ueMatches = [Regex]::Matches($code, 'CHECK_UE\s*\(\s*([a-zA-Z0-9_]+)\s*\)'); foreach ($m in $ueMatches) { $base = $m.Groups[1].Value; $supported += ($base + '-win64-shipping.exe').ToLower(); $supported += ($base + '-wingdk-shipping.exe').ToLower(); }; $directMatches = [Regex]::Matches($code, 'exeName\s*==\s*[\x22\x27]([^\x22\x27]+)[\x22\x27]'); foreach ($m in $directMatches) { $supported += $m.Groups[1].Value.ToLower(); }; $localFiles = Get-ChildItem *.exe | Select-Object -ExpandProperty Name; foreach ($file in $localFiles) { if ($supported -contains $file.ToLower()) { Write-Output 'YES'; exit; } }; Write-Output 'NO'; }"`) do (
    set "OPTI_MATCH=%%A"
)

if "!OPTI_MATCH!"=="YES" (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0086% OptiPatcher%OS_UI_0015%
        echo %OS_UI_0087% DLSS / DLSS-FG %OS_UI_0088%
        echo %OS_UI_0089%
        echo %OS_UI_0090% OptiPatcher.asi%OS_UI_0061%
        echo [1] %OS_UI_0026%
        echo [2] %OS_UI_0027%
        echo %OS_UI_0003% 1 %OS_UI_0004% 2%OS_UI_0005%:
    ) else (
        echo OptiPatcher support detected.
        echo It can unlock DLSS / DLSS-FG inputs in supported games without spoofing overhead.
        echo Download OptiPatcher.asi?
        echo [1] Yes
        echo [2] No
        echo Press 1 or 2 ^(no Enter needed^):
    )
    "%SystemRoot%\System32\choice.exe" /c 12 /n
    if errorlevel 3 goto inputError
    if not errorlevel 1 goto inputError
    set "downloadOptiPatcher=!errorlevel!"
    
    if "!downloadOptiPatcher!"=="1" (
        echo.
        if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0091%) else echo Preparing plugins folder...
        if not exist "OptiScaler\plugins" mkdir "OptiScaler\plugins"
        
        if /i "!INSTALL_LANG!"=="zh" (
            echo %OS_UI_0092% OptiPatcher%OS_UI_0093% Ctrl+C %OS_UI_0094%
        ) else (
            echo Downloading OptiPatcher... Press Ctrl+C to skip if it gets stuck.
        )
        echo.
        powershell -Command "Invoke-WebRequest -Uri 'https://github.com/optiscaler/OptiPatcher/releases/download/rolling/OptiPatcher.asi' -OutFile 'OptiScaler\plugins\OptiPatcher.asi'"
        if errorlevel 1 goto completeSetup
        
        if exist "OptiScaler\plugins\OptiPatcher.asi" (
            if /i "!INSTALL_LANG!"=="zh" (echo OptiPatcher.asi %OS_UI_0095%) else echo OptiPatcher.asi downloaded successfully.
            if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0096% OptiScaler.ini %OS_UI_0097% ASI %OS_UI_0098%) else echo Enabling ASI loading in OptiScaler.ini...
            if exist "%configFile%" (
                powershell -Command "(Get-Content '%configFile%') -replace 'LoadAsiPlugins=auto', 'LoadAsiPlugins=true' | Set-Content '%configFile%'"
                if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0099% ASI %OS_UI_0100%) else echo Successfully enabled ASI loading in OptiScaler.ini^^!
            ) else (
                if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0101% OptiScaler.ini%OS_UI_0102% LoadAsiPlugins%OS_UI_0015%) else echo Warning: OptiScaler.ini not found, could not enable LoadAsiPlugins.
            )
        ) else (
            if /i "!INSTALL_LANG!"=="zh" (echo OptiPatcher.asi %OS_UI_0103%) else echo Failed to download OptiPatcher.asi.
        )
     timeout /t 3 >nul
    )
)
echo.

goto completeSetup

:completeSetup
REM Rename OptiScaler file
echo.
if "!overwriteChoice!"=="1" (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0104% %selectedFilename%%OS_UI_0077%) else echo Removing previous %selectedFilename%...
    del /F %selectedFilename% 
)

if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0105% OptiScaler %OS_UI_0106% %selectedFilename%%OS_UI_0077%) else echo Renaming OptiScaler file to %selectedFilename%...
rename "%optiScalerFile%" %selectedFilename%
if errorlevel 1 (
    echo.
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0107% OptiScaler.dll %OS_UI_0108% %selectedFilename%%OS_UI_0015%
        echo %OS_UI_0109%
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
        echo %OS_UI_0101% OptiScaler.ini%OS_UI_0110%
    ) else (
        echo Warning: OptiScaler.ini was not found; the in-game language was not changed.
    )
    exit /b 0
)

if not exist "%~dp0set_menu_language.ps1" (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0111% set_menu_language.ps1%OS_UI_0015%) else echo Warning: set_menu_language.ps1 is missing from this package.
    exit /b 0
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0set_menu_language.ps1" -Language !OPTI_MENU_LANGUAGE!
if errorlevel 1 (
    if /i "!INSTALL_LANG!"=="zh" (
        echo %OS_UI_0112% OptiScaler.ini %OS_UI_0023% [Menu]
        echo %OS_UI_0054% Language=0%OS_UI_0113% Language=1%OS_UI_0114%
    ) else (
        echo Warning: Could not save the in-game language. Set [Menu] Language=0 ^(English^) or 1 ^(Chinese^) in OptiScaler.ini.
    )
) else (
    if /i "!INSTALL_LANG!"=="zh" (
        if "!OPTI_MENU_LANGUAGE!"=="1" (echo %OS_UI_0115%) else echo %OS_UI_0116%English%OS_UI_0015%
    ) else (
        if "!OPTI_MENU_LANGUAGE!"=="1" (echo In-game menu language after installation: Simplified Chinese.) else echo In-game menu language after installation: English.
    )
)
exit /b 0

:pauseForKey
if /i "!INSTALL_LANG!"=="zh" (
    echo %OS_UI_0117%
) else (
    echo Press any key to continue...
)
pause >nul
exit /b 0

:create_uninstaller
if exist "Remove_OptiScaler.bat" (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0118%Remove_OptiScaler.bat) else echo Uninstaller ready: Remove_OptiScaler.bat
) else (
    if /i "!INSTALL_LANG!"=="zh" (echo %OS_UI_0119% Remove_OptiScaler.bat%OS_UI_0015%) else echo Warning: Remove_OptiScaler.bat is missing from this package.
)
goto create_uninstaller_return

:create_uninstaller_return

cls
if /i "!INSTALL_LANG!"=="zh" (echo OptiScaler %OS_UI_0120%) else echo OptiScaler setup completed successfully.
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
if /i "!INSTALL_LANG!"=="zh" (echo   DLSS 5 %OS_UI_0121%) else echo   DLSS 5 Neural Rendering
echo  ------------------------------------------------------------------
echo.
if exist "nvngx_dlssnr.dll" (
    if /i "!INSTALL_LANG!"=="zh" (echo   %OS_UI_0073% nvngx_dlssnr.dll%OS_UI_0122%) else echo   nvngx_dlssnr.dll found here. Neural Rendering can run.
) else (
    if /i "!INSTALL_LANG!"=="zh" (
        echo   %OS_UI_0123% nvngx_dlssnr.dll%OS_UI_0015%
        echo   %OS_UI_0124% NVIDIA %OS_UI_0125%
        echo   %OS_UI_0126% DLL %OS_UI_0127%
        echo   %OS_UI_0128%
    ) else (
        echo   nvngx_dlssnr.dll was NOT found in this folder.
        echo   Neural Rendering needs this NVIDIA driver model, which is not distributed here.
        echo   Copy it into this game folder beside the proxy DLL. Use one copy per game.
    )
)
echo.
if /i "!INSTALL_LANG!"=="zh" (echo   %OS_UI_0129%) else echo   Two similarly named files matter here:
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo     nvngx.dll_dlssnr.dll   %OS_UI_0130% 13 KB
    echo     nvngx_dlssnr.dll       %OS_UI_0131% 165 MB
) else (
    echo     nvngx.dll_dlssnr.dll   ships in this package  ^(about 13 KB^)
    echo     nvngx_dlssnr.dll       you supply it          ^(about 165 MB^)
)
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo   %OS_UI_0132% NVIDIA DLSSNR%OS_UI_0133% 165 MB%OS_UI_0015%
    echo   %OS_UI_0134% nvngx_dlssd.dll%OS_UI_0135%
) else (
    echo   Check Properties ^> Details for "NVIDIA DLSSNR" and a size around 165 MB.
    echo   Do not rename it to nvngx_dlssd.dll; that is the Ray Reconstruction model.
)
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo   %OS_UI_0136% OptiScaler %OS_UI_0137%
    echo   %OS_UI_0138% OptiScaler.ini %OS_UI_0023% [DlssNr] %OS_UI_0054% Enabled=true%OS_UI_0015%
) else (
    echo   Neural Rendering is OFF by default. Enable it in the OptiScaler overlay
    echo   under "DLSS Neural Rendering", or set Enabled=true under [DlssNr] in OptiScaler.ini.
)
echo.
if /i "!INSTALL_LANG!"=="zh" (
    echo   %OS_UI_0139% RTX 50 %OS_UI_0140%
    echo   %OS_UI_0141%
) else (
    echo   Requires an RTX 50-series GPU and a driver that includes the model.
    echo   The overlay reports why if it cannot run.
)
echo.

goto end

:inputError
echo Input failed or was cancelled. No option was selected.
if defined PREVIOUS_CODEPAGE chcp !PREVIOUS_CODEPAGE! >nul 2>&1
popd
endlocal
exit /b 1

:diagnosticEnd
call :pauseForKey
if defined PREVIOUS_CODEPAGE chcp !PREVIOUS_CODEPAGE! >nul 2>&1
popd
endlocal
exit /b 0

:end
call :pauseForKey

if "%setupSuccess%"=="true" (
    del /f /q "setup_linux.sh" >nul 2>&1
)

if defined PREVIOUS_CODEPAGE chcp !PREVIOUS_CODEPAGE! >nul 2>&1
popd
endlocal
exit /b 0

REM BEGIN LOCALIZED TEXT DATA
REM @ui 0001 6YCJ5oup5a6J6KOF56iL5bqP6K+t6KiA
REM @ui 0002 566A5L2T5Lit5paH
REM @ui 0003 5oyJ
REM @ui 0004 5oiW
REM @ui 0005 77yI5peg6ZyA5Zue6L2m77yJ
REM @ui 0006 5qOA5rWL5Yiw
REM @ui 0007 5paH5Lu2
REM @ui 0008 6L+Z55yL6LW35p2l5piv5rqQ5Luj56CB55uu5b2V44CC
REM @ui 0009 6K+35LuO
REM @ui 0010 5LiL6L295bey57yW6K+R55qE5a6J6KOF5YyF44CC
REM @ui 0011 5pyq5om+5Yiw
REM @ui 0012 44CC6K+356Gu6K6k5bey5bCG5a6M5pW05a6J6KOF5YyF6Kej5Y6L5Yiw5ri45oiP55uu5b2V44CC
REM @ui 0013 5aaC5p6c5paH5Lu256Gu5a6e5a2Y5Zyo77yM6K+35qOA5p+l5paH5Lu25aS55p2D6ZmQ44CC
REM @ui 0014 5Lmf5Y+v5omL5Yqo5bCG5YW26YeN5ZG95ZCN5Li6
REM @ui 0015 44CC
REM @ui 0016 6YCJ5oup5a6J6KOF5ZCO5ri45oiP5YaF6I+c5Y2V6K+t6KiA
REM @ui 0017 5qOA5rWL5Yiw5pen54mI
REM @ui 0018 5paH5Lu277ya
REM @ui 0019 77yI5Y6f5paH5Lu25ZCN77ya
REM @ui 0020 77yJ
REM @ui 0021 5Yig6Zmk6L+Z5Lqb5pen54mI5paH5Lu25Y+v6YG/5YWN5Yay56qB44CC
REM @ui 0022 5pyq56Gu6K6k5bGe5LqO
REM @ui 0023 55qE
REM @ui 0024 5paH5Lu25Lya5L+d55WZ44CC
REM @ui 0025 5piv5ZCm5Yig6Zmk5LiK6Z2i5YiX5Ye655qE5pen54mI5paH5Lu277yf
REM @ui 0026 5piv
REM @ui 0027 5ZCm
REM @ui 0028 5bey5Yig6Zmk
REM @ui 0029 5pen54mI5paH5Lu25riF55CG5a6M5oiQ44CC
REM @ui 0030 5bey6Lez6L+H5pen54mI5paH5Lu25riF55CG44CC
REM @ui 0031 5paH5Lu25aS544CC6Jma5bm75byV5pOO5ri45oiP6K+36Kej5Y6L5Yiw77ya
REM @ui 0032 77yI5LiN6KaB5pS+5Zyo
REM @ui 0033 5paH5Lu25aS55pys6Lqr77yJ44CC
REM @ui 0034 56S65L6L77ya5ri45oiP5ZCN
REM @ui 0035 5piv5ZCm5LuN5Zyo5b2T5YmN5paH5Lu25aS557un57ut5a6J6KOF77yf
REM @ui 0036 6YCJ5oup
REM @ui 0037 55qE5Luj55CG5paH5Lu25ZCN77yI6buY6K6k
REM @ui 0038 77yM5YW85a655oCn6L6D5aW977yJ77ya
REM @ui 0039 5ri45oiP6YCa5bi46YCJ5oup
REM @ui 0040 5Y+v5bCd6K+V
REM @ui 0041 5L2/55So6buY6K6k
REM @ui 0042 5Lit55qE5LiA5Liq5pWw5a2X77yI5peg6ZyA5Zue6L2m77yJ
REM @ui 0043 6K2m5ZGK77ya5b2T5YmN55uu5b2V5bey5a2Y5Zyo
REM @ui 0044 6KaG55uW6K+l5paH5Lu277yf
REM @ui 0045 6K2m5ZGK77ya5q2k5Luj55CG5Zyo6YOo5YiG5ri45oiP5Lit5Y+v6IO95LiO
REM @ui 0046 5Yay56qB77yM5a+86Ie0
REM @ui 0047 55qE5YWJ57q/6YeN5bu66YCJ6aG55Y+Y54Gw44CC
REM @ui 0048 6Iul6YGH5Yiw6Zeu6aKY77yM6K+35bCd6K+V
REM @ui 0049 562J5Luj55CG77yM5bm25YWI5aSH5Lu9
REM @ui 0050 5oiW5YW25LuW5Yqg6L295Zmo44CC
REM @ui 0051 6K+m5oOF6K+35Y+C6ZiF
REM @ui 0052 77yM6Lez6L+H5Lyq6KOF5qOA5p+l44CC
REM @ui 0053 5aaC6ZyA5YWz6Zet5Lyq6KOF77yM5Y+v5Zyo
REM @ui 0054 5Lit6K6+572u
REM @ui 0055 6amx5Yqo5paH5Lu244CC
REM @ui 0056 5L2g5L2/55So55qE5piv5ZOq56eN5pi+5Y2h77yf
REM @ui 0057 6YCJ5oup5pi+5Y2h77yI5qOA5rWL5Yiw
REM @ui 0058 77yM5peg6ZyA5Zue6L2m77yJ
REM @ui 0059 5piv5ZCm5bCd6K+V5bCG
REM @ui 0060 6L6T5YWl5pu/5o2i5Li6
REM @ui 0061 77yf
REM @ui 0062 6L+Z5Lya5ZCv55So
REM @ui 0063 5Lyq6KOF77yb
REM @ui 0064 5ZKM
REM @ui 0065 6ZyA6KaB5q2k6YCJ6aG544CC
REM @ui 0066 5LmL5ZCO5Y+v5Zyo
REM @ui 0067 5Lit5bCG
REM @ui 0068 6K6+5Li6
REM @ui 0069 5YWz6Zet5Lyq6KOF44CC
REM @ui 0070 5pyq5om+5Yiw6YWN572u5paH5Lu277ya
REM @ui 0071 5pi+5Y2h77yM5q2j5Zyo5qOA5p+l
REM @ui 0072 5pSv5oyB44CC
REM @ui 0073 5bey5om+5Yiw
REM @ui 0074 77ya
REM @ui 0075 5aaC5p6c5b2T5YmN54mI5pys6L+Q6KGM5q2j5bi477yM5bu66K6u5L+d55WZ44CC5piv5ZCm6YeN5paw5LiL6L2977yf
REM @ui 0076 5q2j5Zyo5Yig6Zmk
REM @ui 0077 4oCm4oCm
REM @ui 0078 5L+d55WZ546w5pyJ
REM @ui 0079 77yM6Lez6L+H5LiL6L2944CC
REM @ui 0080 5q2j5Zyo5qOA5p+l5q2k5ri45oiP5piv5ZCm5YW85a65
REM @ui 0081 6Iul5qOA5p+l5Y2h5L2P77yM5Y+v5oyJ
REM @ui 0082 6Lez6L+H44CC
REM @ui 0083 5b2T5YmN56a757q/5oiW
REM @ui 0084 5peg5rOV6K6/6Zeu77yM6Lez6L+H
REM @ui 0085 5qOA5p+l44CC
REM @ui 0086 5q2k5ri45oiP5pSv5oyB
REM @ui 0087 5a6D5Y+v5Zyo6YOo5YiG5ri45oiP5Lit6Kej6ZSB
REM @ui 0088 6L6T5YWl77yM
REM @ui 0089 5YeP5bCR5Lyq6KOF5Y+K5YW25oCn6IO95byA6ZSA44CC
REM @ui 0090 5LiL6L29
REM @ui 0091 5q2j5Zyo5YeG5aSH5o+S5Lu255uu5b2V4oCm4oCm
REM @ui 0092 5q2j5Zyo5LiL6L29
REM @ui 0093 4oCm4oCm5oyJ
REM @ui 0094 5Y+v6Lez6L+H44CC
REM @ui 0095 5LiL6L295oiQ5Yqf44CC
REM @ui 0096 5q2j5Zyo
REM @ui 0097 5Lit5ZCv55So
REM @ui 0098 5o+S5Lu25Yqg6L294oCm4oCm
REM @ui 0099 5bey5ZCv55So
REM @ui 0100 5o+S5Lu25Yqg6L2944CC
REM @ui 0101 6K2m5ZGK77ya5pyq5om+5Yiw
REM @ui 0102 77yM5peg5rOV5ZCv55So
REM @ui 0103 5LiL6L295aSx6LSl44CC
REM @ui 0104 5q2j5Zyo56e76Zmk5pen5paH5Lu2
REM @ui 0105 5q2j5Zyo5bCG
REM @ui 0106 5paH5Lu26YeN5ZG95ZCN5Li6
REM @ui 0107 6ZSZ6K+v77ya5peg5rOV5bCG
REM @ui 0108 6YeN5ZG95ZCN5Li6
REM @ui 0109 6K+35qOA5p+l5paH5Lu25aS55p2D6ZmQ77yb5Lmf5Y+v5omL5Yqo6YeN5ZG95ZCN77yM5peg6ZyA5YaN5qyh6L+Q6KGM5a6J6KOF6ISa5pys44CC
REM @ui 0110 77yM5peg5rOV6K6+572u5ri45oiP5YaF6I+c5Y2V6K+t6KiA44CC
REM @ui 0111 6K2m5ZGK77ya5a6J6KOF5YyF57y65bCR
REM @ui 0112 6K2m5ZGK77ya5YaZ5YWl6I+c5Y2V6K+t6KiA5aSx6LSl44CC6K+35Zyo
REM @ui 0113 77yI6Iux5paH77yJ5oiW
REM @ui 0114 77yI566A5L2T5Lit5paH77yJ44CC
REM @ui 0115 5a6J6KOF5ZCO55qE5ri45oiP5YaF6I+c5Y2V6K+t6KiA77ya566A5L2T5Lit5paH44CC
REM @ui 0116 5a6J6KOF5ZCO55qE5ri45oiP5YaF6I+c5Y2V6K+t6KiA77ya
REM @ui 0117 5oyJ5Lu75oSP6ZSu57un57ut4oCm4oCm
REM @ui 0118 5Y246L296ISa5pys5bey5bCx57uq77ya
REM @ui 0119 6K2m5ZGK77ya5a6J6KOF5YyF5pyq5YyF5ZCr
REM @ui 0120 5a6J6KOF5a6M5oiQ44CC
REM @ui 0121 56We57uP5riy5p+T
REM @ui 0122 77yM5Y+v5bCd6K+V5ZCv55So56We57uP5riy5p+T44CC
REM @ui 0123 5b2T5YmN55uu5b2V5pyq5om+5Yiw
REM @ui 0124 56We57uP5riy5p+T6ZyA6KaB
REM @ui 0125 6amx5Yqo5qih5Z6L5paH5Lu277yM5a6J6KOF5YyF5LiN5YyF5ZCr6K+l5paH5Lu244CC
REM @ui 0126 6K+35bCG5qih5Z6L5aSN5Yi25Yiw5ri45oiP55uu5b2V77yM5LiO5Luj55CG
REM @ui 0127 5pS+5Zyo5LiA6LW344CC
REM @ui 0128 5q+P5Liq5ri45oiP55uu5b2V6YO96ZyA6KaB5Y2V54us5pS+572u5LiA5Lu944CC
REM @ui 0129 5rOo5oSP5Yy65YiG5LiL6Z2i5Lik5Liq5ZCN56ew55u46L+R55qE5paH5Lu277ya
REM @ui 0130 5pys5a6J6KOF5YyF6ZmE5bim77yM57qm
REM @ui 0131 6ZyA6Ieq6KGM5o+Q5L6b77yM57qm
REM @ui 0132 5q2j56Gu5qih5Z6L55qE5paH5Lu25bGe5oCn5bqU5pi+56S6
REM @ui 0133 77yM5aSn5bCP57qm
REM @ui 0134 5LiN6KaB5oqK5a6D6K+v5ZG95ZCN5Li6
REM @ui 0135 77yM5ZCm5YiZ5Lya5b2x5ZON5YWJ57q/6YeN5bu644CC
REM @ui 0136 56We57uP5riy5p+T6buY6K6k5YWz6Zet44CC5Y+v5Zyo5ri45oiP5YaF
REM @ui 0137 6I+c5Y2V5ZCv55So77yM
REM @ui 0138 5oiW5Zyo
REM @ui 0139 6ZyA6KaB
REM @ui 0140 57O75YiX5pi+5Y2h5ZKM5YyF5ZCr6K+l5qih5Z6L55qE5paw54mI6amx5Yqo44CC
REM @ui 0141 5aaC5p6c5peg5rOV6L+Q6KGM77yM6I+c5Y2V5Lya5pi+56S65Y6f5Zug44CC
