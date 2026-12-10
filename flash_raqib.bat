@echo off
cd /d "%~dp0"
if "%~1"=="" (echo Usage: flash_raqib.bat COM7& exit /b 1)
".venv\Scripts\python.exe" flash_node.py --role raqib --port "%~1"
