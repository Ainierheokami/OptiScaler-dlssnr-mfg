@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" >nul 2>&1
if errorlevel 1 exit /b 1
for /f "tokens=2 delims=:" %%A in ('chcp') do set "PREVIOUS_CODEPAGE=%%A"
set "PREVIOUS_CODEPAGE=%PREVIOUS_CODEPAGE: =%"
chcp 65001 >nul 2>&1

rem Load localized text from the base64 entries at the end of this file.
set "DIAG_UI_SCRIPT=%~f0"
set "DIAG_UI_READY="
for /f "tokens=1,* delims==" %%A in ('%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -Command "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8; foreach($line in [IO.File]::ReadAllLines($env:DIAG_UI_SCRIPT)){if($line.StartsWith('REM @diagui ')){$p=$line.Substring(12).Split(' '); [Console]::WriteLine('DIAG_UI_'+$p[0]+'='+[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($p[1])))}}; [Console]::WriteLine('DIAG_UI_READY=1')"') do set "%%A=%%B"
if not defined DIAG_UI_READY (
    echo Failed to load diagnostic language text. Windows PowerShell is required.
    if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
    popd
    exit /b 1
)

for /f "delims=" %%D in ('%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe -NoLogo -NoProfile -Command "[Environment]::GetFolderPath('Desktop')"') do set "DIAG_DESKTOP=%%D"
if not defined DIAG_DESKTOP set "DIAG_DESKTOP=%USERPROFILE%\Desktop"

cls
echo %DIAG_UI_0001%
echo [1] English
echo [2] %DIAG_UI_0002%
echo %DIAG_UI_0003%
choice /C 12 /N
if errorlevel 3 goto inputError
if not errorlevel 1 goto inputError
if errorlevel 2 (
    set "DIAG_LANG=zh"
) else (
    set "DIAG_LANG=en"
)

cls
if "%DIAG_LANG%"=="zh" (
    echo %DIAG_UI_0004%
    echo.
    echo %DIAG_UI_0010%
    echo   - %DIAG_UI_0020%
    echo   - %DIAG_UI_0021%
    echo   - %DIAG_UI_0022%
    echo   - %DIAG_UI_0023%
    echo   - %DIAG_UI_0024%
    echo.
    echo %DIAG_UI_0011% "%DIAG_DESKTOP%"
    echo   OptiScaler-Diagnostics-YYYYMMDD-HHMMSS
    echo   %DIAG_UI_0028% OptiScaler-Diagnostics-YYYYMMDD-HHMMSS.zip
    echo.
    echo %DIAG_UI_0012%
    echo   - %DIAG_UI_0025%
    echo   - %DIAG_UI_0026%
    echo   - %DIAG_UI_0027%
    echo.
    echo %DIAG_UI_0013%
) else (
    echo %DIAG_UI_0004%
    echo.
    echo %DIAG_UI_0005%
    echo   - the last 1 hour of Windows application/system crash events
    echo   - EXE names and metadata found under this folder
    echo   - recent game and OptiScaler logs and configuration text
    echo   - matching recent user-mode crash dumps and WER reports
    echo   - system, display adapter, process and dxdiag information
    echo.
    echo %DIAG_UI_0006% "%DIAG_DESKTOP%"
    echo   OptiScaler-Diagnostics-YYYYMMDD-HHMMSS
    echo   ZIP: OptiScaler-Diagnostics-YYYYMMDD-HHMMSS.zip
    echo.
    echo %DIAG_UI_0007%
    echo   - paths, Windows user name and computer name are redacted by default
    echo   - no files are uploaded
    echo   - complete MEMORY.DMP files are never copied
    echo.
    echo %DIAG_UI_0008%
)
if "%DIAG_LANG%"=="zh" (choice /C YN /N /M "%DIAG_UI_0029% [Y/N] ") else (choice /C YN /N /M "%DIAG_UI_0009% [Y/N] ")
if errorlevel 2 goto cancelled
if not errorlevel 1 goto cancelled

where powershell.exe >nul 2>&1
if errorlevel 1 (
    echo Windows PowerShell is required but was not found.
    pause
    goto finishError
)
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Collect-OptiScalerDiagnostics.ps1" -InstallRoot "%~dp0." -EventHours 1 -Zip
set "EXIT_CODE=%ERRORLEVEL%"
echo.
if "%EXIT_CODE%"=="0" (
    if "%DIAG_LANG%"=="zh" (echo %DIAG_UI_0014%) else (echo %DIAG_UI_0015%)
) else (
    if "%DIAG_LANG%"=="zh" (echo %DIAG_UI_0016% %EXIT_CODE%) else (echo %DIAG_UI_0017% %EXIT_CODE%.)
)
pause
goto finish

