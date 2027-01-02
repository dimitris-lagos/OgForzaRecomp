# Changelog

Changes in the runtime ([xboxrecomp fork](https://github.com/dimitris-lagos/xboxrecomp)) made for this port,
before they were proposed upstream. Kept from the port's earlier README.

### 0.17.116 (2 January 2027)

**Steering with the D-pad no longer stops in the middle of a bend**

- While left or right was held, a touch of up or down ended the steering until the
  D-pad was let go and pressed again. The rule of one direction at a time is for the
  menus, and now holds only there. In the builds since 31 December 2026. Tested
  outside the game.
- How far the wheels turn at speed is the game's own: less the faster the car goes.

### 0.17.115 (2 January 2027)

**White course pictures and cups after a race**

- After a race the list of Arcade events could show white cups, white tiles and
  half a Road Atlanta tile, until the page was opened again. The menu had loaded
  its pictures to where an old one still lay on the graphics card, and the old one
  was written over them. They stay now. Seen in the game with Direct3D 11;
  Direct3D 9 and OpenGL have the same code and passed the same tests. Vulkan never
  had the fault.
- The Windows XP build has the same code; it has not run there yet.

### 0.17.114 (2 January 2027)

**Added courses and cars: tyres, best laps, a second way of drawing**

- **Tyres for dirt and snow.** An added course with a file `tyres.txt` puts every car
  on them while it is loaded (README, "`tyres.txt`").
- **Best laps of every added course are kept**, each under its course's name. Before,
  only the first five added courses could keep one, and with another order of the
  courses a time showed up under the wrong one. Seen in the game: a lap is in the list
  of its course after a restart, and not in that of the same course reversed.
- **Cars of Gran Turismo 4 that hold both ways are drawn as that game does**, or in
  the game's own materials: "Gran Turismo 4 race cars" in the settings.
- Nothing changes with the original game folder. The Windows XP build has the same
  code; it has not run there yet.

### 0.17.113 (1 January 2027)

**Decals no longer spoil other pictures, and less stutter (runtime forza-2027.01.01.2)**

- **On Vulkan the garage and the car pictures stay right after Apply Decals.** After the
  decal editor the garage's background, the car's textures and the pictures of other
  cars could show parts of older pictures. A car picture that was already saved black
  or damaged comes back when that car is saved again.
- **Less stutter on Vulkan and Direct3D 11.** The game moved by uneven steps about ten
  times a second, though the pictures came evenly. In a replay on Vulkan at 73 frames
  per second uneven steps fell from about 10% to about 1%. Direct3D 11 has the same
  change; it was not measured there.
- **Upscaling quality**, a new row on the Graphics page: the scene is drawn at 67, 59,
  50 or 33% of the resolution, and FSR makes it that large. At 50 and 59% text and
  instruments are a little softer.
- Lists in the settings start with "Off". Going through the presets and back to Custom
  loses nothing.
- Nothing changes in how the Windows XP build runs.

### 0.17.112 (1 January 2027)

**A newer Vulkan back end, with AMD FSR (runtime forza-2027.01.01)**

- **The Vulkan back end is the newer one of the MIT fork
  [recomplicated/xboxrecomp](https://github.com/recomplicated/xboxrecomp).**
- **Upscaling with AMD FSR 3.1 or 4.1**, a new row on the Graphics page, before the
  start and inside the game. It is off by default and can be changed during a race.
  The game's instruments are drawn at the full size. FSR 4.1 needs a Radeon RX 6000
  or newer, and its first use stops the game for about 10 seconds.
- FSR is no gain everywhere. On an RX 6650 XT at 1440x1080 the whole picture ran at
  276 frames per second, FSR 3.1 from 640x480 at 235 and FSR 4.1 at 134.
- **The first race no longer stops for two seconds.** The shaders it needs are
  compiled while the game starts. With shaders the driver had never seen, the longest
  frame at the start of the race went from 1930 to 105 ms. The very first picture of
  such a start can still wait about a second.
- The runtime also has NVIDIA DLSS. This build leaves it out: no card for it was at
  hand, so its picture has not been seen.
- `build.cmd` downloads the FSR headers and DLLs from AMD's repository.
- Nothing changes in how the Windows XP build runs.

### 0.17.111 (31 December 2026)

**The PC build is arranged by a profile, as the Windows XP one is (same runtime)**

- **The linker lays out the game and the runtime by how often each function and
  branch ran.** The profile comes from four runs: a replay at Silverstone and one at
  Tokyo, a live race on Vulkan, and Silverstone on OpenGL. It holds names and counts,
  none of the game's code. `build.cmd` downloads it from the release v0.17.111;
  `--profile none` builds without it.
- Measured on the development PC with Direct3D 11: Silverstone 433.3 to 476.1 frames
  per second and Tokyo 315.9 to 337.8. The slowest 1% gained 13.6 and 16.5%.
- On Vulkan the game draws more frames (Silverstone 273.9 to 288.4 a second), but the
  window shows no more of them than before, about 230: it shows the newest picture
  and passes over the others.
- It fits one compiler (14.29.30133), whole-program optimisation and the audio
  effects program (README, section 5). Any other build goes without it, as 0.17.110
  did, and says why.
- Nothing changes in the Windows XP build.

### 0.17.110 (31 December 2026)

**The PC needs less processor time for a frame (runtime forza-2026.12.31.3)**

- **The functions written by hand for Windows XP run in the PC build too**
  (`forza/src/native`): tyres, drivetrain, car body, opponents and render states.
  Three tests compare them with the translated code: `forza/tests/tree_replay`,
  `render_replay` and `tree_twin`.
- **One more pass over the translated code that only the Windows XP build ran**:
  vector values stay in the processor's registers.
- Measured on the development PC, both together: Silverstone 416.5 to 427.5 frames
  per second with 12% less processor time per frame; Tokyo the same frame rate with
  9% less.
- Nothing changes in the Windows XP build.

### 0.17.109 (31 December 2026)

**Faster on the PC, and the settings are in the game too (runtime forza-2026.12.31)**

- **PC Settings** is in the Options menu above Credits, and stands above Quit Game
  in the pause menu of a race. It opens the settings of the start window over the
  picture, a page for each kind. `forza/tests/pc_settings` covers the entry, the
  pad and the restart.
- **Most settings of the game change at once**: the detail of cars and track,
  reflections, distant objects, shadows, sound distance, DirectSound effects, the
  frame rate's time step and the logs. `forza/tests/dsound_mix` covers effects
  switched while sounds play.
- **The sound engine and the track textures need a new start.** The menu offers it.
  From the Options menu the profile is saved first, and without a good save the game
  goes on. From a paused race nothing is saved.
- **New defaults**: high detail for cars and track, full track textures, the Xbox's
  own sound chip, no logs.
- **Direct3D 11: the card keeps the lists of vertices the game draws again and
  again.** On the development PC the Silverstone replay went from 336.5 to 389.4
  frames per second, the one of Tokyo from 258.2 to 275.9.
- **The PC build runs two passes over the translated code that only the Windows XP
  build ran before**: floating-point values stay in local variables, and copies of
  registers that nobody reads are left out. Measured after the step above: Tokyo
  276.9 to 296.3, Silverstone 394.6 to 407.7.
- **Windows XP: a number that a function only hands on is no longer lost.** The
  Drivatar's percentages go through such a function and could be wrong. Found in
  the translated code, not looked at on the screen.
- The log's first line names the passes the program was built with.
- **Not run on Windows XP.** The exe is built, and its SHA-256 is in
  [retro/xp-build.sha256](retro/xp-build.sha256).

### 0.17.105 (30 December 2026)

**Trees, walls and signs beside the road no longer pop in (Windows XP, same runtime)**

On the Athlon XP with a GeForce4 Ti 4200 the replay of Alpine runs at 40.8 frames
per second. With the settings of 0.17.101 it ran at 40.5, so what is new costs
nothing that shows. The numbers are in
[retro/PERFORMANCE-HISTORY.md](retro/PERFORMANCE-HISTORY.md).

- **Up to 130 m every object of the track is drawn.** Beyond that an object is
  left out by the size it shows and no longer by its radius, and signs are drawn
  from farther away than the rest.
- **The meshes of the zones around the car stay loaded**, seven either side. The
  game loads them one zone ahead, so an object could be due and not there. This
  takes a resource heap of 40 MB instead of 31.
- `retro/scripts/run_forza_xp.cmd` sets all this. A value in the environment still
  wins. In the PC version the new size limits are there and off.

### 0.17.101 (29 December 2026)

**Fewer slow frames on a PC with one processor (runtime forza-2026.12.29.2)**

On the Athlon XP with a GeForce4 Ti 4200 the replay with 8 cars runs at 32.7
frames per second against 29.1 and 29.0 for 0.17.92. The slowest 1 % of the
frames run at 19.8 instead of 13.5 and 14.0. The longest frames are still there:
128 ms in that replay. This holds what 0.17.93 to 0.17.101 changed; the rows of
each are in [retro/PERFORMANCE-HISTORY.md](retro/PERFORMANCE-HISTORY.md).

- **The game sleeps until the graphics have caught up.** It slept 20 ms at most
  and then spun, which kept the drawing thread off the only processor.
- **No hidden limit of 30 frames per second.** Each picture was kept for two
  refreshes of the screen, also when the game measures its own time and needs no
  such brake.
- **A song that starts no longer stops the game.** The start of every song stays
  in memory (2.3 MB). One such read from an old hard disk took 540 ms.
- **The frame limit is kept where the game reads its clock**, so every step of the
  world is as long as the last one.
- **Frames come at even distances.** One that is early waits up to 10 ms.
- **Direct3D 9: car paint and meshes reach the card faster**, and the pool of
  meshes gives up what is drawn least, not what is oldest.
- **The pad is looked at every 8 ms on a PC with one processor**, not every 2 ms,
  and in full screen the program runs above the normal priority.

### 0.17.92 (29 December 2026)

**Direct3D 9 (runtime forza-2026.12.29)**

- **A red Ferrari is red in the race on a GeForce3/4.** It was white there, and so
  was any car whose paint is neither black nor white. The colour of a car took
  three passes on these cards. The first one ended below zero, where the card
  stops at 0, and the next added the white texture without the paint. Two passes
  do it now and neither goes below zero.
- **The log tells how much memory the textures take**, every 10 seconds: all of
  them, those in use, and the most that one frame drew with.
- The speed is that of 0.17.90. The replay with 8 cars runs at 29.1 and 29.0
  frames per second on the Athlon XP with a GeForce4 Ti 4200, against 28.8.

### 0.17.91 (28 December 2026)

**Direct3D 9 (runtime forza-2026.12.28.2)**

- **The two movies at the start play.** The screen was black: Direct3D 9 did not
  draw the video overlay. The card converts and scales the picture; a card that
  cannot leaves it to the processor.
- **A card with little memory keeps the whole picture at high resolutions.** At
  1280x1024 in 16:9 the pictures the game draws into need 40 to 48 MB. What did
  not fit was left out without a word, such as the reflections on the cars. Now
  unused pictures make room, and what still does not fit is drawn at the
  console's resolution. The log names each case.
- **1280x1024 is faster on a card with 64 MB.** The pictures drawn with one depth
  buffer on the console now share one here too, and pictures of the menus leave
  the card when a race needs the room: 28 MB in all instead of 41. The start of a
  race with 8 cars on a GeForce4 Ti 4200 runs at 12.2 frames per second instead
  of 8.9.
- **Textures nobody draws with any more leave the card.** The runtime kept every
  texture it had ever made: the pictures of the menus and each stretch of track
  already driven. After 150 s of a race that was 64 MB, 11 of them in use, on a
  card with 64. With less than 32 MB free it now gives up what was not drawn with
  for 300 frames, two at most in a frame. Car paints stay ten times as long, since
  the processor has to decode them again.
- **The car choice has its backdrop.** It was black behind the car. The game clears
  only the alpha of the picture there, and Direct3D 9 cleared the colours with it.
- **The reflection under the car has the colour of its paint.** Its combiners need
  more than one pass on a GeForce3/4, which was not allowed while a draw writes the
  stencil. It is allowed now where the stencil test always passes.

**Windows XP**

- **Quit Game closes the game from a race.** Pressing A did nothing: the check of
  the game's own state did not know where this program keeps small blocks of
  memory. `forza/tests/quit_menu` covers it.
- **The game no longer stands still for good now and then**, as once at the title
  screen. One thread woke another just as the other's wait ran out, and Windows XP
  has no condition variables: their replacement in the program could wait for ever
  there. The runtime has its own now.

### 0.17.90 (28 December 2026)

**Clean runs (runtime forza-2026.12.28.1)**

- **With the logs off, nothing is measured for them.** The frame rate and the
  draws in the title bar, the clocks around each OpenGL call and the time of
  the pushbuffer thread were taken whether or not anything read them. They now
  follow "Graphics log lines" on the Diagnostics page. With it off the title bar is the
  game's name alone.
- **The Windows XP build never shows them in the title bar**, whatever the logs
  say.
- **The direction of the racing line is computed by the C version.** It compared
  the line's class with a wrong address, so the translated function ran every
  time. The result is the same. `forza/tests/hot_equiv` covers it.

**Windows XP**

- **`build.cmd <game folder> --xp` makes the 32-bit program for Windows XP**, byte
  for byte the one we run (README, section 6).
- **Direct3D 9 runs about 45% faster than OpenGL on an Athlon XP with a GeForce4
  Ti 4200**: 27.5 frames per second against 18.9 in a replay with 8 cars. It owns
  the full screen, keeps meshes in shared buffers and sends index lists that do
  not change once.
- **Functions of the race written by hand for old processors**
  (`forza/src/native`): tyres, drivetrain, car body, opponents and render states.
  `forza/tests/tree_replay` compares each with the translated function on
  recorded or synthetic calls.

**Settings window**

- **Direct3D 9 is named for slow PCs and OpenGL is experimental.** The "Low PC"
  preset picks Direct3D 9.
- **A page that imports the cars and tracks of your own Gran Turismo 4.** It asks
  for the disc image and, if you like, a texture pack, and makes a copy of the
  game with its own saves. The converters are not part of this project; the page
  shows only when `FZ_GT4_CONVERTER` names them, or an import is there already.

**Cars and the garage**

- **The game takes any number of cars.** It had room for 300, and a car with a
  number of 256 or more made it write over other data of the profile. With more
  than 300 in the game folder's `carlist.xml` the port keeps the list itself,
  and it reads the picture sheets after `CarIcons5.xpr`. `FZ_CAR_LIST=0` is the
  old behaviour, for the original game folder only.
- **A message instead of a damaged profile.** A profile, replay or ghost with an
  added car is not loaded with a game folder that lacks the car: a message names
  the car's number, the program ends, and the profile stays as it was last
  saved. See the README, section 3.
- **Long car lists are fast.** 871 cars of one maker took about 820 ms a frame
  in "Buy Cars", and take 7 ms now.
- **The garage shows the right picture of a car you buy.** It was black: the
  game draws the picture on the graphics card and reads it back, and the port
  gave it empty memory. Cars bought before keep the black picture until the game
  draws it again. `RECOMP_NV2A_CPU_READ=0` is the old behaviour. The runtime's
  part is `nv2a_cpu_read()`, for all four graphics back ends;
  `tests/nv2a_cpu_read` covers it, and `forza/tests/car_list` and
  `forza/tests/text_rows` the lists.
- **A Drivatar saved with fewer tracks than the game folder has stays whole.**
  The game wrote a few bytes of other memory into its index when it saved it
  again. `forza/tests/track_stats` covers it.
- **Added tracks no longer hang the menus.** The track menu made 50 track signs
  and took the sign of a track without looking at its number. A track with a
  later one broke the game's memory, and the game stood still in a menu later
  on. The menu now has every sign the sheet has room for (60), and a track with
  a number beyond that is listed without a sign. `forza/tests/track_signs`
  covers it.
- **An existing lift must be made again**: the port replaces more of the game's
  functions. `build.cmd` without `--skip-pipeline` does it, and the build stops
  with a message on an old one.

**Settings window**

- **A "High quality" preset** beside "Low PC": Direct3D 11, 2x2 supersampling,
  16x anisotropic filtering, sharp cut-outs, the shader pre-cache, the executor
  on two threads, high detail cars, track and textures, and a **texture cache of
  8192**. High detail with the default of 2048 made up to 1200 textures again in
  every frame of a Tokyo race with 8 cars. Resolution, window, frame rate, sound
  and logs stay as they are. Changing any setting turns the preset to Custom.
- **The sound engine is the first row under "Audio", and the rows below follow
  it.** It used to sit under "Game", and the settings of both engines were
  listed whichever was chosen. The emulated Xbox sound chip lists its DSP
  effects, the effects engine while those are on, and on the Diagnostics page
  the audio output log; DirectSound lists its own effects. The distance of the
  engine sounds and the output are there with both. A row that is not listed
  keeps its saved value. In `launcher.h`,
  `recomp_launcher_place_title_setting()` puts a title's setting in one of the
  runtime's sections, and `recomp_launcher_show_only_with()` ties a row to
  another setting's value.
- **With the DSP effects off, the OpenAL effects engine is off too.** It was
  sent to the runtime whatever the effects setting said, and played the reverb.
- **The graphics API list holds only what the build has.** The CMake options
  `XBOXRECOMP_NV2A_GL` and `XBOXRECOMP_NV2A_D3D9` (both on by default) leave a
  back end out, and its entry with it. Without Direct3D 11 on the PC the list
  starts with OpenGL. `tests/launcher_settings` covers the order, the
  conditions and the list for each combination.

**Texture packs and file reads (runtime forza-2026.12.27)**

- **The pictures of a texture pack load in the background.** Each was read and
  decoded in the frame that first drew it, up to 0.8 s for a large one. The
  game's own texture is drawn until the picture is ready.
  `RECOMP_TEX_PACK_AHEAD` is the memory in MB for pictures loaded before they
  are drawn.
- **No more "dirty disc" from a read that finished in two steps.** The game could
  take a buffer whose data had not arrived yet. Seen on a PC with one processor.
- **OpenGL** tries a texture the driver refused less and less often, and takes
  memory for vertices made by the CPU only where there are any.

**Graphics and guest threads (runtime forza-2026.12.25)**

- **Direct3D 11 at 16:9 shows clean reflections.** The faces of the cube map
  were a quarter unwritten, and car paint and glass showed coloured noise.
- **Direct3D 9 draws the road and the cars right, and faster.** Long combiner
  programs run as ps_2_x, where they fell back to one texture before. Textures
  are read again only when the title wrote them. One race at 2560x1440 went
  from 27 to 97 frames a second. `RECOMP_NV2A_D3D9_TEXCACHE=frame` is the old
  behaviour.
- **OpenGL shows car damage.** It sent only the first of a volume texture's
  slices, the undamaged paint. `RECOMP_NV2A_GL_VOLUME=0` is the old behaviour.
- **OpenGL and Direct3D 9 draw at the chosen resolution.** They drew at 640x480
  and stretched the picture.
- **A write to memory the graphics back end is watching is no longer lost.** A
  texture or mesh could stay old until the title wrote it again.
- **Guest threads** start suspended when the title asks for it, and one that is
  suspended while it waits for the guest CPU no longer holds up the others. A
  title that copies its `jmp_buf` returns to the right frame.
- **The sound chip's DSPs** load their program again each time they leave reset.
- The shaders changed, so the first race compiles them again and draws some
  objects late.

Direct3D 11 is as fast as with the runtime before, 324 and 325 frames a second
on the benchmark replay.

**Vulkan, sound chip and pushbuffer, from the MIT fork [recomplicated/xboxrecomp](https://github.com/recomplicated/xboxrecomp)**

- **A Vulkan back end** (`RECOMP_NV2A_BACKEND=vk`, or "Vulkan (experimental)" in
  the settings window). `build.cmd` downloads the headers it is compiled with;
  Direct3D 11 stays the default and is still faster. It needs a Vulkan
  1.3 driver. The first race in a new folder, or after a change of its shaders,
  stutters while the driver compiles them; later ones do not. The window lists
  it only where the graphics driver has Vulkan, and the game is drawn with
  Direct3D 11 where it cannot start.
- **The settings window lists what the chosen graphics API acts on.** Edge
  smoothing (FXAA or SMAA) comes with Vulkan; the texture cache, shader
  precache, cut-out textures, texture packs, performance overlay and frame-time
  log with Direct3D 11; anti-aliasing, anisotropic filtering, vsync and the
  executor pipeline with those two. Hidden rows keep their choices. The frame
  rate limit now holds with Vulkan and Direct3D 9 too, and "HUD and text
  edges", which no longer did anything, is gone.
- **The emulated sound chip** counts the methods waiting in its queue
  (`PIO_FREE`), pauses and synchronises voice lists as the hardware does, and
  resamples over eight points (`RECOMP_APU_RESAMPLE=linear`: two, as before).
- **Immediate vertices carry only the attributes the title wrote**
  (`RECOMP_PB_IMM_COMPACT=0`: all sixteen).

**Runtime: per-event diagnostics are capped by default**

A sampling profile of one title put 48% of its main thread in `WriteFile` while
stderr went to a slow disk, and about 14% on an NVMe drive: the runtime wrote a
line, and flushed it, for every file read, path translation, open and event.
Moving the log took that title from about 22 to 47 fps. Warnings, errors, crash
reports and the one-time boot lines are unchanged. What changed, and the switch
for each:

- **`[READ]`, `[PATH]`, the `[FILE]` line of each successful `NtCreateFile` and
  `[BRIDGE] NtCreateEvent` print their first 16 lines each, then one
  `[IO] ... RECOMP_IO_TRACE=1 prints every one` notice.** `RECOMP_IO_TRACE=1`
  prints every line, as before; `0` is off. Failures are not capped: a failed
  open still prints `FAILED` every time (unless `RECOMP_MISSING_FILES` has named
  the path), and a read that fails for any reason but the end of the file has
  its own 16 lines. `RECOMP_MISSING_FILES=all` still prints every successful
  open. A DVD IOCTL prints once per distinct code, which is what the line is
  for; under `RECOMP_IO_TRACE=1` every one prints.
- **`[KERNEL] summary` backs off.** The gap between summaries doubles from 2 s
  to a cap of 60 s, so a long run writes tens of lines of it, not a thousand.
  `RECOMP_KERNEL_SUMMARY=<seconds>` fixes the gap (`2` is the old rate) and `0`
  turns the summary off. The `[KERNEL] #N` call lines still follow
  `RECOMP_KERNEL_LOG_BUDGET`.
- **`[UNIMPL] untranslated instruction REACHED` prints once per address**, again
  at 10, 100, 1000 ... hits with the count, and reads `RECOMP_UNIMPL_TRAP` once
  instead of on every hit. The old cap was 50 lines in all, spent by whichever
  site ran first. `RECOMP_UNIMPL_TRAP=1` still stops at the first hit. *The
  function lives in the game project: copy `recomp_unimpl()` from
  `templates/new-game/src/recomp_manual.c` over your own, or it keeps its old
  output.*

`tests/kernel_io_trace` covers the caps and the switches, one process per mode,
and `tests/recomp_unimpl` builds the template's `recomp_unimpl()` and checks it.

**Kernel**

- **One folder per cache partition.** `\Device\Harddisk0\Partition3`,
  `Partition4` and `Partition5` (X:, Y: and Z:, the utility drives XAPI
  mounts for a title) used to share `<save_dir>/Cache`. A title that mounts
  two of them -- Forza Motorsport puts Z: on Partition5 and its secondary
  utility drive N: on Partition4 -- saw `N:\x` and `Z:\x` as one file, and
  formatting one partition threw away the other's files. Each now has
  `<save_dir>/Cache/PartitionN`; `Z:` opened without a mount is Partition5.
  Files an earlier build left in `<save_dir>/Cache` itself are not moved
  (nothing says which partition they were on): the title rebuilds its
  caches, the runtime says once that they are there, and deleting them
  reclaims the space. `TitleCache`, `UDATA` and `TDATA` are unchanged.
- **`RECOMP_CACHE_DIR=<dir>`** puts the cache partitions on another drive,
  independent of the save dir; the saves stay where they are.
- **`RECOMP_CACHE_VOLATILE=1`** empties the cache partitions at every start
  and resets their images, so the title sees a first boot each run, as if
  the caches were memory; on Windows what it writes there is
  `FILE_ATTRIBUTE_TEMPORARY`, so the OS keeps it in memory while it can.
  Only `<cache_dir>/Partition3` to `/Partition5` are ever emptied, and not
  at all when the cache root is empty, relative, a drive root or inside a
  save tree. Both backends. `tests/kernel_path` covers the mapping, the root,
  the wipe and its guards. See `src/kernel/README.md`, *Path Setup*.
- **`RECOMP_XBOX_KEYS=<file>` makes the key exports real.** XAPI signs save
  games with HMAC-SHA1 keyed from `XboxSignatureKey` and `XboxHDKey`, which
  the runtime exported as zeros: a title computed signatures no console would
  accept, so it rejected the saves a console had written and wrote ones a
  console would reject. The keys come from your own console, in a local text
  file (`XboxCertificateKey = <32 hex digits>`, `XboxHDKey = <32 hex digits>`,
  one per line) that only the variable names; there is no default location.
  The exports are filled before the title's entry point: `XboxHDKey`
  as given, `XboxSignatureKey` and the alternate keys derived from the XBE
  certificate. The toolkit ships no key, a log line names a key only by the
  first 8 hex digits of its SHA-256, and without a usable file the exports
  stay zero with one notice. `tests/kernel_console_keys` checks it with
  synthetic keys. See *Console keys for save signatures* above and
  `src/kernel/README.md`.
- **XAPI fibers work: `recomp_fiber_switch()`.** `SwitchToFiber` is a guest
  stack switch (store esp in the fiber it leaves, load it from the one it
  enters, pop and return), and a lifted `ret` returns to its C caller
  instead: a new fiber's start routine never ran, and a title that does its
  profile and save loading on a fiber (Forza Motorsport) froze there. The
  runtime now runs each guest stack that is switched to on a host fiber
  (Windows fibers, `ucontext` elsewhere): a title's hand-written
  `SwitchToFiber` calls `recomp_fiber_switch(resume_esp, first_run)` where
  the original loads esp, and `recomp_fiber_release()` from its
  `DeleteFiber`. A context resumes only on the host thread it last ran on
  (thread-local register addresses are cached across calls); a switch from
  another thread is refused and reported. `tests/recomp_fiber` covers start,
  resume, register and SEH-head preservation, self-switch, the cross-thread
  refusal and release. See `src/kernel/README.md`, *Fibers*.
- **`RECOMP_DEBUG_WINDOW=1`: a live view of every guest thread.** A second
  window (Windows) refreshes once a second with the frame count and fps,
  the guest CPU's owner, and for each guest thread the kernel call it is in
  and for how long, the nesting that led there, and its host call stack
  named from the linker map (`<exe>.map`, or `RECOMP_DEBUG_MAP`): lifted
  functions as `sub_XXXXXXXX`, plus guest names from `RECOMP_DEBUG_NAMES`;
  then the suspended fibers. F12 there asks for a state snapshot, and the
  text copies to the clipboard. The thread registry the snapshots use now
  comes on for either variable. `tests/debug_window` covers the map, the
  names and the text of a live capture. See `src/kernel/README.md`,
  *Live debug window*.
- **`RECOMP_PROFILE`: where the time goes, per guest function.** A build
  option (off by default; `-DRECOMP_PROFILE=ON` in a separate build tree)
  that times every call through `RECOMP_ABI_CALL` -- direct calls, guarded
  indirect arms, and the dispatch of `RECOMP_ICALL*` and `RECOMP_ITAIL` --
  on per-thread shadow stacks, one per host fiber. Per function: calls,
  inclusive min / max / total and self time; per caller->callee pair:
  calls. Dumped to `RECOMP_PROFILE_OUT/profile.json` every
  `RECOMP_PROFILE_EVERY_S` seconds, at exit and on F12. Composes with
  `RECOMP_ABI_CHECK` and `RECOMP_CALL_PROFILE`; a longjmp or a lost fiber
  switch is resynchronised and counted. About 15 ns per call on the test
  machine (60 M profiled calls/s against 775 M plain); nothing at all when
  off. `tools/xprofile.py` imports dumps into SQLite and answers `top`,
  `diff` and `todo` (unnamed functions by calls x self time: the naming
  queue). `tests/recomp_profile` and `tools/test_xprofile.py` cover it.
  See `src/kernel/README.md`, *Timing profile*.

**Graphics**

- **The pushbuffer executor can draw on the GPU (phase A).**
  `RECOMP_NV2A_BACKEND=d3d11` (with `RECOMP_PB_EXEC`) hands each batch to a
  D3D11 back end instead of the CPU rasteriser, which runs a 3D race at about
  2 fps. A new interface, `src/kernel/nv2a_gpu_backend.h`, passes what the
  title asked for rather than CPU-transformed triangles: the vertex arrays as
  laid out, the indices and primitive, the vertex program (program memory and
  constants) or the fixed-function state, texture stages 0-3, the raw
  combiner registers, the surfaces and the blend/depth/stencil/cull/alpha
  state, plus clears and the flip. The back end (`src/video/nv2a_d3d11.c`)
  runs vertex programs as HLSL written from the interpreter's own decoding
  (`src/kernel/nv2a_vsh_hlsl.c`), fixed-function transform and lighting in a
  built-in shader, uploads and caches textures from guest memory, keeps
  colour and depth targets on the GPU and presents them through the
  framebuffer window at the flip. Pixels are texture stage 0 times the
  diffuse colour for now: combiners (phase B), render-to-texture and guest
  readback (C) and the fast paths (D) follow. Off by default; a project
  created from `templates/new-game` calls `nv2a_d3d11_install_from_env()`,
  an existing one adds that call after `xbox_kernel_bridge_init()`.
  `RECOMP_NV2A_D3D11_WARP=1` renders on WARP. `tests/nv2a_gpu_d3d11` draws
  the same pushbuffer scenes through both paths on a WARP device and
  compares the images. See `src/kernel/README.md`, *GPU back end*.

**Input**

- **A port's own key map, and the player's.** The keyboard pad
  (`RECOMP_KEYBOARD`) resolved one fixed map. A port now installs the keys
  that suit its title before the guest runs
  (`xbox_InputKeyboardSetBindings`, from the map text
  `xbox_InputKeyboardMapParse` reads: `a = Enter, E`, `right_trigger = W`,
  one control per line), and `RECOMP_KEYBOARD_MAP=<file>` puts the player's
  lines on top of either without a rebuild. Found porting a racing title
  whose menus want A on Enter and whose triggers want W and S, which the
  fixed map put on 1 and 3.
- **`RECOMP_KEY_SCRIPT`** presses keys on a timeline, `RECOMP_PAD_SCRIPT`'s
  syntax with key names (`30000:escape:300,45000:enter`), through the same
  bindings as a real key: it drives a title with nobody at the keyboard and
  shows that a key reaches it. `tests/input_keyboard_bindings` checks the
  map text, the port's map, the file and the script
  (see [src/input/README.md](src/input/README.md)).
- **`RECOMP_INPUT_DIAG` prints the USB pad's report as it changes**
  (`[INPUT] pad0 report: digital=0x10 ...`), beside its once-a-second
  sample, which caught a 300 ms press about one time in three and so could
  not say whether a press it did not show had left.

