@echo off
setlocal
set "APP=%LOCALAPPDATA%\Programs\LiveProg Studio"
set "LNK=%APPDATA%\Microsoft\Windows\Start Menu\Programs\LiveProg Studio.lnk"
set "REG=HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\LiveProgStudio"

taskkill /f /im LiveProgStudio.exe >nul 2>&1
reg delete "%REG%" /f >nul 2>&1
if exist "%LNK%" del /q "%LNK%"
if exist "%USERPROFILE%\Desktop\LiveProg Studio.lnk" del /q "%USERPROFILE%\Desktop\LiveProg Studio.lnk"

echo Removing LiveProg Studio...
start "" /b cmd /c "ping -n 3 127.0.0.1 >nul & rmdir /s /q "%APP%""
endlocal
