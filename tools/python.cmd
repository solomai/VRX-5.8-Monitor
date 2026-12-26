@echo off
rem Finds Python and runs a script with it: python.cmd SCRIPT [parameters]. build-*.cmd and tests\env\windows call it.
rem At the end waits for a key, so the window does not vanish after a double click. Does not wait if the CI variable is set.
setlocal
set "PY="
for %%p in ("py -3" "python") do if not defined PY %%~p -c "import sys; sys.exit(sys.version_info < (3, 10))" >nul 2>&1 && set "PY=%%~p"
if not defined PY goto missing
%PY% %*
set "CODE=%ERRORLEVEL%"
goto finish
:missing
chcp 65001 >nul
echo Python 3.10 or newer is needed: https://www.python.org/downloads/windows/
set "CODE=1"
:finish
echo.
if not defined CI pause
exit /b %CODE%
