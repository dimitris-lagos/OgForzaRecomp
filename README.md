# OgForzaRecomp

A PC port of the original Xbox **Forza Motorsport** (2005), built with
[xboxrecomp](https://github.com/sp00nznet/xboxrecomp), a static recompiler for
Xbox executables. The game's code is translated to C and compiled for
Windows 10/11 (64-bit, Direct3D 11) from **your own copy of the game**. There is
also a 32-bit build for old PCs with Windows XP (section 6).

This repository holds no game files, no generated code and no keys. You
provide the game; `build.cmd` does the rest.

## 1. What you need (once)

| What | Where from | Note |
|---|---|---|
| Git | git-scm.com | to clone |
| Python 3.10 or newer | python.org | tick "Add python.exe to PATH" when installing |
| Visual Studio 2019 or 2022 (Community is fine) | visualstudio.microsoft.com | the **"Desktop development with C++"** workload (it brings the Windows SDK and CMake) |
| The game's folder | your own dump of the disc | `default.xbe` and the media folders, **retail v1.0** |
| ~15 GB free disk, 16 GB RAM | | the generated code is large |

Everything else (capstone for Python, SDL3, the Vulkan headers, AMD's FSR,
the gamepad database) is downloaded by the script at fixed versions, checked by SHA-256, into `deps\`.

## 2. Build

```
git clone --recurse-submodules https://github.com/dimitris-lagos/OgForzaRecomp.git
cd OgForzaRecomp
.\build.cmd ..\ForzaMotorsport
```

Replace `..\ForzaMotorsport` with the folder that holds `default.xbe`,
relative to the checkout (an absolute path works too; quote it if it has
spaces). The script:

1. checks for Python, Visual Studio with C++, and CMake;
2. downloads the dependencies into `deps\`;
3. checks that `default.xbe` is the retail v1.0 build the port was made for;
4. translates the game's code to C (`work\pipeline\`, ~10-20 minutes);
5. compiles it with MSVC (`work\build\`, 15-60 minutes depending on the PC);
6. puts the result in `out\`.

If a step fails, it says which one and where its log is
(`work\pipeline\logs\`, `work\configure.log`, `work\build.log`).

| Option | What it does |
|---|---|
| `--out <folder>` | put the game somewhere other than `out\` |
| `--jobs <N>` | projects built in parallel (default 4; fewer = less RAM) |
| `--no-ltcg` | faster, lighter build; slightly slower game |
| `--skip-pipeline` | rebuild without translating the code again |
| `--any-xbe` | build from a different `default.xbe` (it will almost certainly not run) |
| `--gp-recording <file>` | less CPU for the audio effects (section 5) |
| `--profile <file>` or `none` | another profile (a zip with `forza.pgd`), or none. The script downloads ours: it arranges the program by how often each function ran, for 7 to 10% more frames per second on Direct3D 11. It is used only after section 5 and with compiler 14.29.30133 of Visual Studio 2019 |
| `--xp` | the 32-bit program for Windows XP instead (section 6) |

## 3. Play

Run `out\forza_recomp.exe`. A settings window opens first:

- **Files**: the game folder is already set by the build. Optionally, your
  saves folder (`UDATA`, `TDATA`) and your console's key file (without it the
  game rejects saves written by your console; new saves work normally).
- **Graphics**: resolution (up to 4K), anti-aliasing, vsync, frame rate. The
  graphics API list holds the ones your build has. Direct3D 11 is the default
  and the fastest. Vulkan (experimental) needs a Vulkan 1.3 driver. It
  compiles its shaders behind the starting title; the first races of a new
  build may still stutter a little. Direct3D 9 is for
  slow PCs, and the "Low PC" preset picks it. OpenGL is experimental. The rows below the
  list are the ones the chosen API acts on: edge smoothing (FXAA, SMAA) and
  upscaling come with Vulkan, texture packs with Direct3D 11.
- **Upscaling** (Vulkan, off by default): AMD FSR 3.1 or 4.1 draws the 3D
  picture at a part of the resolution above, 67, 59, 50 or 33% ("Upscaling
  quality"), never below 640x480, and makes it as large as that resolution.
  4.1 needs a Radeon RX 6000 or newer, and its first use stops the game for
  about 10 seconds. It is no gain everywhere: on an RX 6650 XT, 640x480 to
  1440x1080 was slower than drawing the whole picture, and to 2560x1440
  FSR 4.1 alone takes about 10 ms a picture, whatever the percentage.
- **Audio**: the sound engine comes first, either the Xbox's own sound chip
  (emulated) or DirectSound on a software mixer. The rows below it are the
  settings of the engine you chose; the other engine's keep their values.

The same settings are in the game: **PC Settings**, above Credits in the
Options menu, and in the pause menu of a race above Quit Game. Most of them
change at once. The others, such as the sound engine and the track textures,
are saved and need the game to start again, which the menu offers: from the
Options menu your profile is saved first, from a paused race nothing is saved.
`FZ_PC_SETTINGS=0` in the environment leaves the entry out.

Everything the game writes (settings, logs, cache) goes to `out\runs\`.
Xbox/XInput or SDL gamepads, or the keyboard (arrows, W/A/S/D, Enter, Esc).

To end the game from its own menus: **Start** in the main, career, garage,
options, scoreboards or Drivatar menu asks: A saves your profile and ends, Y
ends without saving, B goes back (without a profile there is nothing to save,
and A ends). **Quit Game** at the end of the pause menu in a race ends without
saving. On the keyboard Start is Enter, and A, B, Y are Z, X, V; in those six
menus Enter no longer selects an entry, Z does.
`FZ_QUIT_MENU=0` in the environment gives the original menus.

The game has room for 300 cars. When the game folder has more in its
`carlist.xml`, the port keeps the list itself, and it also reads the picture
sheets after `CarIcons5.xpr`. `FZ_CAR_LIST=0` in the environment gives the
original list. That is only for the original game folder: one with more than
300 cars does not run that way.

The game knows no tyres for dirt or snow. An added course can ask for them with
a file `tyres.txt` in its folder (`media\Tracks\<course>`) that says `dirt`,
`snow` or `ice`: while it is loaded every car, yours and the computer's, has
them. Nothing is bought or saved, and no other course changes. Replays and
ghosts hold what the driver did, so those recorded on such a course before it
had the file no longer fit. `FZ_COURSE_TYRES=0` in the environment leaves the
cars on their own tyres everywhere.

The game's files of best laps have room for 27 courses, 22 of them its own. The
best laps of an added course are kept in a file of their own beside them,
`BestLapsByName`, by the name of the course: another order of the courses or
another game folder mixes nothing up. Times that an older build of the port
wrote into the five free places are taken over by the courses that have these
places when the new build first runs, so start it once with the course list you
have before you change that list.

A car file can hold an added car twice: in the game's own materials, and as the
pieces of Gran Turismo 4, which the port then draws the way that game does.
**Gran Turismo 4 race cars** in the settings chooses between the two, also in
the pause menu. No such car comes with the port, and other cars stay as they
are.

**A profile that owns an added car belongs to that game folder and to this
port.** The saves are the same for every game folder. With a folder that lacks
the car, the port ends with a message that names the car's number, and leaves
the profile as it is. The same message ends the program when you choose
"Profile to Profile" with a profile that owns such a car, or open a replay or
ghost with one; the replay or ghost does it each time until you remove its
file. An older build of the port or the console has no such check and may
damage the profile. Keep a copy of your saves before you buy or win an added
car.

## 4. Update

```
git pull --recurse-submodules
.\build.cmd ..\ForzaMotorsport
```

`deps\`, `work\` and `out\` are not in git; `out\runs\` (settings, saves the
game wrote) stays as it was.

## 5. Optional: audio effects compiled ahead of time

The game's audio effects are a program for the Xbox's sound DSP, which the port
interprets. Compiled ahead of time it takes about 0.1 CPU core less; the sound
is the same. It is the game's code, so you make it from your own copy:

1. Record a few frames of it during a race (from `out\`, in a command prompt;
   the recording starts 3 minutes after the game's sound does, so be in a race
   by then):
   ```
   set RECOMP_APU_GP_RECORD=gp.rec
   set RECOMP_APU_GP_RECORD_AT=270000
   forza_recomp.exe
   ```
2. Build again with it:
   ```
   .\build.cmd ..\ForzaMotorsport --skip-pipeline --gp-recording out\gp.rec
   ```

The result (`forza\src\gp\gp_effects.c`, not in git) is used by every later
build; delete it to go back to the interpreter.

## 6. Windows XP (old PCs)

The same sources make a 32-bit program for Windows XP that needs SSE but no
SSE2. The PC it was tested on is an Athlon XP: with a GeForce4
Ti 4200 a replay with 8 cars on Silverstone Short runs at about 32 frames per
second with Direct3D 9, with the reduced settings of `run_forza_xp.cmd`.

You build it on a PC with Windows 10/11 and copy the result over.

1. In the Visual Studio Installer (2019 or 2022), tab "Individual components",
   add both of these:
   - **MSVC v142 - VS 2019 C++ x64/x86 build tools (v14.29-16.11)**
   - **Windows 10 SDK (10.0.19041.0)**
2. Build:
   ```
   git clone --recurse-submodules https://github.com/dimitris-lagos/OgForzaRecomp.git
   cd OgForzaRecomp
   .\build.cmd ..\ForzaMotorsport --xp
   ```
   It takes the steps of section 2, in `work\xp\`, and puts
   `forza_recomp.exe` and `run_forza_xp.cmd` in `out-xp\`. Keep `--jobs` at 4 or
   lower: the compiler needs a lot of memory here.
3. Copy the two files to a folder on the XP PC, and the game's folder to
   `input\game` below it, so that `input\game\default.xbe` is there.
4. Prepare the XP PC once, as [retro/README.md](retro/README.md) says (boot
   entry with `/3GB`, DirectX runtime, driver). Then start `run_forza_xp.cmd`.

**The same program as ours, byte for byte.** With the same `default.xbe`, the
compiler and SDK above and a released version of this repository, the build gives
exactly the `forza_recomp.exe` we run ourselves. The script checks the compiler
and the libraries before it starts, and at the end compares the program with the
SHA-256 in [retro/xp-build.sha256](retro/xp-build.sha256) and says whether they
are identical. If yours differ (Visual Studio has several updates of the same
version number), it names the files and builds anyway. The program works the
same.

The compiler arranges the program by a profile: how often each function ran in a
race. The script downloads ours from this repository's releases and checks it.
It holds names and counts, none of the game's code. `--profile none` builds
without it (slower), and `--profile train` makes a program that records a new one.

## Layout

| Path | What |
|---|---|
| `xboxrecomp/` | submodule: the [xboxrecomp fork](https://github.com/dimitris-lagos/xboxrecomp) this port builds on (runtime, recompiler, tools), pinned to a tagged commit |
| `forza/` | the game project: `src/main.c`, `src/recomp_manual.c` (hand-written functions), `seed_functions.json`, `mmio_functions.json`, `CMakeLists.txt`, `build.py`, `tools/gp_replay` (audio effects, section 5) |
| `forza/src/native/` | functions written by hand, in the 32-bit and the 64-bit build |
| `retro/` | scripts and notes for old PCs (Windows XP, 32-bit, section 6) |
| `CHANGELOG.md` | runtime changes made for this port |

Runtime changes go to the fork first and, where they help other titles,
upstream to [sp00nznet/xboxrecomp](https://github.com/sp00nznet/xboxrecomp).

## License

MIT (see `LICENSE`). Parts that follow other projects are listed in `NOTICE`.
The xboxrecomp submodule has its own licences: MIT, with files from xemu under
the LGPL.

Forza Motorsport is a trademark of Microsoft; this project is not affiliated
with it. The repository holds none of the game's files and no code generated
from them. Some of the game's functions are replaced by versions written by
hand (`forza/src/recomp_manual.c`, `forza/src/native/`).
