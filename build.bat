@echo off
setlocal

set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :fallback_vs
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call :try_vcvars "%%i\VC\Auxiliary\Build\vcvars64.bat"

:fallback_vs
call :try_vcvars "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call :try_vcvars "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
call :try_vcvars "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
call :try_vcvars "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
call :try_vcvars "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"

if defined VCVARS goto :found_vs
echo [ERROR] Visual Studio C++ Build Tools (x64) not found.
echo         Install "Desktop development with C++" via Visual Studio Installer.
exit /b 1

:found_vs
call "%VCVARS%" >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize MSVC x64 environment.
    exit /b 1
)

cd /d "%~dp0"
cl.exe /nologo /utf-8 /O2 /GL /std:c++20 /EHsc /MT /W3 /DUNICODE /D_UNICODE ^
    src\main.cpp ^
    /Fe:HyperChat.exe ^
    /link /LTCG /SUBSYSTEM:WINDOWS ^
    user32.lib gdi32.lib gdiplus.lib dwmapi.lib winhttp.lib shell32.lib comdlg32.lib dxgi.lib ole32.lib advapi32.lib psapi.lib windowscodecs.lib winmm.lib uuid.lib
if errorlevel 1 (
    echo [ERROR] Compilation failed.
    exit /b 1
)

del /q main.obj 2>nul
echo [OK] Built HyperChat.exe successfully!
dir HyperChat.exe
exit /b 0

:try_vcvars
if defined VCVARS exit /b 0
if exist "%~1" set "VCVARS=%~1"
exit /b 0
