# Performance history on the old PC

Every measured run of the port on the reference old PC, per version, with what
each version changed. The machine: Athlon XP 2600+ (SSE only, one core),
nForce2, GeForce4 Ti 4200 64 MB on AGP, 1 GB RAM, Windows XP, OpenGL back end,
DirectSound mixer (light path), lowest detail settings (`run_forza_xp.cmd`).

## How to read the table

- **Window:** the last 60 s of frame times (`frame_stats.py`) and the last six
  10-second report lines of the log, so loading at the start is left out.
- **fps / frame ms:** mean, 1% low and minimum fps; mean, 99th percentile and
  maximum frame time. A value marked `*` is the runtime's own `[GPU] fps` line
  (no frame-time file in that run).
- **CPU cores:** the whole process over the window (1.00 = the single core
  fully busy); kernel cores is the part spent in Windows; thread 1 / thread 2
  are the two busiest threads (in a race: the title's game thread and the
  graphics executor).
- **Compare like with like.** Runs differ in track and in what is on screen:
  draws per frame is the best measure of how heavy the scene was. Silverstone
  Short with 8 cars is the replay used as the benchmark from 0.17.28 to
  0.17.45; the Vancouver rows are races driven by hand, so their content
  differs from run to run. A single run varies by about +-1.5 fps.

## Results

