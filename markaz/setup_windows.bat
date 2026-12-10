@echo off
setlocal
cd /d "%~dp0"
if exist ".venv\Scripts\python.exe" goto install
py -3.12 -m venv .venv
if errorlevel 1 goto failed
:install
".venv\Scripts\python.exe" -m pip install -r requirements.txt
if errorlevel 1 goto failed
echo Setup ready. Run configure_markaz.bat next.
exit /b 0
:failed
echo Setup failed. Python 3.12 x64 is required. Read the error above.
exit /b 1
