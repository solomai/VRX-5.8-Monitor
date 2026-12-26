#!/usr/bin/env bash
# Builds VRX for Ubuntu 24.04 x64. Run on Ubuntu or in WSL: bash build-ubuntu.sh
# Result: build/ubuntu/vrx-5.8-monitor-ubuntu-x64.deb, install with: sudo apt install ./build/ubuntu/vrx-5.8-monitor-ubuntu-x64.deb
# The script tells which packages are missing. The first run downloads the rest, so it takes long.
exec python3 "$(dirname "$0")/tools/dev.py" package ubuntu
