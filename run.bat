@echo off
rem run.bat - start the KrakenSDR v2 stack on Windows (what run.sh is on
rem Linux): Heimdall and the KrakenSDR DoA client with their dashboards, the
rem client after Heimdall's phase calibration has converged. All options of
rem krakensdr.exe pass through, e.g.:
rem   run.bat                 start (Windows Terminal split, else two windows)
rem   run.bat stop            stop everything
rem   run.bat --headless      no dashboards, logs in logs\
rem   run.bat --help          all options (--wideband, --kerberos, ...)
rem Changed in the Dreikor17 fork (2026-11-29): a USB GPS starts with the stack -
rem the GPS bridge (gps.bat, windows\gps_bridge.ps1) in a minimized window, quiet
rem when one already runs or no GPS answers; run.bat stop stops it too.
rem set KRAKEN_NO_GPS=1 to leave it out.
cd /d "%~dp0"
if not exist "%~dp0krakensdr.exe" (
    echo krakensdr.exe not found - build the suite first with build_windows.bat
    pause
    exit /b 1
)
if not exist "%~dp0windows\gps_bridge.ps1" goto :run
if /i "%~1"=="stop" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0windows\gps_bridge.ps1" -Stop
    goto :run
)
if /i "%~1"=="--help" goto :run
if "%KRAKEN_NO_GPS%"=="1" goto :run
start "KrakenSDR GPS" /min powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0windows\gps_bridge.ps1" -Auto
:run
"%~dp0krakensdr.exe" %*
if errorlevel 1 pause
