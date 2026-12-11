@echo off
rem Make the 3 GB user address space part of the one default Windows XP boot
rem entry, and remove the separate "Windows XP 3GB" entry that
rem add_3gb_boot_entry.cmd made, so no boot menu appears.
rem
rem   make_3gb_default.cmd
rem
rem Entry 1 (the default) gets "/3GB /USERVA=3030" unless it already has
rem /3GB. Only entries named "Windows XP 3GB" are deleted, highest ID first.
rem %SystemDrive%\boot.ini is backed up next to this script first (boot.ini.before-3gb-
rem default); copying it back over %SystemDrive%\boot.ini undoes everything. Running it
rem again changes nothing. Run as an administrator, then restart.
setlocal EnableExtensions EnableDelayedExpansion
set "HERE=%~dp0"
set "NAME=Windows XP 3GB"

attrib -h -s -r %SystemDrive%\boot.ini
copy /y %SystemDrive%\boot.ini "%HERE%boot.ini.before-3gb-default" >nul || (echo Could not back up %SystemDrive%\boot.ini & attrib +h +s +r %SystemDrive%\boot.ini & pause & exit /b 1)
attrib +h +s +r %SystemDrive%\boot.ini
echo Backup: %HERE%boot.ini.before-3gb-default

rem 1. /3GB on the default entry (ID 1).
set "HAS="
set "ID="
for /f "tokens=1,* delims=:" %%A in ('bootcfg /query') do (
    if /i "%%A"=="Boot entry ID" for /f %%N in ("%%B") do set "ID=%%N"
    if /i "%%A"=="OS Load Options" if "!ID!"=="1" echo %%B| find /i "/3GB" >nul && set "HAS=1"
)
if defined HAS (
    echo Entry 1 already has /3GB.
) else (
    bootcfg /raw "/3GB /USERVA=3030" /A /id 1 || (echo bootcfg /raw failed & pause & exit /b 1)
)

rem 2. Delete the extra entries by name, from the highest ID down (deleting
rem one renumbers those after it).
:again
set "ID="
set "DEL="
for /f "tokens=1,* delims=:" %%A in ('bootcfg /query') do (
    if /i "%%A"=="Boot entry ID" for /f %%N in ("%%B") do set "ID=%%N"
    if /i "%%A"=="Friendly Name" echo %%B| find /i "%NAME%" >nul && if not "!ID!"=="1" set "DEL=!ID!"
)
if defined DEL (
    bootcfg /delete /id %DEL% || (echo bootcfg /delete failed & pause & exit /b 1)
    goto again
)

echo.
bootcfg /query
bootcfg /query > "%HERE%bootcfg_after.txt"
echo.
echo Done. Restart: Windows starts with /3GB and no boot menu.
pause
