@echo off
REM Universal AI Vision - the backend (FastAPI on port 8000).
REM The database is migrated first, otherwise a new column would be missing.
cd /d "%~dp0..\backend"
echo Preparing the database...
.venv\Scripts\python.exe -m alembic upgrade head
if errorlevel 1 (
  echo The database migration failed - see the message above.
  pause
  exit /b 1
)
echo.
echo   API      : http://localhost:8000/api/v1/system/health
echo   The AI models load in the background (about 40 s the first time).
echo   Press Ctrl+C to stop the backend.
echo.
.venv\Scripts\python.exe -m uvicorn app.main:app --host 0.0.0.0 --port 8000