| Run | Version | Track | Draws/frame | fps mean | 1% low | min | frame ms | p99 ms | max ms | CPU cores | kernel cores | thread 1 | thread 2 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 42-fifo-fix-race | ? | Vancouver | 2164 | 1.2 | 0.6 | 0.6 | 858.3 | 1486 | 1802 | 0.82 | 0.15 | 0.35 | 0.29 |
| 43-card-long | ? | Vancouver | 2023 | 1.0 | 0.4 | 0.4 | 1019.1 | 2309 | 2456 | 0.83 | 0.13 | 0.38 | 0.29 |
| 44-card-movie-fix | ? | Vancouver | 627 | 2.4 | 0.2 | 0.2 | 424.4 | 3755 | 5207 | 0.87 | 0.35 | 0.45 | 0.23 |
| 45-clear-quad-directsound | ? | Vancouver | 1476 | 1.0 | 0.3 | 0.3 | 973.8 | 1957 | 3032 | 0.92 | 0.10 | 0.62 | 0.15 |
| 46-cube-faces-block-mixer | ? | Vancouver | 1245 | 2.5 | 1.2 | 1.2 | 394.4 | 613 | 868 | 0.93 | 0.22 | 0.47 | 0.26 |
| 47-gathered-01724 | 0.17.24 | Vancouver | 1545 | 3.9* | - | - | - | - | - | 0.91 | 0.13 | 0.46 | 0.24 |
| 48-package-01725 | 0.17.25 | Vancouver | 585 | 6.0 | 0.5 | 0.4 | 166.1 | 884 | 2565 | 0.91 | 0.23 | 0.48 | 0.24 |
| 49-faces-01726 | 0.17.26 | Vancouver | 771 | 9.1 | 3.5 | 1.7 | 109.8 | 201 | 585 | 0.92 | 0.10 | 0.45 | 0.32 |
| 51-01727 | 0.17.27 | Vancouver | 804 | 11.3 | 3.7 | 2.1 | 88.7 | 213 | 477 | 0.90 | 0.14 | 0.51 | 0.28 |
| 52-ways | 0.17.28 | SilverstoneShort | 677 | 10.1 | 3.4 | 1.8 | 98.9 | 150 | 544 | 0.90 | 0.10 | 0.39 | 0.30 |
| 53-ways-cycle | 0.17.28 | SilverstoneShort | 661 | 11.2 | 3.3 | 1.8 | 89.6 | 149 | 554 | 0.90 | 0.09 | 0.39 | 0.33 |
| 54-01732 | 0.17.32 | SilverstoneShort | 663 | 12.3 | 3.7 | 1.9 | 81.4 | 124 | 527 | 0.91 | 0.11 | 0.40 | 0.35 |
| 55-01733 | 0.17.33 | SilverstoneShort | 141 | 55.8 | 6.6 | 0.7 | 17.9 | 29 | 1372 | 0.80 | 0.11 | 0.44 | 0.32 |
| 56-01734 | 0.17.34 | SilverstoneShort | 784 | 11.2 | 2.7 | 1.9 | 89.2 | 138 | 526 | 0.90 | 0.10 | 0.42 | 0.34 |
| 57-01735 | 0.17.35 | SilverstoneShort | 813 | 12.5 | 3.9 | 2.0 | 80.1 | 121 | 492 | 0.90 | 0.12 | 0.42 | 0.33 |
| 58-01736 | 0.17.36 | SilverstoneShort | 759 | 9.3 | 2.3 | 1.8 | 107.6 | 224 | 551 | 0.91 | 0.10 | 0.46 | 0.32 |
| 59-01737 | 0.17.37 | Vancouver | 1476 | 11.0 | 0.3 | 0.2 | 90.8 | 608 | 5887 | 0.92 | 0.10 | 0.62 | 0.15 |
| 60-01737 | 0.17.37 | Vancouver | 1476 | 9.4 | 1.3 | 0.9 | 106.5 | 535 | 1055 | 0.92 | 0.10 | 0.62 | 0.15 |
| 61-01737 | 0.17.37 | SilverstoneShort | 698 | 9.9 | 1.9 | 1.8 | 101.5 | 284 | 554 | 0.92 | 0.11 | 0.47 | 0.30 |
| 62-01739 | 0.17.39 | SilverstoneShort | 757 | 10.2 | 3.1 | 1.8 | 98.5 | 231 | 554 | 0.92 | 0.10 | 0.46 | 0.33 |
| 66-01743 | 0.17.43 | SilverstoneShort | 676 | 9.9* | - | - | - | - | - | 0.92 | 0.08 | 0.49 | 0.29 |
| 68-01745 | 0.17.45 | Nurburgring | 493 | 17.3* | - | - | - | - | - | 0.92 | 0.13 | 0.64 | 0.20 |
| 70-prof | 0.17.47 | Vancouver | 543 | 17.7 | 7.3 | 5.3 | 56.5 | 107 | 190 | 0.89 | 0.11 | 0.44 | 0.36 |
| fast-off | 0.17.48, new switches off | Vancouver | 589 | 15.9 | 6.0 | 2.1 | 62.7 | 109 | 475 | 0.89 | 0.09 | 0.45 | 0.35 |
| 71-fast | 0.17.48 | Vancouver | 524 | 19.1 | 7.1 | 4.9 | 52.5 | 99 | 205 | 0.88 | 0.03 | 0.42 | 0.38 |
| 01750 | 0.17.50 | Vancouver | 550 | 15.8 | 5.1 | 2.2 | 63.4 | 121 | 456 | 0.89 | 0.05 | 0.41 | 0.36 |
| 01751 | 0.17.51 | Vancouver | 567 | 17.6 | 5.9 | 2.0 | 56.7 | 101 | 492 | 0.89 | 0.04 | 0.44 | 0.36 |
| 01752 | 0.17.52 | Vancouver | 538 | 17.8 | 7.7 | 5.1 | 56.2 | 97 | 195 | 0.88 | 0.04 | 0.45 | 0.35 |
| 01753 | 0.17.53 | Vancouver | 590 | 16.2 | 5.4 | 2.1 | 61.6 | 108 | 471 | 0.88 | 0.05 | 0.44 | 0.34 |
| 72-v01754 | 0.17.54 | SilverstoneShort | 676 | 10.2 | 3.5 | 2.0 | 98.5 | 192 | 508 | 0.91 | 0.04 | 0.48 | 0.29 |
| 73-v01754-vancouver | 0.17.54 | Vancouver | 572 | 15.1 | 4.2 | 1.7 | 66.1 | 123 | 582 | 0.84 | 0.06 | 0.43 | 0.30 |
| 01756 | 0.17.56 | SilverstoneShort | 754 | 9.9 | 4.2 | 3.4 | 100.9 | 197 | 296 | 0.92 | 0.04 | 0.47 | 0.31 |
| 01758 | 0.17.58 | SilverstoneShort | 765 | 9.8 | 3.5 | 1.8 | 101.7 | 197 | 544 | 0.91 | 0.04 | 0.47 | 0.30 |
| 01759 | 0.17.59 | SilverstoneShort | 747 | 10.9 | 3.4 | 1.9 | 92.1 | 184 | 521 | 0.91 | 0.05 | 0.47 | 0.31 |
| 01760 | 0.17.60 | SilverstoneShort | 816 | 10.0 | 3.6 | 1.8 | 100.4 | 186 | 541 | 0.91 | 0.04 | 0.45 | 0.32 |
| 01761 | 0.17.61 | SilverstoneShort | 795 | 10.0 | 3.6 | 1.8 | 99.7 | 192 | 569 | 0.91 | 0.05 | 0.45 | 0.31 |
| 01764 | 0.17.64 | SilverstoneShort | 749 | 10.1 | 3.4 | 1.7 | 99.4 | 209 | 603 | 0.91 | 0.05 | 0.46 | 0.31 |
| 01764-perfphase | 0.17.64 (diagnostic) | SilverstoneShort | 634 | 10.6 | 3.2 | 1.9 | 94.7 | 208 | 531 | 0.92 | 0.04 | 0.48 | 0.29 |
| ab-leaves-A2 | 0.17.64 (PGO, A side) | SilverstoneShort | 752 | 10.4 | 3.9 | 3.4 | 96.2 | 210 | 295 | 0.92 | 0.04 | 0.48 | 0.30 |
| ab-leaves-B1 | 0.17.65 (native leaves) | SilverstoneShort | 743 | 10.3 | 3.8 | 2.8 | 97.4 | 193 | 356 | 0.92 | 0.05 | 0.47 | 0.31 |
| w3mix-A | 0.17.65 (mixer switches off) | SilverstoneShort | 690 | 10.4 | 4.0 | 1.7 | 96.1 | 188 | 599 | 0.91 | 0.04 | 0.47 | 0.29 |
| w3mix-B | 0.17.65 (faster mixer) | SilverstoneShort | 694 | 10.8 | 3.9 | 1.7 | 92.6 | 196 | 572 | 0.91 | 0.04 | 0.49 | 0.30 |

