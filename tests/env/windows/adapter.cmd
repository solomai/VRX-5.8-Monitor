@echo off
rem Is the adapter ready: driver, USB 3 port, losses at 40 MS/s. No transmitter needed, takes half a minute. VRX must be closed.
call "%~dp0..\..\..\tools\python.cmd" "%~dp0..\env.py" adapter
