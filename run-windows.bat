@echo off
rem Start VolvoYouTube on Windows. First run:  python build.py setup
cd /d "%~dp0"
python build.py win %*
if errorlevel 1 pause