Notes on single rows:

- w3mix-A / B (0.17.65, branch xp-audio-mix): the same exe with the five mixer switches off (A) and on (B, the default). Window 20-140 s after Restart (chase camera), cut by the mixer reports rather than the last 60 s, because run B played to the end of the replay. The mixer costs 1173 -> 900 ms per 10 s of sound (-23%) at 66 voices; its thread 0.10 -> 0.08 cores; 10.4 -> 10.8 fps, inside the +-1.5 fps a single run varies. The single core stays saturated (0.91 cores): the time the mixer frees goes to the game thread.

- ab-leaves-A2 / B1 (0.17.65): nine small math functions of the simulation run as native C (bit-exact, `forza/tests/leaf_equiv`). On the dev PC they cut the game thread's time in the exe by 33%; on the XP they change nothing. Measured 20-140 s after Restart (chase camera): A 10.3 and 10.1 fps (two runs), B 10.0 fps; game thread 4.8 s per 10 s on both sides. A second B run was stopped after 21 s (9.9 fps). Kept, because the PC uses less CPU and the XP loses nothing. The next step for the XP is a rewrite of the render path, not more work on the simulation.

- 01764-perfphase: the 0.17.64 build with one diagnostic switch. The replay cycled through three 30 s phases: as usual, a one-pixel scissor, and no draw calls. fps stayed at 10 with no pixels and reached ~13 with no draws, so the XP is not fill-bound. The table row averages all three phases.
- 42-46: before 0.17.24, the first working runs (texture and DirectSound work).
- 55 (0.17.33): 141 draws a frame, not the same stretch of the replay.
- 58 (0.17.36): the race clock follows real time from here (`FZ_TIME_STEP=measured`);
  more physics steps a second, so fewer frames.
- 59-60 (0.17.37): the sampling profiler stalled the game (fixed in 0.17.38).
- 66: the logs of 66 (0.17.43) and 67 (0.17.45) are the same file; one row.
- 63-65, 69: no race (dirty-disc error from the 0.17.40 vsync change, then the
  0.17.46 window format); left out.
- "0.17.48, new switches off" is the 0.17.48 exe with
  `RECOMP_NV2A_GL_IBO_RAW_CACHE=0 RECOMP_NV2A_GL_FAST_CLOCK=0`: the A/B of
  0.17.48 (kernel cores 0.09 -> 0.03, fps level within the run-to-run spread).
- 01756: verified the installed executable and the standard OpenGL/light
  DirectSound launcher. Silverstone Short had 12% more draws per frame than
  72-v01754, so the FPS difference does not isolate a version effect.
- 01761: the final minute includes regularly paced post-race menu frames.
  The row uses the 60 seconds ending at flip 2445, the final complete
  race interval. At equivalent full-race boundaries 01759 and 01760
  averaged 10.24 and 9.96 fps, respectively.

## What each version changed

Runtime commits are in the xboxrecomp fork, game commits here.

