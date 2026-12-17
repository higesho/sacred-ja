@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul
cd /d "%~dp0"
set O=..\build\release
set OUT=..\build\winmm.dll
set DEF=
set EXTRA=
if "%1"=="test" (
  set O=..\build\test
  set OUT=..\build\test\winmm.dll
  set DEF=/DSGJP_TEST
  set EXTRA=test.c
)
if "%1"=="smoke" (
  set O=..\build\smoke
  set OUT=..\build\smoke\winmm.dll
  set DEF=/DSGJP_SMOKE
  set EXTRA=test.c
)
if not exist ..\build mkdir ..\build
if not exist %O% mkdir %O%
rc /nologo /fo %O%\sgjp.res sgjp.rc || exit /b 1
cl /nologo /O2 /MT /W3 /utf-8 /LD /D_CRT_SECURE_NO_WARNINGS %DEF% /Fo%O%\ proxy.c sgjp.c %EXTRA% %O%\sgjp.res /Fe%OUT% /link /DEF:winmm.def kernel32.lib user32.lib gdi32.lib dxguid.lib || exit /b 1
