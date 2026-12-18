@echo off
rem Mesh Chat launcher: local web server + browser to the real serial client.
rem Web Serial needs a secure context (http://localhost), file:// will not work.
setlocal
title Mesh Chat launcher
set "ROOT=%~dp0"
set "URL=http://localhost:5500/?mock=0"

set "PY=%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe"
if exist "%PY%" goto :serve_dsh
where py >nul 2>nul && goto :serve_py
where python >nul 2>nul && goto :serve_python
echo Python not found. Install Python 3 or see docs/INSTRUCTIONS.md section 5.1
pause
exit /b 1

:serve_dsh
start "MeshChat server" /min "%PY%" -m http.server 5500 --directory "%ROOT%web"
goto :opened

:serve_py
start "MeshChat server" /min py -3 -m http.server 5500 --directory "%ROOT%web"
goto :opened

:serve_python
start "MeshChat server" /min python -m http.server 5500 --directory "%ROOT%web"

:opened
timeout /t 1 /nobreak >nul 2>nul
start "" "%URL%"
echo Server started in a minimized window. Browser: %URL%
echo Mock (no boards): http://localhost:5500/
echo Close the minimized "MeshChat server" window to stop the server.
pause
