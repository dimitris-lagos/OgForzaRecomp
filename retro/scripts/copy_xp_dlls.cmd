@echo off
rem Copy the Windows XP system DLLs that pe_imports_check.py compares an exe
rem against into an "xpdlls" folder next to this script (or into the folder
rem given as the first argument). Run it on the XP machine by double-click.
rem Only reads from system32; nothing in Windows is changed.
setlocal
set "DEST=%~1"
if "%DEST%"=="" set "DEST=%~dp0xpdlls"
if not exist "%DEST%" mkdir "%DEST%"
set "SRC=%SystemRoot%\system32"
set COPIED=0
set MISSING=
for %%F in (kernel32.dll user32.dll gdi32.dll advapi32.dll ole32.dll oleaut32.dll shell32.dll comdlg32.dll comctl32.dll winmm.dll opengl32.dll dbghelp.dll pdh.dll d3d9.dll dsound.dll ws2_32.dll ntdll.dll msvcrt.dll version.dll setupapi.dll hid.dll xinput1_3.dll d3dx9_43.dll psapi.dll) do (
    if exist "%SRC%\%%F" (
        copy /y "%SRC%\%%F" "%DEST%\" >nul
        set /a COPIED+=1
    ) else (
        call set "MISSING=%%MISSING%% %%F"
    )
)
rem comctl32 version 6 lives in WinSxS (programs with a manifest get it)
for /d %%D in ("%SystemRoot%\WinSxS\x86_Microsoft.Windows.Common-Controls_6595b64144ccf1df_6.0.*") do (
    if exist "%%D\comctl32.dll" copy /y "%%D\comctl32.dll" "%DEST%\comctl32_v6.dll" >nul
)
ver > "%DEST%\winver.txt"
echo Copied %COPIED% DLLs to "%DEST%".
if not "%MISSING%"=="" echo Not present on this PC:%MISSING%
echo Done.
pause
