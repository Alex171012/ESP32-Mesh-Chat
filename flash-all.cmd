@echo off
rem Flash the current firmware to every connected ESP32-C3 board.
rem Boards are detected by USB VID:PID = 303A:1001 (ESP32-C3 native USB).
rem Bluetooth and other system COM ports are ignored.
setlocal EnableDelayedExpansion
title Flash all ESP32-C3 boards
cd /d "%~dp0firmware"

rem --- locate pio ---
set "PIO="
where pio >nul 2>nul && set "PIO=pio"
if not defined PIO if exist "%USERPROFILE%\.platformio\penv\Scripts\pio.exe" set "PIO="%USERPROFILE%\.platformio\penv\Scripts\pio.exe""
if not defined PIO (
    echo PlatformIO not found. Install: pip install platformio
    pause
    exit /b 1
)

rem --- detect ESP32-C3 COM ports (USB\VID_303A&PID_1001 only) ---
set "PORTS="
for /f "usebackq delims=" %%P in (`powershell -NoProfile -ExecutionPolicy Bypass -Command "Get-CimInstance Win32_SerialPort | Where-Object PNPDeviceID -Match 'VID_303A' | Sort-Object DeviceID | Select-Object -ExpandProperty DeviceID"`) do set "PORTS=!PORTS! %%P"

if "%PORTS%"=="" (
    echo No ESP32-C3 boards found ^(USB VID:PID 303A:1001^). Connect boards and retry.
    pause
    exit /b 1
)

echo ESP32-C3 boards found:%PORTS%
set /p GO=Flash latest firmware to all of them? [Y/n]
if /i "%GO%"=="n" exit /b 0
if /i "%GO%"=="no" exit /b 0

echo Building latest firmware...
%PIO% run -e esp32c3 || goto :fail

for %%P in (%PORTS%) do (
    echo === Flashing %%P ===
    %PIO% run -e esp32c3 -t upload --upload-port %%P || goto :fail
)

echo OK: all boards flashed.
pause
exit /b 0

:fail
echo FAILED. See messages above.
pause
exit /b 1
