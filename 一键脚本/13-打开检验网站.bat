@echo off
chcp 65001 >nul 2>nul
setlocal
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8
cd /d "%~dp0.."
set "WEBROOT=%CD%\03-web-verify"
set "PORT=8000"

echo ============================================
echo   Web Verify Site Launcher
echo ============================================
echo.
echo   Site dir : %WEBROOT%
echo   URL      : http://127.0.0.1:%PORT%/index.html
echo.
echo   Keep this window OPEN (closing it stops the server)
echo   Use 127.0.0.1, NOT localhost (IPv6 may fail)
echo ============================================
echo.

if not exist "%WEBROOT%\index.html" (
    echo [ERROR] index.html not found: %WEBROOT%
    echo         Put this script under the ???? folder.
    echo.
    pause
    exit /b 1
)

set "PYEXE="
if exist "C:\Espressif\tools\python\python.exe" set "PYEXE=C:\Espressif\tools\python\python.exe"
if not defined PYEXE if exist "C:\Users\yyn\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe" set "PYEXE=C:\Users\yyn\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe"
if not defined PYEXE where python >nul 2>nul && set "PYEXE=python"
if not defined PYEXE (
    echo [ERROR] python not found.
    echo         Install Python or edit PYEXE in this script.
    echo.
    pause
    exit /b 1
)

echo [1/2] Python: %PYEXE%
echo [2/2] Starting server on port %PORT% ...
echo.
echo   Browser will open in 2 seconds.
echo   If not, open manually: http://127.0.0.1:%PORT%/index.html
echo.

start "" cmd /c "ping -n 3 127.0.0.1 >nul & start "" http://127.0.0.1:%PORT%/index.html"

"%PYEXE%" -m http.server %PORT% --bind 0.0.0.0 --directory "%WEBROOT%"

echo.
echo ============================================
echo   Server stopped
echo ============================================
pause
