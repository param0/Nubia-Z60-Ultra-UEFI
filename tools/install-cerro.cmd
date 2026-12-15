@echo off
setlocal
set "DIR=%~dp0"
where python >nul 2>&1 && (python "%DIR%install-cerro.py" %* & goto :done)
where py >nul 2>&1 && (py -3 "%DIR%install-cerro.py" %* & goto :done)
echo Error: Python 3 is required. Download it from https://www.python.org/
:done
pause
