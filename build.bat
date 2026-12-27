@echo off
chcp 65001 >nul
setlocal

echo ============================================
echo   NetOffGuard 断网关机助手 - 原生版一键编译
echo   产物：零 .NET 依赖，Win7~Win11 + Server 通用
echo ============================================
echo.

set "VC=C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Tools\MSVC\14.29.30133"
set "SDK=C:\Program Files (x86)\Windows Kits\10"
set "VER=10.0.19041.0"

if not exist "%VC%\bin\Hostx86\x86\cl.exe" (
    echo [错误] 找不到 MSVC 编译器，请确认 VS2019 已安装，或修改上方 VC/SDK/VER 路径。
    pause & exit /b 1
)

REM 中文路径会导致 rc.exe 编译失败，统一复制到纯英文路径 C:\nbuild
set "BLD=C:\nbuild"
if not exist "%BLD%" mkdir "%BLD%"
copy /Y "%~dp0main.cpp"       "%BLD%\" >nul
copy /Y "%~dp0resource.h"     "%BLD%\" >nul
copy /Y "%~dp0app.rc"         "%BLD%\" >nul
copy /Y "%~dp0app.ico"        "%BLD%\" >nul
copy /Y "%~dp0qrcode.jpg"     "%BLD%\" >nul

set "INCLUDE=%VC%\include;%SDK%\Include\%VER%\ucrt;%SDK%\Include\%VER%\shared;%SDK%\Include\%VER%\um"
set "LIB=%VC%\lib\x86;%SDK%\Lib\%VER%\ucrt\x86;%SDK%\Lib\%VER%\um\x86"
cd /d "%BLD%"

echo [1/3] 编译资源...
"%SDK%\bin\%VER%\x86\rc.exe" /fo "%BLD%\app.res" "%BLD%\app.rc"
if errorlevel 1 ( echo [失败] 资源编译失败 & pause & exit /b 1 )

echo [2/3] 编译源码（静态 CRT /MT）...
"%VC%\bin\Hostx86\x86\cl.exe" /MT /EHsc /utf-8 /nologo /c "%BLD%\main.cpp"
if errorlevel 1 ( echo [失败] 源码编译失败 & pause & exit /b 1 )

echo [3/3] 链接...
"%VC%\bin\Hostx86\x86\link.exe" /nologo /SUBSYSTEM:WINDOWS /MACHINE:X86 /OUT:"%BLD%\NetOffGuardNative.exe" "%BLD%\main.obj" "%BLD%\app.res" kernel32.lib user32.lib gdi32.lib msimg32.lib shell32.lib advapi32.lib iphlpapi.lib ws2_32.lib ole32.lib oleaut32.lib comctl32.lib
if errorlevel 1 ( echo [失败] 链接失败 & pause & exit /b 1 )

copy /Y "%BLD%\NetOffGuardNative.exe" "%~dp0NetOffGuard.exe" >nul
if errorlevel 1 ( echo [失败] 复制产物失败 & pause & exit /b 1 )

echo.
echo [成功] 已生成：%~dp0NetOffGuard.exe
echo.
pause
