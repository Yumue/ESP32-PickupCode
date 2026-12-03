@echo off
setlocal
set IDF_TOOLS_PATH=C:\Espressif
cd /d D:\ESP32\PickupCode\firmware
if exist build_popup.log del /q build_popup.log
powershell -NoProfile -ExecutionPolicy Bypass -Command "& 'D:\esp\v6.0.3\esp-idf\export.ps1'; idf.py build" > build_popup.log 2>&1
set RC=%ERRORLEVEL%
echo EXITCODE=%RC%>> build_popup.log
exit /b %RC%
