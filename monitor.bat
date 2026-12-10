@echo off
cd /d "%~dp0"
if "%~1"=="" (echo Usage: monitor.bat COM7& exit /b 1)
".venv\Scripts\python.exe" -m platformio device monitor --port "%~1" --baud 115200
