@echo off
rem Installs LibreCodecs for everyone who uses this computer. Windows asks for permission.
setlocal
if not exist "%~dp0librecodecs.dll" (
    echo Please extract the whole archive first, and start install.cmd from the new folder.
    echo.
    pause
    exit /b 1
)
"%~dp0lcctl.exe" install --all-users
set result=%errorlevel%
echo.
pause
exit /b %result%
