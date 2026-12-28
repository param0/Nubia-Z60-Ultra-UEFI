@echo off
setlocal
chcp 65001 >nul
title Nubia Z60 Ultra - Arch Linux ARM
if not exist "%~dp0install-cerro.py" goto zipped

rem "python" from Microsoft Store is a stub that only opens the store, so every candidate is really started.
set "CHECK=import sys; sys.exit(sys.version_info < (3, 8))"
set "OWN=%USERPROFILE%\cerro-install\python"
set "PY=py -3"
%PY% -c "%CHECK%" >nul 2>&1 && goto run
set "PY=python"
%PY% -c "%CHECK%" >nul 2>&1 && goto run
set PY="%OWN%\python.exe"
if exist "%OWN%\python.exe" %PY% -c "%CHECK%" >nul 2>&1 && goto run

echo Python is not installed, downloading a portable copy from python.org (11 MB)...
set "ARCH=amd64"
set "SUM=91d828c2da3a029b41699e918674a0cb379c02cf20dab9c501306885f837402a"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "ARCH=arm64"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "SUM=cba392bd5c7aed68b26d1b523822cc3d80802c085481dfde79262ebfc7179d26"
if not exist "%OWN%" mkdir "%OWN%"
set "ZIP=%OWN%\python.zip"
curl.exe -fL --retry 5 -o "%ZIP%" "https://www.python.org/ftp/python/3.13.9/python-3.13.9-embed-%ARCH%.zip" || goto nopython
certutil -hashfile "%ZIP%" SHA256 | findstr /i "%SUM%" >nul || goto nopython
tar.exe -xf "%ZIP%" -C "%OWN%" || goto nopython
del "%ZIP%"
%PY% -c "%CHECK%" || goto nopython

:run
%PY% "%~dp0install-cerro.py" %*
set "RC=%ERRORLEVEL%"
echo.
if not defined CERRO_NO_PAUSE pause
exit /b %RC%

:zipped
echo Unpack the whole ZIP archive first, then start tools\install-cerro.cmd from the unpacked folder.
pause
exit /b 1

:nopython
echo.
echo Could not get Python. Install it from https://www.python.org/downloads/ and start this file again.
pause
exit /b 1
