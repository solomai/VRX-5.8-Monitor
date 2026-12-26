@echo off
rem Is the PC ready to build: Python, git, disk space, tools. Changes nothing.
call "%~dp0..\..\..\tools\python.cmd" "%~dp0..\env.py" build-tools
