@echo off
setlocal
cd /d "%~dp0"

rem If a taglens is already answering, do not start a second one.
curl -s --max-time 2 -o nul http://127.0.0.1:8787/api/state
if %ERRORLEVEL%==0 (
  echo.
  echo taglens is ALREADY RUNNING.
  echo Just open this in your browser:  http://127.0.0.1:8787
  echo.
  pause
  exit /b 0
)

echo Starting taglens server... keep this window open.
echo If it fails, the error is saved to start_err.txt
echo.
"%~dp0build\taglens_server.exe" --port 8787 --db "%~dp0taglens_data.json" --web "%~dp0web" 2>"%~dp0start_err.txt"

echo.
echo Server exited with code %ERRORLEVEL%.
if exist "%~dp0start_err.txt" type "%~dp0start_err.txt"
pause
