@echo off
setlocal
cd /d "%~dp0"
if not exist ".venv\Scripts\python.exe" (
    echo First follow the setup instructions in python_client\README.md.
    pause
    exit /b 1
)
".venv\Scripts\python.exe" telefon.py
if errorlevel 1 pause
