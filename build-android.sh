#!/usr/bin/env bash
# Builds VRX for Android arm64. Run on Ubuntu: bash build-android.sh
# Result: build/android/vrx-5.8-monitor-android-arm64.apk, a file to install on a phone, signed with a test key.
# The script tells which packages are missing. The first run downloads the rest, so it takes long.
exec python3 "$(dirname "$0")/tools/dev.py" package android
