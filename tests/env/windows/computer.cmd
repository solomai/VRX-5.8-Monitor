@echo off
rem Does the PC keep up: CPU, video encoder and graphics card on a synthetic signal. No adapter needed, takes half a minute.
call "%~dp0..\..\..\tools\python.cmd" "%~dp0..\env.py" computer
