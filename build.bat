@echo off
setlocal EnableExtensions
cd /d "%~dp0"

if "%VICEHOOK_SDK%"=="" set "VICEHOOK_SDK=H:\XCL\Kerosene\sdk\vicehook"

where cl >nul 2>&1
if not errorlevel 1 goto have_cl
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vswhere
setlocal EnableDelayedExpansion
for /f "usebackq delims=" %%I in (`""!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath"`) do if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
endlocal & set "VCVARS=%VCVARS%"
:no_vswhere
if not defined VCVARS for %%E in (Community Professional Enterprise BuildTools) do (
  if exist "%ProgramFiles%\Microsoft Visual Studio\2022\%%E\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\%%E\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS (
  echo MSVC vcvars64.bat not found.
  exit /b 1
)
call "%VCVARS%" >nul
:have_cl

if not exist build mkdir build
lib /nologo /machine:x64 /def:"%VICEHOOK_SDK%\ViceHook.def" /out:build\ViceHook.lib >nul || exit /b 1

cl /nologo /std:c++17 /O2 /EHsc /MT /LD /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS ^
  /I"E:\vstudio\msvc\Windows Kits\10\Include\10.0.26100.0\winrt" ^
  /I"%VICEHOOK_SDK%\inc" /Isrc /Fobuild\ src\*.cpp ^
  /link /LIBPATH:build ViceHook.lib runtimeobject.lib xinput.lib ole32.lib kernel32.lib user32.lib /OUT:build\ImpulseTriggers.asi
exit /b %errorlevel%
