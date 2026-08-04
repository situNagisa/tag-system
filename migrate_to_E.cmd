@echo off
setlocal
rem Full project sync C: -> E:\project\taglens, then start the server there.
rem DOUBLE-CLICK THIS YOURSELF: your processes can write to E:, the
rem assistant's cannot (DLP policy). Safe to re-run any time to sync updates.

set SRC=C:\Users\JDHC\projects\taglens
set DST=E:\project\taglens

echo Stopping any running taglens server...
taskkill /F /IM taglens_server.exe >nul 2>&1

echo Syncing %SRC%  -^>  %DST% ...
rem /R:1 /W:2 = fail fast instead of the default 1,000,000 retries x 30s,
rem which looks like a frozen window when E: denies the write.
robocopy "%SRC%" "%DST%" /E /R:1 /W:2 /XF start_err.txt migrate_to_E.cmd migrate_log.txt >"%SRC%\migrate_log.txt" 2>&1
set RC=%ERRORLEVEL%
echo robocopy exit code: %RC% >>"%SRC%\migrate_log.txt"
if %RC% GEQ 8 (
  echo.
  echo SYNC FAILED - E: refused the write or files are locked.
  echo Details saved to migrate_log.txt next to this script.
  echo Tip: try creating the folder E:\project\taglens manually in
  echo Explorer first, then run this script again. If that also fails,
  echo the DLP policy blocks exports to E: and IT must whitelist it.
  pause
  exit /b 1
)

echo Sync OK. Starting server from %DST% ...
start "" "%DST%\start_taglens.cmd"
exit /b 0
