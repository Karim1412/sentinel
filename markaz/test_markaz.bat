@echo off
cd /d "%~dp0"
if "%~1"=="" (echo Usage: test_markaz.bat COM5& exit /b 1)
".venv\Scripts\python.exe" serial_test.py --port "%~1"
