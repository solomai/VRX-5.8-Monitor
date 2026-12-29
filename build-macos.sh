#!/usr/bin/env bash
# Builds VRX for macOS 14.4+ on Apple silicon. Run on a Mac with Apple silicon: bash build-macos.sh
# Result: build/macos/vrx-5.8-monitor-macos-arm64.dmg, open it and drag the app to Applications.
# Needs Apple's compiler, xcode-select --install, and Python 3.10+: the one that comes with the compiler is older. If it is from
# python.org, run its "Install Certificates.command" once, otherwise the downloads fail with a certificate error.
# The first run downloads the rest, so it takes long.
exec python3 "$(dirname "$0")/tools/dev.py" package macos
