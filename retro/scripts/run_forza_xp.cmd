@echo off
rem Run the 32-bit Windows XP build with full logging: one double-click.
rem
rem   run_forza_xp.cmd [backend] [audio]
rem     backend: d3d9 (default: faster on a GeForce4 Ti, full screen) or gl (in a window)
rem     prof (third): a light CPU profile of the race into runs\host_samples.txt
rem     audio:   card (voice processor in software, sound card mixes what it can)
rem              ds   (default: DirectSound replaced by our mixer, light: no direction filters or reverb)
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
if "%BACKEND%"=="" set "BACKEND=d3d9"
rem Direct3D 9 owns the screen: in a window every frame is copied. 0 keeps the window.
if /i "%BACKEND%"=="d3d9" if not defined RECOMP_NV2A_D3D9_EXCLUSIVE set "RECOMP_NV2A_D3D9_EXCLUSIVE=640x480"
set "AUDIO=%~2"
if "%AUDIO%"=="" set "AUDIO=ds"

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
rem Aggressive Low PC profile: one face of the
rem reflections a frame, stronger distance/size culling, simpler far cars, no projected
rem shadows. Empty a value for the console's own.
set "FZ_CUBE_FACES=1"
set "FZ_CUBE_CULL=0.2"
rem Track objects: all of them up to 130 m, beyond that only those whose radius is at least
rem 0.04 of their distance as they show (signs 0.0125; the ground 0.08 by its radius); the near
rem list holds seven more zones either side, and the mesh of everything in it is kept loaded,
rem which needs a resource heap of 40 MB (the console: 31).
if not defined FZ_WORLD_CULL set "FZ_WORLD_CULL=0.08"
if not defined FZ_WORLD_NEAR set "FZ_WORLD_NEAR=130"
if not defined FZ_NEAR_ZONES set "FZ_NEAR_ZONES=7"
if not defined FZ_WORLD_SIZE set "FZ_WORLD_SIZE=0.04"
if not defined FZ_WORLD_SIZE_SIGN set "FZ_WORLD_SIZE_SIGN=0.0125"
if not defined FZ_HOLD_MESHES set "FZ_HOLD_MESHES=1"
if not defined FZ_XRM_MB set "FZ_XRM_MB=40"
set "FZ_LOD_SCALE=0.2"
set "FZ_PROJ_SHADOWS=0"
set "RECOMP_TEX_PACK="
set "RECOMP_APU_GP="
rem The race clock follows real time (the title counts each frame as 1/30 s: slow motion here).
set "FZ_TIME_STEP=measured"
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
rem DirectSound: the title's sound calls go to our own mixer, so the voice processor and
rem its threads do not run. waveOut output (no XAudio2 on XP).
set "FZ_DSOUND="
if /i "%AUDIO%"=="ds" set "FZ_DSOUND=1"
if /i "%AUDIO%"=="ds" set "FZ_DSOUND_FX=0"
if /i "%AUDIO%"=="ds" set "RECOMP_AUDIO_BACKEND=waveout"
if /i "%AUDIO%"=="ds" set "RECOMP_APU_HWMIX="
rem Texture cache: default (decode again only what the title wrote). "static"
rem showed stale images in menus that reuse a texture's memory.
set "RECOMP_NV2A_GL_TEXCACHE="
rem Textures with depth (the race cars' paint, two layers) as their first layer, as up to 0.17.65:
rem whole they take twice the memory, and the 64 MB card had 7 MB free in the race.
rem Set it to 1 to compare.
set "RECOMP_NV2A_GL_VOLUME=0"
rem Per-thread user/kernel CPU on the 600-vblank line ([THREAD-CPU]).
set "RECOMP_THREAD_CPU=1"
rem The game's frame as a BMP every 90 s (runs\shots), to see the
rem screen remotely. RECOMP_NV2A_GL_CHECK=1 also compares the card's textures and buffers
rem with the game's memory after a shot with a black patch (a frame of some seconds).
rem Each one waits for the GPU and reads the frame back (~1.5-3.4 s on the GeForce4),
rem so no more often; FZ_BENCH=1 takes none, for a clean speed measurement.
set "RECOMP_NV2A_GL_SHOTS=%HERE%\runs\shots"
if "%FZ_BENCH%"=="1" set "RECOMP_NV2A_GL_SHOTS="
set "RECOMP_NV2A_GL_SHOT_SECS=90"
set "RECOMP_NV2A_GL_CHECK="
rem 1: log the first 40 key presses the window gets and each press the game sees. Off: no key is logged.
set "RECOMP_KEY_TRACE="
rem Time of every frame, for scripts/perf/frame_stats.py.
set "RECOMP_FRAME_TIMES=%HERE%\runs\frame_times.txt"
rem Start each run with an empty shots folder (names repeat between runs).
if exist "%HERE%\runs\shots\*.bmp" del /q "%HERE%\runs\shots\*.bmp"
set "RECOMP_NV2A_D3D11_SPIKES=1"
rem Every file request and every I/O completion routine, while the loading
rem hang after the cache install is investigated.
set "RECOMP_IO_TRACE="
set "RECOMP_IO_APC_TRACE="
rem The single core is saturated while loading: a stall snapshot only after 60 s.
set "RECOMP_SNAPSHOT_STALL_MS=60000"
rem Where the CPU goes, from 90 s after start for 15 minutes, 50 times a second
rem (runs\host_samples.txt, written every 30 s). "ran" asks the scheduler which
rem thread was at work, as a processor that is never free needs.
rem Off by default: on Windows XP it starved the GPU thread (run 59, 1 fps).
set "RECOMP_SAMPLE="
set "RECOMP_SAMPLE_PERIOD_MS=20"
set "RECOMP_SAMPLE_DELAY_S=90"
set "RECOMP_SAMPLE_SECS=900"
set "RECOMP_SAMPLE_STACK="
rem Third argument "prof": a light profile of the race (10 samples a second, no
rem stacks, 2 minutes into the session for 5 minutes): where the CPU goes on this PC.
if /i "%~3"=="prof" (
  set "RECOMP_SAMPLE=1"
  set "RECOMP_SAMPLE_PERIOD_MS=100"
  set "RECOMP_SAMPLE_DELAY_S=120"
  set "RECOMP_SAMPLE_SECS=300"
)
if exist "%HERE%\runs\host_samples.txt" del /q "%HERE%\runs\host_samples.txt"
set "RECOMP_SAMPLE_OUT=%HERE%\runs\host_samples.txt"

> "%LOG%" echo [HOST] run_forza_xp.cmd backend=%BACKEND% audio=%AUDIO% profile=0.17.81-aggressive start %DATE% %TIME%
ver >> "%LOG%"
>> "%LOG%" echo [HOST] PROCESSOR_IDENTIFIER=%PROCESSOR_IDENTIFIER% NUMBER_OF_PROCESSORS=%NUMBER_OF_PROCESSORS%
>> "%LOG%" set RECOMP_
>> "%LOG%" set FZ_
echo Running Forza (%BACKEND%, sound %AUDIO%). Log: %LOG%
"%HERE%\forza_recomp.exe" 2>> "%LOG%"
set "RC=%ERRORLEVEL%"
>> "%LOG%" echo [EXIT] forza_recomp.exe exited with code %RC% at %TIME%
copy /y "%LOG%" "%HERE%\runs\last.log" >nul
echo forza_recomp.exe exited with code %RC%.
echo Log: %LOG%
pause
exit /b %RC%
