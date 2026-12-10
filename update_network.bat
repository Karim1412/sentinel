@echo off
cd /d "%~dp0"
".venv\Scripts\python.exe" markaz\configure.py --network-only
