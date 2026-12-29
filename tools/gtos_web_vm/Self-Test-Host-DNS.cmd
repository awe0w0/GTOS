@echo off
setlocal
set GTOS_HOST_MAPPED_DNS=1
call "%~dp0Self-Test.cmd"
exit /b %errorlevel%