| Version | Change |
|---|---|
| 0.17.24 | GeForce4 path gathered: register combiners and texture shaders as ARB fragment programs (`RECOMP_NV2A_GL_NVRC=emu`), fewer GL calls, combiner constants only when changed |
| 0.17.25 | Light DirectSound mixer, cheaper draw set-up, settings to draw less (reflections, small objects, far cars, projected shadows) |
| 0.17.26 | Reflections: one cube face a frame, each in turn |
| 0.17.27 | Four hot game functions in C; physics sphere test first; fence wait sleeps |
| 0.17.28 | One processor: no spinning in the executor, cheaper combiner set-up; experiment with ways to draw repeated batches (removed later) |
| 0.17.29 | Cheaper set-up of each draw for the OpenGL back end |
| 0.17.30 | Combiners: only the parts the result depends on are sent |
| 0.17.31 | Periodic reports no longer make a long frame; physics pairs |
| 0.17.32 | DirectSound mixer at half the cost, same output |
| 0.17.33 | Driver refusals logged; fit a 64 MB card; DXT textures from a copy (stop-gap) |
| 0.17.34 | Black grass fixed (a drawn surface's old memory is not that surface) |
| 0.17.35 | Profile-guided optimisation of the game build (+13% on the old PC) |
| 0.17.36 | Cheaper 32-bit arithmetic in the lifted code; tick clock on one processor; race clock follows real time |
| 0.17.37 | Physics: a body tested against the loose track objects four at a time (each step tested ~7,750 pairs) |
| 0.17.38 | DXT volume textures decoded a whole image at a time |
| 0.17.39 | Index buffers on the card for draws whose vertices are there |
| 0.17.40 | Window swaps without vsync (broke the old PC: reverted in 0.17.42) |
| 0.17.41 | In-place file I/O waits for queued requests |
| 0.17.42 | Vsync back on by default |
| 0.17.43-45 | Settings window: fits the screen, OpenGL choice, low-detail settings |
| 0.17.46 | Window pixel format without depth (broke the old PC: reverted in 0.17.47) |
| 0.17.47 | The driver's pixel format again |
| 0.17.48 | Original index lists reused; cheaper host clock in the GL back end |
| 0.17.49 | Element buffer bindings kept across indexed draws |
| 0.17.50 | Contiguous client vertex arrays drawn directly |
| 0.17.51 | No redundant synchronisation in framebuffer readback |
| 0.17.52 | Combiner analysis reused; no repeated VBO eviction scans |
| 0.17.53 | Index ranges and bulk pushbuffer geometry (SSE1) |
| 0.17.54 | Fixed guest memory base in the native game and sound code |
| 0.17.55 | Settings window: "DirectSound effects" Full or Light (the launch script's light mix for direct starts) |
| 0.17.56 | Register-combiner decoding deferred until a cached value changes; matching setup retained on constant-only draws |
| 0.17.57 | Vertex attribute descriptors skip redundant clearing and format/current-value work; reference switch `RECOMP_PB_ATTR_FAST=0` |

0.17.57 reached the dirty-disc screen during AXP startup, before a race could be
measured. The verified 0.17.56 executable was restored. The dirty-disc cause is
still under investigation.

0.17.58 retains the vertex attribute optimization. The kernel I/O worker now
releases its duplicate file handle before publishing completion, and a
share-conflicted open is retried when the queue has already drained. A polling
and exclusive-reopen regression failed after 53 iterations on 0.17.57 and
passed all 512 with the fix. DirtyDisc_Fatal logs the original guest caller and
asset name. The fresh AXP race verified the deployed 0.17.58 executable via
`run_forza_xp.cmd` and completed without the dirty-disc screen. Over the last
60 seconds of Silverstone Short, it averaged 9.8 fps (1% low 3.5, 0.1% low 1.8,
p99 197 ms), at 765 draws/frame. Two slow screenshot readbacks contributed
460 and 426 ms stalls. The 0.17.56 run was 9.9 fps at 754 draws/frame.

0.17.59 extends direct vertex-array submission to contiguous vertices in
resident VBOs, bypassing element-buffer lookup, binding and index rebasing.
`RECOMP_NV2A_GL_VBO_DRAW_ARRAYS=0` restores the previous behavior. Both pbuffer
and FBO rendering tests passed with both settings. The verified AXP race
averaged 10.9 fps at 747 draws/frame. Sampled driver draw wall time fell from
40.14 to 33.14 us/draw, and geometry preparation from 3.62 to 3.33 us/draw.
CPU utilization was 0.91 cores in both runs. The direct VBO path is retained
provisionally because the final race window contained lighter scenes and the
1% low fell slightly. Three audio underruns were recorded, versus two before.

0.17.60 caches the vertex-program lookup within each draw and derives the
native D3DCOLOR swizzle mask during the existing attribute-validation pass.
The cache is refreshed when texture-coordinate scaling changes and reset at
each draw. `RECOMP_NV2A_GL_VP_DRAW_CACHE=0` restores the reference path.

The verified 0.17.60 AXP run averaged 10.0 fps over the final 60 s, versus
10.9 fps at 0.17.59. CPU remained 0.91 cores, draws/frame increased from 747
to 816, and driver time per draw rose from 33.14 to 34.52 us. The 1% low was
3.6 versus 3.4 fps. The VP timing did not improve consistently once an outlier
was excluded. GPU utilization is unavailable. The draw-local cache is removed
in 0.17.61 because the test did not demonstrate a benefit.

0.17.61 batches shader program and constant words and other eligible fast
pushbuffer method prefixes, preserving register writes and per-word shader
state changes. Existing PGO instruction counts attributed roughly 12% of
native instructions to scanning and fast/bulk method dispatch; the training
workload differs from AXP. A native 32-word packet benchmark measured 2.34x
constant and 2.12x program upload speed. The segmented DMA walk, backend
contract, raw shader contents and generation comparisons passed. Disable
packet processing with `RECOMP_PB_UPLOAD_RUN=0`.

The verified 0.17.61 AXP race (20:48:37 to 20:52:23, exit 0) averaged
10.03 fps over the final full-race minute, at 795 draws/frame. CPU was
0.907 cores (kernel 0.048); the busiest threads used 0.454 and 0.307.
The comparable 0.17.60 interval averaged 9.96 fps, 0.911 cores and
816 draws/frame. One WaveOut underrun versus two. These freely driven
races show no reliable FPS improvement. The packet implementation is
retained provisionally given the targeted benchmark and replay tests.

0.17.62 adds an editable Low PC launcher preset, the audio output selector,
and a pushbuffer upload batching switch. Selecting Low PC sets the old-PC
graphics/audio choices, and manual edits return the preset to Custom.
Local Win32 controls and saved preset reapplication passed. XP x86 build
passed the 5.01 subsystem and SSE1 compatibility checks.

The 0.17.62 active binary was verified on AXP. Its menu settings show the
new option keys, but logging was disabled and the race logs matched the
previous 0.17.61 run byte-for-byte. No new FPS or CPU metrics are available.

0.17.63 tests a more aggressive rendering workload reduction through the
existing title settings: reflection size cull 0.2 (was 0.1), track object
size cull 0.06 (was 0.03), and car LOD scale 0.2 (was 0.4). The three
settings offer original, previous fast and aggressive levels independently.
The Low PC preset and standard AXP launcher select the aggressive levels.
Expect stronger distant-object and car simplification. AXP benefit is pending.

0.17.64 adds dirty-disc evidence only: the kernel logs short asynchronous
reads and keeps the last requests for an error report, and the game reports
the compressed-file reader's state on a dirty-disc error. The AXP run
(Silverstone Short replay, 8 cars, aggressive 0.17.63 detail settings) had no
dirty-disc error. Over the last 60 s it averaged 10.1 fps (1% low 3.4,
p99 209 ms) at 749 draws/frame, 0.91 cores. Per 10 s of the replay the game
thread used 4.7 s, the graphics executor 3.0 s (about 42 us of driver time
per draw) and the DirectSound mixer 1.1 s. The aggressive detail settings show
no measurable gain over 0.17.61 (795 draws/frame, 10.0 fps). This run is the
baseline for the work toward 25 fps on this replay.

Where things stand (0.17.64): approximately 10 fps in Silverstone, 15-20 fps in
lighter Vancouver races. The single core is nearly saturated (0.84-0.92 cores);
since 0.17.48 the game thread, not the graphics executor, is the larger of
the two.

XP test build of 2026-12-27 (0.17.81 sources, new lift and PGO counts, 20
functions in C, faster DirectSound mixer, file read fix). Silverstone Short
replay, 8 cars, chase camera, the same 120 s of the replay in every run,
aligned at its end:

| Run | fps mean | 1% low | 0.1% low | min | frame ms mean / p99 / p99.9 / max | cores |
|---|---|---|---|---|---|---|
| 0.17.65 | 10.6 | 3.5 | 1.7 | 1.7 | 94.2 / 198 / 544 / 596 | 0.90 |
| new, without the file fix | 11.6 | 4.4 | 1.8 | 1.8 | 86.0 / 175 / 290 / 547 | 0.90 |
| new, run 1 | 11.8 | 4.4 | 1.8 | 1.8 | 84.8 / 162 / 276 / 551 | 0.90 |
| new, run 2 | 11.7 | 4.0 | 1.6 | 1.6 | 85.3 / 174 / 496 / 608 | 0.89 |
| new, run 3 | 11.6 | 3.7 | 1.8 | 1.8 | 85.9 / 171 / 527 / 565 | 0.88 |

About 10% more fps than 0.17.65, which has one valid run. CPU per frame: game
thread 43.3 -> 39.4 ms, graphics executor 28.8 -> 26.6 ms, mixer unchanged at
6.8 ms. The file read fix (a late event signal ended two of four runs without
it in a dirty-disc error; none since) costs no measurable speed. One audio
underrun in the race in run 3, at a 527 ms frame; none in the others. Open:
one run stopped responding in the Options menu, cause unknown, so this build
is a test build and not a release.

XP test builds with whole call trees of the simulation in native C, 2026-12-27
(125 functions) and 2026-12-28 (177 functions, and cheaper scalar SSE loads in
the lifted code). Same replay and window as above, two runs each:

| Run | fps mean | 1% low | 0.1% low | min | frame ms mean / p99 / p99.9 / max | cores |
|---|---|---|---|---|---|---|
| 125 native, run 1 | 15.1 | 5.3 | 1.9 | 1.9 | 66.3 / 113 / 485 / 533 | 0.83 |
| 125 native, run 2 | 15.2 | 5.6 | 2.0 | 2.0 | 65.6 / 116 / 269 / 510 | 0.88 |
| 177 native, run 1 | 15.6 | 5.6 | 1.8 | 1.8 | 64.2 / 119 / 214 / 548 | 0.88 |
| 177 native, run 2 | 15.8 | 5.8 | 1.9 | 1.9 | 63.5 / 107 / 262 / 536 | 0.88 |
| 177 native, graphics commands read whole, run 1 | 18.0 | 7.9 | 5.0 | 4.8 | 55.5 / 93 / 160 / 210 | 0.84 |
| 177 native, graphics commands read whole, run 2 | 17.8 | 7.6 | 5.0 | 4.9 | 56.1 / 102 / 168 / 206 | 0.86 |

The first step gives about 30% over the builds with 11.6-11.8 fps, the second
about 3.5% more. CPU per frame after it: game thread 20.5 ms, graphics thread
28 ms, mixer 5.7 ms. The
graphics thread is then the larger part. No underrun in the race, no dirty-disc
error.

Reading whole graphics commands gives about 14% more: graphics thread 22.6 ms
a frame, game thread 19.1 ms. Many meshes in a few large OpenGL buffers were
tried with it and are off on such cards: the draw calls took 71 ms a frame in
place of 28 to 32.

One more run does not count: the replay stood still after its restart,
which also happened once with the build before the native code.

## Direct3D 9 against OpenGL, 2026-12-28

Same replay (Silverstone Short, 8 cars, chase camera). Direct3D 9 from the
branch `xp-dx9`, not in a release.

| Run | fps mean | 1% low | 0.1% low | min | frame ms mean / p99 / p99.9 / max | cores |
|---|---|---|---|---|---|---|
| Direct3D 9, first build with the right picture | 6.0 | 1.4 | 0.9 | 0.9 | 166.4 / 512 / 1120 / 1120 | - |
| Direct3D 9, targets kept when the depth surface changes | 13.2 | 3.8 | 0.9 | 0.9 | 75.8 / 181 / 263 / 1109 | - |
| Direct3D 9, constants in runs, sleep before Present | 13.2 | 2.5 | 0.7 | 0.7 | 75.5 / 260 / 587 / 1426 | - |
| Direct3D 9, meshes in the default pool (not kept) | 10.3 | 2.5 | 1.6 | 1.6 | 97.6 / 291 / 571 / 625 | - |
| Direct3D 9, meshes managed again, with timers | 12.5 | 2.6 | 1.3 | 1.3 | 79.8 / 268 / 734 / 781 | - |
| OpenGL, 177 native | 15.5 | 4.9 | 1.9 | 1.9 | 64.5 / 144 / 251 / 526 | 0.87 |
| OpenGL, whole graphics commands (n4) | 18.0 | 7.9 | 5.0 | 4.8 | 55.5 / 93 / 160 / 210 | 0.84 |
| the same, normalised shorts left to the driver (n7) | 17.5 | 8.2 | 5.5 | 5.5 | 57.0 / 91 / 174 / 182 | 0.85 |
| the same again | 17.8 | 6.7 | 3.9 | 3.6 | 56.0 / 99 / 207 / 276 | 0.84 |
| OpenGL, shorts scaled by the vertex program (n7) | 18.1 | 8.5 | 5.8 | 5.6 | 55.2 / 95 / 157 / 177 | 0.84 |
| the same again | 18.2 | 7.9 | 4.4 | 3.9 | 54.9 / 93 / 172 / 257 | 0.85 |
| OpenGL, 16-bit index lists, new PGO training (n8) | 18.9 | 7.9 | 4.5 | 3.9 | 53.0 / 93 / 167 / 259 | 0.84 |

In those Direct3D 9 runs about 30 s of the course fell to 5 to 10 fps:
texture memory ran out, thousands of vertex buffers were destroyed, and making
new ones then took 8 to 9 ms each.

Later the same day, exclusive full screen (640x480) and the meshes in a few
shared buffers. Statistics over the last 110 s before the stop, not the 120 s of
the table above:

| Run | fps mean | 1% low | 0.1% low | min | frame ms mean / p99 / p99.9 / max | cores |
|---|---|---|---|---|---|---|
| Direct3D 9, full screen, 32 MB of shared mesh buffers (D13) | 22.9 | 12.5 | 8.6 | 8.0 | 43.6 / 68 / 98 / 125 | - |
| the same, index lists packed with MMX (D15) | 24.1 | 13.6 | 9.4 | 8.7 | 41.4 / 63 / 86 / 114 | - |
| the same, 64 MB asked, 38 MB given (D16) | 24.2 | 13.3 | 9.8 | 9.8 | 41.2 / 62 / 90 / 102 | - |
| as D15, sampled every 100 ms (D17) | 24.2 | 13.8 | 10.6 | 10.5 | 41.4 / 64 / 79 / 96 | - |
| as D15, index lists kept in 16 bits up to the index buffer (D20) | 24.9 | 13.5 | 9.2 | 8.5 | 40.2 / 62 / 99 / 117 | - |
| the same again (D21) | 24.8 | 13.3 | 8.4 | 8.4 | 40.3 / 63 / 101 / 119 | - |
| as D20, a draw keeps what the last one set up (D22) | 25.5 | 13.4 | 9.6 | 9.5 | 39.3 / 62 / 93 / 105 | - |
| the same, sampled every 100 ms (D23) | 25.4 | 13.5 | 10.3 | 9.7 | 39.4 / 63 / 91 / 103 | - |
| as D22, sleeping while the card is two marks of 64,000 indices behind (D24, not kept) | 25.2 | 13.8 | 9.7 | 9.3 | 39.6 / 61 / 97 / 108 | - |
| the same exe without the sleeping (D25) | 25.5 | 13.6 | 9.6 | 9.4 | 39.2 / 61 / 98 / 106 | - |
| as D22 with clocks around the driver calls (D26, only the last 80 s: the 110 s hold the loading) | 25.9 | - | - | - | - / 61 / - / 101 | - |
| as D22, index lists that do not change sent once (D27) | 27.5 | 12.7 | 9.3 | 9.1 | 36.4 / 61 / 99 / 110 | - |
| the same exe with that off (D28) | 25.3 | 13.6 | 9.0 | 9.0 | 39.6 / 62 / 106 / 111 | - |
| as D27 again (D29) | 27.6 | 13.1 | 9.1 | 8.7 | 36.2 / 61 / 100 / 115 | - |
| 0.17.90 as released, built by `build.cmd --xp` from a fresh checkout | 28.8 | 12.5 | 7.8 | 6.5 | 34.7 / 64 / 109 / 154 | - |
| 0.17.91 before its last three changes (runtime cc5aebe8) | 28.5 | 12.8 | 8.5 | 6.3 | 35.1 / 63 / 96 / 159 | - |
| 0.17.91 as released (*) | 31.2 | 11.5 | 6.4 | 6.0 | 32.0 / 61 / 127 / 167 | - |
| the same exe, unused textures and targets kept on the card (*) | 31.0 | 13.3 | 8.1 | 7.5 | 32.2 / 59 / 99 / 133 | - |
| 0.17.91 as released, again (*) | 30.8 | 12.7 | 6.7 | 5.7 | 32.4 / 60 / 105 / 175 | - |
| the same exe, textures and targets kept, again (*) | 30.6 | 13.0 | 7.9 | 7.4 | 32.6 / 60 / 101 / 135 | - |
| 0.17.92, a car's paint in one product | 29.1 | 13.5 | 9.9 | 9.4 | 34.4 / 61 / 89 / 107 | - |
| the same again | 29.0 | 14.0 | 9.5 | 7.4 | 34.5 / 60 / 79 / 135 | - |
| 0.17.93, the mesh pool gives up what is drawn least | 29.8 | 14.2 | 8.1 | 7.4 | 33.6 / 54 / 105 / 136 | - |
| the same again | 29.8 | 14.8 | 9.1 | 8.3 | 33.6 / 54 / 103 / 121 | - |
| 0.17.94, a frame that is early waits up to 10 ms | 30.1 | 16.2 | 9.7 | 7.0 | 33.3 / 51 / 74 / 142 | - |
| the same again | 30.2 | 17.3 | 11.1 | 8.4 | 33.2 / 49 / 67 / 120 | - |
| 0.17.95, one processor: pad looked at every 8 ms, process above normal | 32.2 | 17.2 | 8.7 | 7.4 | 31.1 / 46 / 74 / 135 | - |
| the same again (a song started: 540 ms for the disk) | 30.9 | 12.4 | 4.2 | 1.9 | 32.4 / 53 / 86 / 540 | - |
| 0.17.96, the same with a log line for each slow frame | 30.7 | 16.7 | 10.4 | 7.3 | 32.6 / 50 / 72 / 137 | - |
| 0.17.97, songs start from memory, nothing is thrown off the card in the race | 30.7 | 16.4 | 9.7 | 8.2 | 32.6 / 50 / 74 / 123 | - |
| the same again | 32.0 | 17.1 | 9.3 | 7.8 | 31.2 / 48 / 76 / 129 | - |
| the same, third run | 32.1 | 17.5 | 8.2 | 7.6 | 31.1 / 48 / 59 / 131 | - |
| 0.17.98, car paint and meshes stored faster, no waits for a mesh buffer | 32.0 | 17.5 | 8.5 | 7.9 | 31.3 / 46 / 72 / 127 | - |
| the same again | 31.4 | 15.6 | 7.8 | 6.3 | 31.9 / 51 / 84 / 160 | - |
| 0.17.99, the frame limit is held on the title's thread (no limit in this run) | 31.1 | 15.6 | 7.9 | 5.7 | 32.2 / 50 / 75 / 175 | - |
| the same again | 31.2 | 15.6 | 7.3 | 5.4 | 32.0 / 49 / 74 / 187 | - |
| the same, third run | 31.2 | 13.9 | 6.7 | 5.2 | 32.1 / 52 / 106 / 191 | - |
| 0.17.100, the title sleeps on a fence until it has passed | 30.5 | 18.5 | 8.1 | 7.8 | 32.8 / 44 / 56 / 128 | - |
| 0.17.101, no hidden limit of 30 fps while the title measures its step | 32.7 | 19.8 | 8.7 | 7.8 | 30.5 / 42 / 56 / 128 | - |

(*) The replay's menu stayed open in these four: the race is then drawn smaller,
between black bands and without the displays. They compare with each other, not
with the other rows. 0.17.91 as released has no run with the whole picture.

Direct3D 9 is now the faster of the two on this PC, and the slow 30 s are gone.
There was no step from 28.5 to 31, as this page said until 2026-12-29: the menu
made it. With the whole picture the replay runs at 28.5 to 29.1 fps since
0.17.90. Giving up unused textures changes no frame rate. With the textures kept, 4 MB were free after
two minutes (card and AGP together), with them given up 32 MB.
Three runs of that series do not count: D14, the replay stood still; D18 and
D19, two jobs ran on the PC at once.

## 0.17.102: objects of the track near the car (2026-12-30)

Tyre walls, booths and signs no longer appear close in front of the car: up to
130 m every object of the track is drawn, beyond that only those whose radius is
at least 0.08 of their distance (0.06 everywhere before). On Alpine 601 objects
appeared in view within 100 m, now 20. Trees beyond 130 m come later than before.

Alpine replay, seconds 3 to 93 of the race, same exe, runs in this order:

| Run | frame ms mean | p99 ms | frames over 33.33 ms |
|---|---|---|---|
| former setting | 24.92 | 38.3 | 112 |
| new setting | 25.05 | 36.7 | 101 |
| new setting | 25.00 | 36.4 | 112 |
| former setting | 24.65 | 36.4 | 103 |

The former setting: `FZ_WORLD_CULL=0.06`, `FZ_WORLD_NEAR=0`, `FZ_NEAR_ZONES=0`
in the environment.

## 0.17.105: objects of the track no longer appear large (2026-12-30)

Trees, walls and signs are drawn from the distance at which they show small, not
from 130 m. The limit beyond 130 m goes by the size an object shows from the side
the car sees (0.04 of its distance, signs 0.0125), no longer by its radius; the
title's near list holds seven zones either side, and the mesh of everything in it
stays loaded, in a resource heap of 40 MB (31 on the console).

Alpine, objects that appear with more than 40 pixels: within 100 m 70 -> 12,
within 60 m 37 -> 5, against 0.17.104 with five zones and no meshes held.

Alpine replay, seconds 3 to 93 of the race, averages of runs:

| Setting | Runs | frame ms mean | p99 ms | frames over 33.33 ms |
|---|---|---|---|---|
| before 0.17.102 (exes 0.17.101 to 0.17.104) | 13 | 24.70 | 37.7 | 113 |
| 0.17.102, from the table above | 2 | 25.03 | 36.6 | 107 |
| new (exe 0.17.104) | 4 | 24.64 | 36.6 | 105 |

The difference is within the error of the measurement: it costs nothing that
shows. 0.17.105 differs from 0.17.104 in one condition, checked when a track
loads: the held meshes are forgotten at every load. New York loaded twice in one
session: 10 MB of the heap free at least, nothing refused, the second load like
the first (reference count 4, all meshes of the list held). No frame rate was
measured on another track with the new setting.

The setting of 0.17.102: `FZ_NEAR_ZONES=3`, `FZ_WORLD_SIZE=0`, `FZ_WORLD_SIZE_SIGN=0`,
`FZ_HOLD_MESHES=0`, `FZ_XRM_MB=0` in the environment.
