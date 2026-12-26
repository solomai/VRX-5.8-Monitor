@echo off
rem Builds VRX for Ubuntu 24.04 x64 in WSL. Run on Windows, a double click works. On Ubuntu build-ubuntu.sh does the same.
rem Result: build\ubuntu\vrx-5.8-monitor-ubuntu-x64.deb, install with: sudo apt install ./vrx-5.8-monitor-ubuntu-x64.deb
rem Needs Python 3.10+ and Ubuntu 24.04 in WSL. The script tells what is missing. The first run downloads the rest, so it takes long.
call "%~dp0tools\python.cmd" "%~dp0tools\dev.py" package ubuntu
