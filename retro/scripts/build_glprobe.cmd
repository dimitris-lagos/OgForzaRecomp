@echo off
rem Build glprobe.exe (x86, no C runtime, subsystem 5.01: runs on Windows XP).
rem Usage: build_glprobe.cmd <output folder>
setlocal
if "%~1"=="" (
  echo usage: build_glprobe.cmd ^<output folder^>
  exit /b 2
)
set "OUT=%~1"
if not exist "%OUT%" mkdir "%OUT%"
rem MSYS shells drop variables with parentheses: fall back to the usual location.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%SystemDrive%\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`call "%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo Visual Studio not found
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul 2>&1 || exit /b 1
cl /nologo /c /O1 /GS- /W4 /Fo"%OUT%\glprobe.obj" "%~dp0glprobe.c" || exit /b 1
link /nologo /NODEFAULTLIB /ENTRY:start /SUBSYSTEM:WINDOWS,5.01 /OUT:"%OUT%\glprobe.exe" ^
  "%OUT%\glprobe.obj" kernel32.lib user32.lib gdi32.lib opengl32.lib || exit /b 1
echo built "%OUT%\glprobe.exe"
