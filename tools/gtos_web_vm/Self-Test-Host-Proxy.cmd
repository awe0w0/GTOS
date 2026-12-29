@echo off
setlocal
if not defined HTTPS_PROXY (
    echo Set HTTPS_PROXY to a trusted http://IPv4:port in this session before running this test.
    echo For interactive browsing without that setting, run Start-Host-Proxy.cmd instead.
    if not defined GTOS_BATCH pause
    exit /b 2
)
set "GTOS_HOST_PROXY=1"
call "%~dp0Self-Test.cmd"
exit /b %errorlevel%
