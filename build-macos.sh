#!/usr/bin/env bash
# Builds VRX for macOS 14.4+ on Apple silicon. Run on a Mac with Apple silicon: bash build-macos.sh
# Result: build/macos/vrx-5.8-monitor-macos-arm64.dmg, open it and drag the app to Applications.
# Needs Python 3.10+ and Apple's compiler: xcode-select --install. The first run downloads the rest, so it takes long.
exec python3 "$(dirname "$0")/tools/dev.py" package macos
