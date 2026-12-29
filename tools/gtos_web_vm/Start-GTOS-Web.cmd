@echo off
setlocal
cd /d "%~dp0" || exit /b 1
set "TCL_LIBRARY=%CD%\runtime\windows\tcl\tcl8.6"
set "TK_LIBRARY=%CD%\runtime\windows\tcl\tk8.6"
start "" "runtime\windows\pythonw.exe" -I -B -X utf8 "tools\launcher.py" show
