@echo off
rem Starts the room sensor dashboard (values, graphs, firmware updates) and
rem opens it in the browser. Keep this window open while you use it; closing it
rem stops the dashboard and its recording.
title Room sensors dashboard
cd /d "%~dp0"

where python >nul 2>nul
if errorlevel 1 (
    echo Python was not found. Install Python 3 from https://www.python.org and tick "Add python.exe to PATH".
    pause
    exit /b 1
)

python tools\sensorboard.py %*
if errorlevel 1 pause
