@echo off
rem Local web server for the web client (serves this web\ folder).
rem Web Serial needs a secure context (http://localhost), file:// will not work.
rem Python is resolved from PATH first (py -3, then python);
rem the DSH bundled python is only a fallback for this machine.
setlocal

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
echo Serving http://localhost:5500/  (Ctrl+C to stop)
%PYCMD% -m http.server 5500 --directory "%~dp0."
pause
