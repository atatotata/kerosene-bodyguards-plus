@echo off
rem Builds BodyguardsPlus.asi, a standalone bodyguard addon for stock Kerosene.
rem Needs Kerosene's addon header (ABI 1.1) and the ViceHook SDK. Override with
rem KEROSENE_INCLUDE and VICEHOOK_SDK if your trees live somewhere else.
setlocal
cd /d "%~dp0"
echo %CMDCMDLINE% | findstr /I /C:"/c " >nul && set "PAUSE_AT_END=1"
if "%KEROSENE_INCLUDE%"=="" set "KEROSENE_INCLUDE=C:\TMP\opencode\kerosene-pr-mapesp\include"
if "%VICEHOOK_SDK%"=="" set "VICEHOOK_SDK=C:\TMP\opencode\kerosene-0110\sdk\vicehook"
where cl >nul 2>&1 && goto have_cl
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vswhere
setlocal EnableDelayedExpansion
for /f "usebackq delims=" %%I in (`""!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath"`) do if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
endlocal & set "VCVARS=%VCVARS%"
:no_vswhere
if not defined VCVARS (echo Visual Studio's C++ compiler was not found: install "Desktop development with C++", or run this from an x64 Native Tools prompt. & goto fail)
call "%VCVARS%" >nul
where cl >nul 2>&1 || (echo cl.exe is still not available. & goto fail)
:have_cl
if not exist "%KEROSENE_INCLUDE%\kerosene_addon.h" (echo Can't find %KEROSENE_INCLUDE%\kerosene_addon.h & goto fail)
if not exist "%VICEHOOK_SDK%\inc\natives.h" (echo Can't find %VICEHOOK_SDK%\inc\natives.h & goto fail)
if not exist build mkdir build
set "VHLIBDIR="
if exist "%VICEHOOK_SDK%\ViceHook.lib" set "VHLIBDIR=%VICEHOOK_SDK%"
if exist "%VICEHOOK_SDK%\lib\ViceHook.lib" set "VHLIBDIR=%VICEHOOK_SDK%\lib"
if defined VHLIBDIR goto have_lib
lib /nologo /machine:x64 /def:"%VICEHOOK_SDK%\ViceHook.def" /out:build\ViceHook.lib >nul || goto fail
set "VHLIBDIR=%CD%\build"
:have_lib
cl /nologo /std:c++17 /O2 /W4 /EHsc /MT /LD /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%KEROSENE_INCLUDE%" /I"%VICEHOOK_SDK%\inc" /Isrc /Fobuild\ src\bodyguardsplus.cpp /Fe:build\BodyguardsPlus.asi /link /NOLOGO /LIBPATH:"%VHLIBDIR%" ViceHook.lib user32.lib
if errorlevel 1 goto fail
del build\BodyguardsPlus.exp build\BodyguardsPlus.lib 2>nul
echo Built build\BodyguardsPlus.asi
goto done
:fail
echo Build stopped.
set "FAILED=1"
:done
if defined PAUSE_AT_END pause
if defined FAILED exit /b 1
exit /b 0
