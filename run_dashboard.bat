@echo off
REM Smart Crop-Based Irrigation System - start the web dashboard
cd /d "%~dp0"
set PY=python
where python >nul 2>nul || set PY=py
%PY% --version >nul 2>nul || (
  echo Python was not found. Install Python 3 from https://www.python.org and tick "Add to PATH".
  pause
  exit /b 1
)
%PY% -c "import flask" >nul 2>nul || (
  echo Installing Flask, one time only...
  %PY% -m pip install -r web\requirements.txt
)
echo.
echo Opening http://localhost:5000 ...  Close this window to stop the server.
start "" http://localhost:5000
%PY% web\app.py
pause
