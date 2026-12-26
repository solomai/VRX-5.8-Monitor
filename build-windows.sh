#!/usr/bin/env bash
# Builds VRX for Windows x64. Run on Ubuntu: bash build-windows.sh
# Result: build/windows/vrx-5.8-monitor-windows-x64.exe, the installer, nothing else is needed.
# The script tells which packages are missing. The first run downloads the rest, so it takes long.
exec python3 "$(dirname "$0")/tools/dev.py" package windows
