@echo off
rem Mesh Chat launcher: local web server + browser to the real serial client.
rem Web Serial needs a secure context (http://localhost), file:// will not work.
rem Python is resolved from PATH first (py -3, then python);
rem the DSH bundled python is only a fallback for this machine.
setlocal
title Mesh Chat launcher
set "ROOT=%~dp0"
set "URL=http://localhost:5500/?mock=0"

set "PYCMD="
py -3 --version >nul 2>nul && set "PYCMD=py -3"
if not defined PYCMD python --version >nul 2>nul && set "PYCMD=python"
if not defined PYCMD if exist "%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe" set "PYCMD="%USERPROFILE%\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe""
if not defined PYCMD (
    echo Python not found in PATH. Install Python 3 ^(python.org, "Add to PATH"^) and retry.
    echo See docs/INSTRUCTIONS.md section 5.1
    pause
    exit /b 1
)

echo Using %PYCMD%
start "MeshChat server" /min %PYCMD% -m http.server 5500 --directory "%ROOT%web"
timeout /t 1 /nobreak >nul 2>nul
start "" "%URL%"
echo Server started in a minimized window. Browser: %URL%
echo Mock (no boards): http://localhost:5500/
echo Close the minimized "MeshChat server" window to stop the server.
pause
