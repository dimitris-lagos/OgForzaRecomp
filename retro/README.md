# Old PCs: Windows XP, 32-bit

The port also runs on period hardware: Athlon XP / Pentium 4 HT, nForce2,
GeForce3/4 Ti (OpenGL), Sound Blaster Live!/Audigy with OpenAL, Windows XP SP3.
It is experimental: about 10 fps in a race with 8 cars (15-20 with fewer cars
or lighter tracks) on an Athlon XP + GeForce4 Ti 4200,
with sound on the card. The single core is full: the game thread and the graphics executor
take most of it. Measured runs, per version: [PERFORMANCE-HISTORY.md](PERFORMANCE-HISTORY.md).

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

## Building the XP exe (by hand for now)

Needs Visual Studio 2019 (v142 toolset) and `YY_Thunks_for_WinXP.obj` from
[YY-Thunks](https://github.com/Chuyu-Team/YY-Thunks) v1.2.3 (MIT).

1. Generated code for 32-bit: the pipeline as in `forza/build.py`, with
   `--mmio-functions forza/mmio_functions_addrmask.json` instead of
   `mmio_functions.json`.
2. Configure (32-bit, folded addresses, SSE without SSE2, XP):
   ```
   cmake -S forza -B <build> -G "Visual Studio 16 2019" -A Win32
         -DXBOXRECOMP_DIR=xboxrecomp -DRECOMP_GEN_DIR=<gen>
         -DXBOXRECOMP_ADDR_MASK=ON -DXBOXRECOMP_X86_ARCH=SSE
         -DXBOXRECOMP_XP_TARGET=ON -DXBOXRECOMP_XP_THUNKS_OBJ=<YY_Thunks_for_WinXP.obj>
         -DXBOXRECOMP_BUILD_TESTS=OFF -DFORZA_LTCG=OFF
   cmake --build <build> --config Release --target forza_recomp -- /m:4
   ```
3. On the XP PC: `forza_recomp.exe`, the game's files and `run_forza_xp.cmd`.
   Before the first run: boot with `/3GB /USERVA=3030`, install the DirectX
   June 2010 runtime (xinput1_3), OpenAL 2.0.7 and the GPU's driver.
