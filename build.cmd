@echo off
rem Build the Forza Motorsport PC port.  build.cmd <game folder> [options]
rem See README.md; build.cmd --help lists the options.
setlocal
where py >nul 2>&1 && (py -3 "%~dp0forza\build.py" %* & goto done)
where python >nul 2>&1 && (python "%~dp0forza\build.py" %* & goto done)
echo Python 3 not found. Install it from python.org (tick "Add python.exe to PATH").
exit /b 1
:done
exit /b %ERRORLEVEL%
