@echo off
setlocal
chcp 65001 >nul
set "CHECK=import sys; sys.exit(sys.version_info < (3, 8))"
set "PY=py -3"
%PY% -c "%CHECK%" >nul 2>&1 && goto run
set "PY=python"
%PY% -c "%CHECK%" >nul 2>&1 && goto run
set PY="%USERPROFILE%\cerro-install\python\python.exe"
%PY% -c "%CHECK%" >nul 2>&1 && goto run
echo Python 3 is required: https://www.python.org/downloads/
echo Or start install-cerro.cmd and choose 4: it does the same and downloads Python itself.
pause
exit /b 1

:run
%PY% "%~dp0sync-patchlevel.py" %*
pause
