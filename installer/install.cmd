@echo off
setlocal
set "SRC=%~dp0..\build\Release"
set "APP=%LOCALAPPDATA%\Programs\LiveProg Studio"
set "LNK=%APPDATA%\Microsoft\Windows\Start Menu\Programs\LiveProg Studio.lnk"
set "REG=HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\LiveProgStudio"

if not exist "%SRC%\LiveProgStudio.exe" (
  echo [error] "%SRC%\LiveProgStudio.exe" not found.
  echo         Build the app first:  cmake --build build --config Release
  exit /b 1
)
if not exist "%SRC%\scripts\Liveprog" (
  echo [error] "%SRC%\scripts\Liveprog" not found. Rebuild to copy the scripts.
  exit /b 1
)
if not exist "%SRC%\lp_dsp_api.h" (
  echo [error] "%SRC%\lp_dsp_api.h" not found. Rebuild the app to copy the C++ DSP SDK.
  exit /b 1
)

taskkill /f /im LiveProgStudio.exe >nul 2>&1
if not exist "%APP%" mkdir "%APP%" || exit /b 1

copy /y "%SRC%\LiveProgStudio.exe" "%APP%\" >nul || exit /b 1
copy /y "%SRC%\lp_dsp_api.h" "%APP%\" >nul || exit /b 1
if not exist "%APP%\scripts" mkdir "%APP%\scripts"
xcopy /e /i /y /q "%SRC%\scripts" "%APP%\scripts" >nul || exit /b 1
copy /y "%~dp0uninstall.cmd" "%APP%\uninstall.cmd" >nul

cscript //nologo "%~dp0make_shortcut.vbs" "%APP%\LiveProgStudio.exe" "%LNK%" "%APP%" "%APP%\LiveProgStudio.exe"

reg add "%REG%" /v DisplayName     /t REG_SZ /d "LiveProg Studio" /f >nul
reg add "%REG%" /v DisplayVersion  /t REG_SZ /d "0.1.0" /f >nul
reg add "%REG%" /v Publisher       /t REG_SZ /d "LiveProg Studio" /f >nul
reg add "%REG%" /v InstallLocation /t REG_SZ /d "%APP%" /f >nul
reg add "%REG%" /v DisplayIcon     /t REG_SZ /d "%APP%\LiveProgStudio.exe" /f >nul
reg add "%REG%" /v UninstallString /t REG_SZ /d "\"%APP%\uninstall.cmd\"" /f >nul
reg add "%REG%" /v NoModify        /t REG_DWORD /d 1 /f >nul
reg add "%REG%" /v NoRepair        /t REG_DWORD /d 1 /f >nul

echo Installed: "%APP%\LiveProgStudio.exe"
echo Start Menu shortcut: "%LNK%"
endlocal
