@echo off
chcp 65001 >nul
rem 无 cmake 兜底：直接 g++ 一把梭（ucrt64 g++ 16+，支持 -std=c++26）。
rem 用法: build.cmd            两个 exe 都构建
setlocal
cd /d "%~dp0"
set "PATH=%TMP%\msys64\ucrt64\bin;%PATH%"
if not exist build mkdir build

set FLAGS=-std=c++26 -fcontracts -freflection -O2 -static -Iinclude
set APPSRC=src/http.cpp src/proc.cpp src/sync.cpp

echo [1/2] taglens_server.exe ...
g++ %FLAGS% src/main.cpp %APPSRC% -o build/taglens_server.exe -lstdc++exp -lws2_32 -lshell32 || goto :err

echo [2/2] taglens_tests.exe ...
g++ %FLAGS% tests/tests.cpp %APPSRC% -o build/taglens_tests.exe -lstdc++exp -lws2_32 || goto :err

echo.
echo BUILD OK. 跑一下测试:
build\taglens_tests.exe || goto :err
exit /b 0

:err
echo.
echo BUILD/TEST FAILED (exit %ERRORLEVEL%)
exit /b 1
