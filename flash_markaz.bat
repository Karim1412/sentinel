@echo off
cd /d "%~dp0"
if "%~1"=="" (echo Usage: flash_markaz.bat COM5& exit /b 1)
".venv\Scripts\python.exe" flash_node.py --role markaz --port "%~1"
