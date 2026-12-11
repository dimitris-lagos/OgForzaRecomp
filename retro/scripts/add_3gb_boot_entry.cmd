@echo off
rem Add a second Windows XP boot entry with a 3 GB user address space.
rem
rem   add_3gb_boot_entry.cmd
rem
rem The current boot entry is copied (bootcfg /copy) and the copy gets
rem "/3GB /USERVA=3030"; the original entry is left as it is and stays the
rem default, so choosing it in the boot menu undoes everything. %SystemDrive%\boot.ini
rem is backed up next to this script first. Run as an administrator.
setlocal EnableExtensions EnableDelayedExpansion
set "HERE=%~dp0"
set "NAME=Windows XP 3GB"

bootcfg /query | find /i "/3GB" >nul && (
    echo A boot entry with /3GB already exists:
    bootcfg /query
    pause
    exit /b 0
)

attrib -h -s -r %SystemDrive%\boot.ini
copy /y %SystemDrive%\boot.ini "%HERE%boot.ini.backup" >nul || (echo Could not back up %SystemDrive%\boot.ini & attrib +h +s +r %SystemDrive%\boot.ini & pause & exit /b 1)
attrib +h +s +r %SystemDrive%\boot.ini
echo Backup: %HERE%boot.ini.backup

bootcfg /copy /d "%NAME%" /id 1 || (echo bootcfg /copy failed & pause & exit /b 1)

rem The copy is the last entry: take the highest "Boot entry ID".
set "LAST="
for /f "tokens=2 delims=:" %%I in ('bootcfg /query ^| find /i "Boot entry ID"') do set "LAST=%%I"
set "LAST=%LAST: =%"
if "%LAST%"=="" (echo Could not find the new entry & pause & exit /b 1)

bootcfg /raw "/3GB /USERVA=3030" /A /id %LAST% || (echo bootcfg /raw failed & pause & exit /b 1)

echo.
bootcfg /query
bootcfg /query > "%HERE%bootcfg_after.txt"
echo.
echo Done. Restart and choose "%NAME%" in the boot menu.
pause
