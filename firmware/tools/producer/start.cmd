@echo off
cd /d "%~dp0"
where node >nul 2>&1 || (echo Install Node.js 22 or newer & goto fail)
if not exist ".venv\Scripts\python.exe" python -m venv .venv || goto fail
.venv\Scripts\python.exe -c "import numpy,av,serial.tools.list_ports" 2>nul || .venv\Scripts\python.exe -m pip install numpy av==18.1.1 pyserial || goto fail
.venv\Scripts\python.exe -u bridge.py %*
if errorlevel 1 goto fail
exit /b 0
:fail
pause
exit /b 1
