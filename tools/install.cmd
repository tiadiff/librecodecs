@echo off
rem Installs LibreCodecs for everyone who uses this computer. Windows asks for permission.
setlocal
if not exist "%~dp0librecodecs.dll" (
    echo Please extract the whole archive first, and start install.cmd from the new folder.
    echo.
    pause
    exit /b 1
)
echo This adds LibreCodecs to Windows, for everyone who uses this computer:
echo  - its files go to %ProgramW6432%\LibreCodecs
echo  - its decoders are entered in the registry, where programs look for them
echo Windows asks for permission first. To remove LibreCodecs later, use Settings ^> Apps.
echo.
"%~dp0lcctl.exe" install --all-users
set result=%errorlevel%
echo.
pause
exit /b %result%
