@echo off
setlocal
cd /d "%~dp0"

set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo [!] vcvars64.bat not found
  exit /b 1
)
call "%VCVARS%" >nul || exit /b 1

if not exist bin mkdir bin
if not exist obj mkdir obj

set "OUTNAME=%~1"
if "%OUTNAME%"=="" set "OUTNAME=cmcheat.dll"

set "CFLAGS=/nologo /std:c++17 /O2 /EHa /W3 /MT /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Brepro /I ref\imgui /I ref\imgui\backends /I ref\minhook\include /I ref\minhook\src /I ref\minhook\src\hde /Fo:obj\"
set "LFLAGS=/Brepro /incremental:no /DLL"

echo [*] compiling cmcheat.dll
cl %CFLAGS% /LD ^
  src\cheat.cpp ^
  ref\imgui\imgui.cpp ^
  ref\imgui\imgui_draw.cpp ^
  ref\imgui\imgui_tables.cpp ^
  ref\imgui\imgui_widgets.cpp ^
  ref\imgui\backends\imgui_impl_dx11.cpp ^
  ref\minhook\src\hook.c ref\minhook\src\trampoline.c ref\minhook\src\buffer.c ^
  ref\minhook\src\hde\hde64.c ref\minhook\src\hde\hde32.c ^
  /Fe:bin\%OUTNAME% /link %LFLAGS% d3d11.lib dxgi.lib d3dcompiler.lib || goto :fail

echo.
echo [+] built -^> bin\%OUTNAME%
exit /b 0

:fail
echo.
echo [!] build failed
exit /b 1
