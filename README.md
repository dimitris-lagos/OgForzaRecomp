# OgForzaRecomp

A PC port of the original Xbox **Forza Motorsport** (2005), built with
[xboxrecomp](https://github.com/sp00nznet/xboxrecomp), a static recompiler for
Xbox executables. The game's code is translated to C and compiled for
Windows 10/11 (64-bit, Direct3D 11) from **your own copy of the game**.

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

Everything else (capstone for Python, SDL3, the Vulkan headers, the gamepad
database) is downloaded by the script at fixed versions, checked by SHA-256, into `deps\`.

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

## 3. Play

Run `out\forza_recomp.exe`. A settings window opens first:

- **Files**: the game folder is already set by the build. Optionally, your
  saves folder (`UDATA`, `TDATA`) and your console's key file (without it the
  game rejects saves written by your console; new saves work normally).
- **Graphics**: resolution (up to 4K), anti-aliasing, vsync, frame rate. The
  graphics API list holds the ones your build has. Direct3D 11 is the default
  and the fastest. Vulkan (experimental) needs a Vulkan 1.3 driver, and its
  first race stutters while the driver compiles the shaders. The rows below the
  list are the ones the chosen API acts on: edge smoothing (FXAA, SMAA) comes
  with Vulkan, texture packs with Direct3D 11.
- **Audio**: the sound engine comes first, either the Xbox's own sound chip
  (emulated) or DirectSound on a software mixer. The rows below it are the
  settings of the engine you chose; the other engine's keep their values.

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

## Layout

| Path | What |
|---|---|
| `xboxrecomp/` | submodule: the [xboxrecomp fork](https://github.com/dimitris-lagos/xboxrecomp) this port builds on (runtime, recompiler, tools), pinned to a tagged commit |
| `forza/` | the game project: `src/main.c`, `src/recomp_manual.c` (hand-written functions), `seed_functions.json`, `mmio_functions.json`, `CMakeLists.txt`, `build.py`, `tools/gp_replay` (audio effects, section 5) |
| `retro/` | scripts and notes for old PCs (Windows XP, 32-bit) |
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
hand (`forza/src/recomp_manual.c`).
