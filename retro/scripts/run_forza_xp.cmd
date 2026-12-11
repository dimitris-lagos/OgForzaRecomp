@echo off
rem Run the 32-bit Windows XP build with full logging: one double-click.
rem
rem   run_forza_xp.cmd [backend]      backend: gl (default) or d3d9
rem
rem Layout expected beside this script (as copied by xpshare.py putdir):
rem   forza_recomp.exe, input\game\default.xbe (+ the disc files)
rem Writes everything under runs\ next to this script:
rem   runs\logs\<date-time>.log   the runtime log (stderr), exit code at the end
rem   runs\last.log               copy of the newest log
rem   runs\incidents\             crash / stall captures
rem   runs\cache, runs\saves      the game's cache drives and save folder
rem Windows XP cmd only: no PowerShell.
setlocal EnableExtensions
set "HERE=%~dp0"
if "%HERE:~-1%"=="\" set "HERE=%HERE:~0,-1%"
set "BACKEND=%~1"
if "%BACKEND%"=="" set "BACKEND=gl"

if not exist "%HERE%\forza_recomp.exe" (echo forza_recomp.exe not found in %HERE% & pause & exit /b 1)
if not exist "%HERE%\input\game\default.xbe" (echo input\game\default.xbe not found & pause & exit /b 1)
for %%D in (runs runs\logs runs\incidents runs\cache runs\saves) do if not exist "%HERE%\%%D" mkdir "%HERE%\%%D"

rem Log name from the date and time, digits only (locale-independent enough).
set "STAMP=%DATE%_%TIME%"
set "STAMP=%STAMP:/=-%"
set "STAMP=%STAMP:.=-%"
set "STAMP=%STAMP::=-%"
set "STAMP=%STAMP: =0%"
set "STAMP=%STAMP:,=-%"
set "LOG=%HERE%\runs\logs\%STAMP%.log"

set "RECOMP_LAUNCHER=0"
set "RECOMP_NV2A_BACKEND=%BACKEND%"
set "RECOMP_GAME_DIR=%HERE%\input\game"
set "RECOMP_SAVE_DIR=%HERE%\runs\saves"
rem The console key file (keys\console-keys.txt): saves signed as the console does.
if exist "%HERE%\keys\console-keys.txt" set "RECOMP_XBOX_KEYS=%HERE%\keys\console-keys.txt"
set "RECOMP_CACHE_DIR=%HERE%\runs\cache"
set "RECOMP_CACHE_VOLATILE=1"
set "RECOMP_INCIDENT_DIR=%HERE%\runs\incidents"
set "RECOMP_SHADER_CACHE=%HERE%\runs\shader-cache"
rem Lightest settings, stated so a value inherited from the environment cannot
rem raise them: console level of detail, near-car track textures, no texture
rem pack, no DSP effects (plain mix), 30 fps, no overlay. The GL back end
rem draws at the console's own resolution (no supersampling or scaling).
set "FZ_CAR_LOD=original"
set "FZ_WORLD_LOD=original"
set "FZ_TRACK_TEX=original"
set "FZ_AUDIO_DISTANCE=original"
set "RECOMP_TEX_PACK="
set "RECOMP_APU_GP="
set "FZ_TIME_STEP="
set "RECOMP_PERF_OVERLAY=0"
rem Every log category on, unknown kernel calls named.
set "RECOMP_LOG=1"
set "RECOMP_LOG_SYSTEM=1"
set "RECOMP_LOG_GRAPHICS=1"
set "RECOMP_LOG_AUDIO=1"
set "RECOMP_LOG_GAME=1"
set "RECOMP_STUB_LOG=1"
set "RECOMP_AUDIO_HOST=1"
rem Audio on the sound card: the reverb on OpenAL EFX instead of the Xbox DSP,
rem and the voices the card can play (PCM and ADPCM from memory, alone or
rem placed by a 3D voice) on its own sources, the rest mixed in software.
rem Needs OpenAL32.dll (Creative OpenAL installer, oalinst.exe) and a
rem hardware device; without one hw falls back to fx, then to the DSP, and
rem the [APU-HWMIX] lines say which path ran and how many voices it took.
set "RECOMP_APU_HWMIX=hw"
rem Source updates to the card every 16 audio frames (10.7 ms): each is a driver call.
set "RECOMP_APU_HWMIX_POLL=16"
rem Voice processor in software costs ~0.9 ms per 0.67 ms audio frame on the Athlon XP
rem (run 14): measure it with the costly per-voice stages off.
set "RECOMP_APU_HRTF=0"
set "RECOMP_APU_I3DL2=0"
set "RECOMP_APU_PEQ=0"
rem Texture cache: default (decode again only what the title wrote). "static"
rem showed stale images in menus that reuse a texture's memory.
set "RECOMP_NV2A_GL_TEXCACHE="
rem Per-thread user/kernel CPU on the 600-vblank line ([THREAD-CPU]).
set "RECOMP_THREAD_CPU=1"
rem The game's frame as a BMP every 30 s (runs\shots), to see the screen remotely.
set "RECOMP_NV2A_GL_SHOTS=%HERE%\runs\shots"
rem Screenshots off: each one waits for the GPU (glFinish) and reads the frame back
rem (~1.5-3.4 s per shot on the GeForce4, run 32).
set "RECOMP_NV2A_GL_SHOTS="
rem Start each run with an empty shots folder (names repeat between runs).
if exist "%HERE%\runs\shots\*.bmp" del /q "%HERE%\runs\shots\*.bmp"
set "RECOMP_NV2A_D3D11_SPIKES=1"
rem Every file request and every I/O completion routine, while the loading
rem hang after the cache install is investigated.
set "RECOMP_IO_TRACE="
set "RECOMP_IO_APC_TRACE="
rem The single core is saturated while loading: a stall snapshot only after 60 s.
set "RECOMP_SNAPSHOT_STALL_MS=60000"
rem Where the CPU goes, 100 to 300 s after start (runs\host_samples.txt, every 30 s).
rem Stacks of the GPU executor thread: named nv2a-exec on Windows 10, on XP by its
rem start address (exe+offset of nv2a_ack_thread in this build's map).
rem Off: the sampler gets no samples in a race (single core) and costs time.
set "RECOMP_SAMPLE="
set "RECOMP_SAMPLE_DELAY_S=100"
set "RECOMP_SAMPLE_SECS=200"
set "RECOMP_SAMPLE_STACK=nv2a-exec,exe+30AE270"
if exist "%HERE%\runs\host_samples.txt" del /q "%HERE%\runs\host_samples.txt"
set "RECOMP_SAMPLE_OUT=%HERE%\runs\host_samples.txt"

> "%LOG%" echo [HOST] run_forza_xp.cmd backend=%BACKEND% start %DATE% %TIME%
ver >> "%LOG%"
>> "%LOG%" echo [HOST] PROCESSOR_IDENTIFIER=%PROCESSOR_IDENTIFIER% NUMBER_OF_PROCESSORS=%NUMBER_OF_PROCESSORS%
>> "%LOG%" set RECOMP_
echo Running Forza (%BACKEND%). Log: %LOG%
"%HERE%\forza_recomp.exe" 2>> "%LOG%"
set "RC=%ERRORLEVEL%"
>> "%LOG%" echo [EXIT] forza_recomp.exe exited with code %RC% at %TIME%
copy /y "%LOG%" "%HERE%\runs\last.log" >nul
echo forza_recomp.exe exited with code %RC%.
echo Log: %LOG%
pause
exit /b %RC%
