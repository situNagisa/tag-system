@echo off
chcp 65001 >nul
rem 启动 taglens 任务管理器：起本地服务 + 打开 Edge 应用窗口。
rem 服务已在跑的话只开窗口，不会重复启动。
setlocal
cd /d "%~dp0"
set "URL=http://127.0.0.1:8787"

rem If a taglens is already answering, do not start a second one.
curl -s --max-time 2 -o nul %URL%/api/state
if %ERRORLEVEL%==0 (
  echo taglens 已在运行，直接打开窗口。
  goto :open
)

echo 启动 taglens 服务... 保持此窗口开启（关掉它服务就停了）。
echo 若启动失败，错误保存在 start_err.txt
start "" /b "%~dp0build\taglens_server.exe" --port 8787 ^
  --db "%~dp0taglens_data.json" --tasks "%~dp0taglens_tasks.json" ^
  --config "%~dp0taglens_config.json" --web "%~dp0web" 2>"%~dp0start_err.txt"

rem 等服务应答（最多 ~10 秒）
for /l %%i in (1,1,20) do (
  curl -s --max-time 1 -o nul %URL%/api/state && goto :open
  ping -n 2 127.0.0.1 > nul
)
echo.
echo 服务没有起来。错误信息:
if exist "%~dp0start_err.txt" type "%~dp0start_err.txt"
pause
exit /b 1

:open
rem Edge 应用模式 = 独立窗口无浏览器边框
where msedge >nul 2>nul && (
  start "" msedge --app=%URL%
  goto :done
)
if exist "%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe" (
  start "" "%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe" --app=%URL%
  goto :done
)
if exist "%ProgramFiles%\Microsoft\Edge\Application\msedge.exe" (
  start "" "%ProgramFiles%\Microsoft\Edge\Application\msedge.exe" --app=%URL%
  goto :done
)
rem 没找到 Edge 就用默认浏览器
start "" %URL%

:done
echo taglens 窗口已打开（%URL%）。此窗口负责跑服务，最小化即可。
