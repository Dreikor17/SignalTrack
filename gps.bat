@echo off
rem gps.bat - a USB GPS for kraken_doa on Windows: serves the GPS's NMEA as gpsd on
rem 127.0.0.1:2947 (windows\gps_bridge.ps1). Added in the Dreikor17 fork; MIT.
rem   gps.bat              find the GPS and serve it (leave the window open)
rem   gps.bat -Port COM5   that port      gps.bat -List   show the COM ports
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0windows\gps_bridge.ps1" %*
if errorlevel 1 pause
