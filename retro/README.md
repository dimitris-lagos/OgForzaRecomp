# Old PCs: Windows XP, 32-bit

The port also runs on period hardware: Athlon XP / Pentium 4 HT, nForce2,
GeForce3/4 Ti, Windows XP SP3. It is experimental. On an Athlon XP with a
GeForce4 Ti 4200 a replay with 8 cars on Silverstone Short runs at 32 frames
per second on average (1% low 19) with Direct3D 9, and at 18.9 with OpenGL, both
with the reduced settings of `run_forza_xp.cmd`. The single core is full: the
game thread and the graphics executor take most of it. Measured runs, per
version: [PERFORMANCE-HISTORY.md](PERFORMANCE-HISTORY.md).

## Scripts

| Script | What |
|---|---|
| `run_forza_xp.cmd` | start the game on XP (OpenGL or Direct3D 9 back end, audio on the card, full logs under `runs\`) |
| `make_3gb_default.cmd`, `add_3gb_boot_entry.cmd` | a boot entry with `/3GB /USERVA=3030` (required: without it the exe fails at start with "contiguous window at 0x80000000 ... failed") |
| `pci_audio_check.cmd` / `.vbs` | does Windows see the sound card |
| `copy_xp_dlls.cmd`, `pe_imports_check.py` | which imports XP lacks |
| `glprobe.c`, `alprobe.c` (+ `build_*.cmd`) | what the GPU's OpenGL and the OpenAL device can do |
| `xpshare.py` | copy files to and from an XP share (SMB1) |
| `xpvm.ps1`, `xpvm_qmp.py`, `make_iso.py` | XP in QEMU, for testing without the hardware |

## Building the XP exe

`.\build.cmd <game folder> --xp` in the root of the repository; see its
[README](../README.md), section 6. `xp-build.sha256` holds the SHA-256 of the
program of the last release, which that command reproduces byte for byte.

What it does beyond the 64-bit build:

- lifts with `forza/mmio_functions_addrmask.json` and the `xp` profile of the
  runtime's `tools.recomp.optimize`, which moves the title's floating point into
  host registers and drops dead ones;
- compiles for SSE without SSE2, with the title's addresses folded into 32 bits
  (`XBOXRECOMP_PRESET=xp`);
- links `YY_Thunks_for_WinXP.obj` of
  [YY-Thunks](https://github.com/Chuyu-Team/YY-Thunks) v1.2.3 (MIT, downloaded
  and checked), which supplies what Windows XP lacks;
- uses the functions of `forza/src/native/`, written by hand for this processor;
- lays the program out by the profile of a race.

## Preparing the XP PC (once)

1. Boot with `/3GB /USERVA=3030`: `add_3gb_boot_entry.cmd`.
2. Install the DirectX June 2010 runtime (xinput1_3) and the graphics card's
   driver; OpenAL 2.0.7 only for the audio mode `card`.
3. Put `forza_recomp.exe` and `run_forza_xp.cmd` in one folder, and the game's
   files in `input\game` below it. For saves of your own console, its key file
   goes to `keys\console-keys.txt`.

`run_forza_xp.cmd` starts with Direct3D 9 in full screen. `run_forza_xp.cmd gl`
takes OpenGL in a window, which is experimental.