:cancelled
if "%DIAG_LANG%"=="zh" (echo %DIAG_UI_0018%) else (echo %DIAG_UI_0019%)
pause
set "EXIT_CODE=0"
goto finish

:inputError
echo Invalid selection. No diagnostic files were collected.
set "EXIT_CODE=2"
goto finish

:finishError
set "EXIT_CODE=2"
:finish
if defined PREVIOUS_CODEPAGE chcp %PREVIOUS_CODEPAGE% >nul 2>&1
popd
endlocal & exit /b %EXIT_CODE%

REM @diagui 0001 6YCJ5oup6K+K5pat6K+t6KiAIC8gU2VsZWN0IGRpYWdub3N0aWMgbGFuZ3VhZ2U6
REM @diagui 0002 5Lit5paH
REM @diagui 0003 6K+36YCJ5oupIDEg5oiWIDLvvJo=
REM @diagui 0004 5bCG5LuO5b2T5YmN5a6J6KOF55uu5b2V5pS26ZuG5Lul5LiL5L+h5oGv77ya
REM @diagui 0005 VGhpcyB3aWxsIGNvbGxlY3QgZnJvbSB0aGUgaW5zdGFsbGF0aW9uIGZvbGRlcjo=
REM @diagui 0006 T3V0cHV0IGZvbGRlcjo=
REM @diagui 0007 UHJpdmFjeTo=
REM @diagui 0008 UmV2aWV3IHRoZSBidW5kbGUgYmVmb3JlIHNoYXJpbmcgaXQu
REM @diagui 0009 U3RhcnQgY29sbGVjdGlvbiBub3c/
REM @diagui 0010 5pS26ZuG5YaF5a6577ya
REM @diagui 0011 6L6T5Ye655uu5b2V77ya
REM @diagui 0012 6ZqQ56eB6K+05piO77ya
REM @diagui 0013 5omn6KGM5pS26ZuG5YmN6K+356Gu6K6k77yM55Sf5oiQ55qE5paH5Lu26K+35Zyo5YiG5Lqr5YmN6Ieq6KGM5qOA5p+l44CC
REM @diagui 0014 6K+K5pat5pS26ZuG5a6M5oiQ44CC
REM @diagui 0015 RGlhZ25vc3RpYyBjb2xsZWN0aW9uIGZpbmlzaGVkLg==
REM @diagui 0016 6K+K5pat5pS26ZuG5aSx6LSl77yM6YCA5Ye656CB77ya
REM @diagui 0017 RGlhZ25vc3RpYyBjb2xsZWN0aW9uIGZhaWxlZCB3aXRoIGV4aXQgY29kZQ==
REM @diagui 0018 5bey5Y+W5raI5pS26ZuG77yM5rKh5pyJ55Sf5oiQ6K+K5pat5paH5Lu244CC
REM @diagui 0019 Q29sbGVjdGlvbiBjYW5jZWxsZWQuIE5vIGRpYWdub3N0aWMgZmlsZXMgd2VyZSBjb2xsZWN0ZWQu
REM @diagui 0022 5ri45oiP5Y+KIE9wdGlTY2FsZXIg55qE6L+R5pyf5pel5b+X5ZKM6YWN572u5paH5pys
REM @diagui 0021 5b2T5YmN55uu5b2V5LiL5Y+R546w55qEIEVYRSDlkI3np7Dlkozmlofku7bkv6Hmga8=
REM @diagui 0028 WklQIOaWh+S7tu+8mg==
REM @diagui 0025 6buY6K6k6ISx5pWP6Lev5b6E44CBV2luZG93cyDnlKjmiLflkI3lkozorqHnrpfmnLrlkI0=
REM @diagui 0027 5LiN5Lya5aSN5Yi25a6M5pW0IE1FTU9SWS5ETVA=
REM @diagui 0024 57O757uf44CB5pi+5Y2h44CB6L+b56iL5ZKMIGR4ZGlhZyDkv6Hmga8=
REM @diagui 0026 5LiN5Lya5LiK5Lyg5paH5Lu2
REM @diagui 0020 5pyA6L+RIDEg5bCP5pe255qEIFdpbmRvd3Mg5bqU55So56iL5bqP5ZKM57O757uf5bSp5rqD5LqL5Lu2
REM @diagui 0023 5Yy56YWN55qE6L+R5pyf55So5oi35oCB5bSp5rqDIGR1bXAg5ZKMIFdFUiDmiqXlkYo=
REM @diagui 0029 546w5Zyo5byA5aeL5pS26ZuG5ZCX77yf
