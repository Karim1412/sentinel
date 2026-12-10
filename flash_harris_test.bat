@echo off
cd /d "%~dp0"
if "%~1"=="" (echo Usage: flash_harris_test.bat COM6& exit /b 1)
if not exist ".venv\Scripts\python.exe" (echo Run setup_windows.bat first.& exit /b 1)
".venv\Scripts\python.exe" markaz\flash.py --role haris_link_test --port "%~1"
