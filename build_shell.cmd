@echo off
rem Build taglens_shell.exe (WebView2 dual-view host). Flags mirror build.cmd.
setlocal
cd /d "%~dp0"
set "PATH=%TMP%\msys64\ucrt64\bin;%PATH%"
if not exist build mkdir build

echo [1/2] taglens_shell.exe ...
g++ -std=c++26 -fcontracts -freflection -O2 -static -Iinclude -municode -mwindows src/shell.cpp -o build/taglens_shell.exe -lstdc++exp -lole32 -loleaut32 -luuid -lws2_32 -lshell32 -lgdi32 -luser32 || goto :err

echo [2/2] copy WebView2Loader.dll ...
copy /y third_party\webview2\WebView2Loader.dll build\ >nul || goto :err

echo BUILD OK: build\taglens_shell.exe
exit /b 0

:err
echo BUILD FAILED (exit %ERRORLEVEL%)
exit /b 1
