@echo off
setlocal
cd /d "%~dp0" || exit /b 1
set "TCL_LIBRARY=%CD%\runtime\windows\tcl\tcl8.6"
set "TK_LIBRARY=%CD%\runtime\windows\tcl\tk8.6"
"runtime\windows\python.exe" -I -B -X utf8 "tools\launcher.py" check
set "result=%errorlevel%"
if not defined GTOS_BATCH pause
exit /b %result%
