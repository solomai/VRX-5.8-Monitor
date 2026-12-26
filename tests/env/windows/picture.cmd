@echo off
rem Live picture: channel, latency, losses. Turn on the transmitter and close VRX, takes half a minute.
call "%~dp0..\..\..\tools\python.cmd" "%~dp0..\env.py" picture
