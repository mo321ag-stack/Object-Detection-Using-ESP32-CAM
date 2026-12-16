@echo off
REM Universal AI Vision - the website.
REM It serves the built app from frontend/dist, because that starts in about a second
REM instead of the 13 s the Vite dev server needs. If the sources changed, it rebuilds first.
REM For development with live reload run "npm run dev" in the frontend folder instead.
cd /d "%~dp0..\frontend"

set BUILD=fresh
for /f "usebackq delims=" %%i in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0check-build.ps1"`) do set BUILD=%%i

if /i not "%BUILD%"=="stale" goto serve
echo The sources changed - building the website, about 10 seconds...
call npm run build
if errorlevel 1 goto build_failed

:serve
echo.
echo   Website  : http://localhost:5173
echo   Press Ctrl+C to stop the website.
echo.
call npm run preview
exit /b 0

:build_failed
echo The build failed - see the message above.
pause
exit /b 1
