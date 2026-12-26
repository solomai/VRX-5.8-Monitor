@echo off
rem Builds VRX for Windows x64. Run on Windows, a double click works. On Ubuntu build-windows.sh does the same.
rem Result: build\windows\vrx-5.8-monitor-windows-x64.exe, the installer, nothing else is needed.
rem Needs Python 3.10+ and Git. The first run downloads the rest into .tools, so it takes long.
call "%~dp0tools\python.cmd" "%~dp0tools\dev.py" package windows
