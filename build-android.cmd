@echo off
rem Builds VRX for Android arm64. Run on Windows, a double click works. On Ubuntu build-android.sh does the same.
rem Result: build\android\vrx-5.8-monitor-android-arm64.apk, a file to install on a phone, signed with a test key.
rem Needs Python 3.10+ and Git. The first run downloads the rest into .tools, so it takes long.
call "%~dp0tools\python.cmd" "%~dp0tools\dev.py" package android
