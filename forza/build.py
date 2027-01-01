"""Build the Forza Motorsport PC port from the game's own files.

    build.cmd <game folder> [--out DIR] [--jobs N] [--no-ltcg] [--skip-pipeline] [--any-xbe]
              [--gp-recording FILE] [--profile FILE|none]
    build.cmd <game folder> --xp [--profile FILE|none|train] [--jobs N] [--skip-pipeline]

<game folder> holds the game as dumped from the disc: default.xbe and the
media folders. Nothing is written into it. Everything this script makes goes
under the checkout:

    deps/    downloaded dependencies (capstone for Python, SDL3, the Vulkan
             headers, the pad database)
    work/    the lift pipeline's output (generated C) and the CMake build tree
    out/     the game: forza_recomp.exe, SDL3.dll, gamecontrollerdb.txt and
             runs/settings.ini pointing at <game folder>

Steps: check the prerequisites (Python 3.10+, Visual Studio 2019 or 2022 with
the C++ workload, CMake from PATH or from Visual Studio), fetch the
dependencies at fixed versions (checked by SHA-256), check that default.xbe
is the build the port was made for, lift it to C (xbe_parser, disasm,
func_id, abi_analysis, recomp), configure and build with MSVC, copy the
result to out/.

--xp makes the 32-bit build for Windows XP instead (README, "Windows XP"), in
work/xp and out-xp. With the compiler, the libraries and the profile named
below it comes out byte for byte as the one the port's author runs; the
script compares it with retro/xp-build.sha256 and says so.
"""
import argparse
import configparser
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).absolute().parent.parent     # the checkout
XR = ROOT / "xboxrecomp"                           # the runtime and the lift tools (submodule)
PROJECT = ROOT / "forza"

# The retail v1.0 default.xbe the generated code, the hand-written functions
# (forza/src/recomp_manual.c) and the seeds were made against.
XBE_SHA256 = "7ec434dd97b22026b91d494c8acb4359221174b34b2e464301ef7e86703da569"

CAPSTONE = "capstone==5.0.9"
SDL3_VERSION = "3.4.18"
SDL3_URL = ("https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/"
            "SDL3-devel-3.4.18-VC.zip")
SDL3_SHA256 = "78d84602ae616cfe26b33a73b7d3b9b6b56e8a6650e53d92c9c6ca938f747acd"
# The headers the Vulkan back end is compiled with; no SDK is needed.
VULKAN_VERSION = "1.3.282"
VULKAN_URL = ("https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/"
              f"v{VULKAN_VERSION}.zip")
VULKAN_SHA256 = "25b867bca1ca2989d2529e645cd848e16bb7c6292bd62a7ce190af89aa671bdc"
PADDB_URL = ("https://raw.githubusercontent.com/mdqinc/SDL_GameControllerDB/"
             "22a98f6339abf4b6ca6cb061443a70e4f7ab252d/gamecontrollerdb.txt")
PADDB_SHA256 = "0f17831b6a9e0e9fc2f52bf8ab1bef1d30ffd307d966c2118e556db345ea7e96"
# AMD FSR for the Vulkan back end: its headers, and the signed DLLs it is
# played with. They come from AMD and are under AMD's own licence.
FSR_VERSION = "2.4.0"
FSR_URL = ("https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/"
           f"v{FSR_VERSION}/Kits/FidelityFX/")
FSR_FILES = {                  # SHA-256
    "api/include/ffx_api.h":
        "4d9dcf243ef5efbf03340a02f16b51a22053243a22e8a9a0b3ce91c26982b4bf",
    "api/include/ffx_api_loader.h":
        "18d1901dbbc881e8131b91c65ad44bb3b4a1de6c31435d5b75236f16727ba80e",
    "api/include/ffx_api_matrix_helpers.h":
        "f37055b1980562b75295ac0ee3f4b60dd314c8c2f21a41b7d71d9f9070858bd5",
    "api/include/ffx_api_types.h":
        "53f07c113a9ba493f297656e4481b6539aed0afc9f3cc8da682aa477d270c46c",
    "api/include/vk/ffx_api_vk.h":
        "09ac1855bc4c2f711243d6982909385072ca3f8d30db44d1a82ee5bd637832ad",
    "docs/license.md":
        "32357259b965d6a8001e9e508ba60eda6034027c5923a7d226ffbaff813c2bfb",
    "signedbin/amd_fidelityfx_loader_vk.dll":
        "38a56a01fb3565c0757d9f5c1e4e69de4b65e5f2e5769b323b200dc1f142bab9",
    "signedbin/amd_fidelityfx_upscaler_vk.dll":
        "4a7e895af6e0b615d40a84d59eb8c2b1054ad91cdd0c739567940270d51bdab7",
    "upscalers/include/ffx_upscale.h":
        "13091e7fe5fd9c82b1fb7c044b9f08f664d9653f599d2ea500738709236fca4d",
}

# The sections the disassembler sweeps besides .text (the title's code lives
# in these too: middleware libraries and the game's own init/UI sections).
CODE_SECTIONS = ("BINK,BINK16,BINK16M,BINK16MX,BINK16X2,BINK32,BINK32A,BINK32M,BINK32MX,"
                 "BINK32X2,BINK4444,BINK5551,BINKYUY2,D3D,D3DX,DSOUND,FZFULLUI,FZGINIT,"
                 "WMADEC,XACTENG,XGRPH,XNET,XONLINE,XPP")

# --xp. The exe is a function of the sources, of these tools and of the profile.
XP_MSVC = "14.29.30133"        # the last v142 toolset (Visual Studio 2019 16.11): the folder's name
XP_SDK = "10.0.19041.0"
XP_TOOLS = {                   # SHA-256; the folders keep their names over updates
    "msvc": {
        "bin/Hostx64/x86/c1.dll": "c5620cbff19863ce5c32dbe8522bb24e0e90341e0ac7980f5d3fcfa42e8f0f03",
        "bin/Hostx64/x86/c2.dll": "0aa90d8f69445a692515bcc8a32beba2a9b4f037cc95b95fa45283cca45f7496",
        "bin/Hostx64/x86/link.exe": "1e1df946b3cb2942d7ae84294e7cb478ad0eeeb6f61afc3a54028678a50e395c",
        "lib/x86/libcmt.lib": "35faa79e17ab199662ab2646e55134ea0373afad50762edda2d550abab907561",
        "lib/x86/libvcruntime.lib": "6e41c9ce8fa96a408b4453a9f72f36366941ee3825a34edcc68fa43296384b6e",
    },
    "sdk": {
        "ucrt/x86/libucrt.lib": "c7fc69f7e79a2a8011a974c06a2c850f2186415ee408efc6d6b0d376a53c84f7",
    },
}
# What Windows XP lacks and the C library asks for (MIT).
YY_URL = "https://github.com/Chuyu-Team/YY-Thunks/releases/download/v1.2.3/YY-Thunks-Objs.zip"
YY_SHA256 = "4dc68ec8784e0afed7284e4393aec672873608161c3a5ae52faf618875d95b81"
YY_OBJ = "objs/x86/YY_Thunks_for_WinXP.obj"
# How often each function and branch ran in a race: the linker lays the
# program out by it. Counts and names, no code.
PROFILE_URL = "https://github.com/dimitris-lagos/OgForzaRecomp/releases/download/v0.17.90/forza-xp.pgd.zip"
PROFILE_SHA256 = "ace93d6b2513167ec8b1facce84e418b41f19ce53c06901eb97981fabef0cdfd"
# The same for the 64-bit build. It fits this compiler, whole-program
# optimisation and the audio effects program only; any other build goes
# without. An empty URL: none is published for this version.
PC_PROFILE_URL = "https://github.com/dimitris-lagos/OgForzaRecomp/releases/download/v0.17.111/forza-pc.pgd.zip"
PC_PROFILE_SHA256 = "1853d04040318b0673b83c1f041cca8e2773727f9e75a4f05cacd981c8268a17"
PC_MSVC = "14.29.30133"
PC_TOOLS = {
    "bin/Hostx64/x64/c1.dll": "a4f864509ab1933ab285d617eab673e225fbd7183a527be1f4b9be0f9624cae3",
    "bin/Hostx64/x64/c2.dll": "ad3d999355c5e9ceeebf63b4f8e00b23cba939ea59e484e4bd2bd6aa02b0baec",
    "bin/Hostx64/x64/link.exe": "7d80b89e242e2ab4d002c3b3508361a45691a01bd1f4be4d19eb765c8d319762",
}

VS_GENERATORS = {16: "Visual Studio 16 2019", 17: "Visual Studio 17 2022"}


def say(msg):
    print(f"[build] {msg}", flush=True)


def fail(msg):
    print(f"\n[build] ERROR: {msg}", file=sys.stderr, flush=True)
    sys.exit(1)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def download(url, dest, digest):
    if dest.exists() and sha256(dest) == digest:
        return
    say(f"downloading {url}")
    tmp = dest.with_suffix(dest.suffix + ".part")
    with urllib.request.urlopen(url, timeout=120) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    if sha256(tmp) != digest:
        tmp.unlink()
        fail(f"{url}: unexpected SHA-256 (download damaged or changed)")
    tmp.replace(dest)


def find_vs():
    """(installation path, major version) of the newest Visual Studio with MSVC x64."""
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                   "Microsoft Visual Studio", "Installer", "vswhere.exe")
    if not vswhere.exists():
        fail("Visual Studio not found. Install Visual Studio 2019 or 2022 with the"
             " 'Desktop development with C++' workload.")
    out = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                          "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                          "-property", "installationPath"],
                         capture_output=True, text=True).stdout.strip()
    ver = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                          "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                          "-property", "installationVersion"],
                         capture_output=True, text=True).stdout.strip()
    if not out or not ver:
        fail("Visual Studio has no C++ compiler. Add the 'Desktop development with C++'"
             " workload in the Visual Studio Installer.")
    major = int(ver.split(".")[0])
    if major not in VS_GENERATORS:
        fail(f"Visual Studio {ver} is not supported here; use 2019 or 2022.")
    return Path(out), major


def find_vs_xp():
    """(installation path, major version) of a Visual Studio that has the toolset of --xp."""
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                   "Microsoft Visual Studio", "Installer", "vswhere.exe")
    found = []
    if vswhere.exists():
        for prop in ("installationPath", "installationVersion"):
            found.append(subprocess.run([str(vswhere), "-all", "-products", "*", "-sort", "-property", prop],
                                        capture_output=True, text=True).stdout.split("\n"))
        for path, ver in zip(*found):
            major = int(ver.split(".")[0]) if ver.strip() else 0
            if major in VS_GENERATORS and (Path(path.strip()) / "VC/Tools/MSVC" / XP_MSVC / "bin/Hostx64/x86/cl.exe").exists():
                return Path(path.strip()), major
    fail(f"--xp needs the compiler {XP_MSVC}: in the Visual Studio Installer (2019 or 2022) add"
         " 'MSVC v142 - VS 2019 C++ x64/x86 build tools (v14.29-16.11)'.")


def check_xp_tools(vs_path):
    """Whether the compiler and the libraries are the ones the published build was made with."""
    sdk = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Windows Kits/10/Lib", XP_SDK)
    if not sdk.is_dir():
        fail(f"--xp needs the Windows SDK {XP_SDK}: add 'Windows 10 SDK (10.0.19041.0)' in the"
             " Visual Studio Installer.")
    same = True
    for base, files in ((vs_path / "VC/Tools/MSVC" / XP_MSVC, XP_TOOLS["msvc"]), (sdk, XP_TOOLS["sdk"])):
        for name, digest in files.items():
            if not (base / name).exists() or sha256(base / name) != digest:
                say(f"warning: {name} is not the version the published build was made with:"
                    " the program will work but not be identical")
                same = False
    return same


def pc_profile(a, vs_path, dep_dir):
    """The zip with the profile of the 64-bit build; None when this build goes without one."""
    tools = vs_path / "VC/Tools/MSVC" / PC_MSVC
    if a.profile == "none":
        why = "--profile none"
    elif a.no_ltcg:
        why = "--no-ltcg"
    elif not a.profile and not PC_PROFILE_URL:
        why = "none is published for this version"
    elif not (PROJECT / "src" / "gp" / "gp_effects.c").exists():
        why = "it needs the audio effects program (README, section 5)"
    elif any(not (tools / n).exists() or sha256(tools / n) != d for n, d in PC_TOOLS.items()):
        why = f"it needs the compiler {PC_MSVC} of Visual Studio 2019 16.11"
    else:
        packed = Path(a.profile) if a.profile else dep_dir / "forza-pc.pgd.zip"
        if not a.profile:
            download(PC_PROFILE_URL, packed, PC_PROFILE_SHA256)
        say(f"profile: {packed.name}")
        return packed
    say(f"built without a profile: {why}")
    return None


def find_cmake(vs_path):
    exe = shutil.which("cmake")
    if exe:
        return exe
    bundled = (vs_path / "Common7" / "IDE" / "CommonExtensions" / "Microsoft" / "CMake"
               / "CMake" / "bin" / "cmake.exe")
    if bundled.exists():
        return str(bundled)
    fail("CMake not found. Install it (cmake.org) or the 'C++ CMake tools for Windows'"
         " component of Visual Studio.")


def run(cmd, log=None, env=None, cwd=None):
    t0 = time.time()
    if log:
        with open(log, "w", encoding="utf-8", errors="replace") as f:
            rc = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, env=env, cwd=cwd).returncode
    else:
        rc = subprocess.run(cmd, env=env, cwd=cwd).returncode
    if rc != 0:
        if log:
            tail = Path(log).read_text(encoding="utf-8", errors="replace").splitlines()[-20:]
            print("\n".join(tail), file=sys.stderr)
            fail(f"step failed (exit {rc}); full log: {log}")
        fail(f"step failed (exit {rc})")
    return time.time() - t0


def capstone(dep_dir):
    dep_dir.mkdir(parents=True, exist_ok=True)
    pydir = dep_dir / "python"
    # From the installed package's metadata, without importing it: an import
    # loads capstone.dll into this process, and pip cannot replace it then.
    want = CAPSTONE.split("==")[1]
    have = any(p.name == f"capstone-{want}.dist-info" for p in pydir.glob("capstone-*.dist-info"))
    if not have:
        say(f"installing {CAPSTONE} into deps/python")
        run([sys.executable, "-m", "pip", "install", "--quiet", "--disable-pip-version-check", "--upgrade",
             "--target", str(pydir), CAPSTONE])
    return pydir


def deps(dep_dir):
    pydir = capstone(dep_dir)
    sdl_zip = dep_dir / f"SDL3-devel-{SDL3_VERSION}-VC.zip"
    download(SDL3_URL, sdl_zip, SDL3_SHA256)
    sdl_dir = dep_dir / f"SDL3-{SDL3_VERSION}"
    if not (sdl_dir / "cmake" / "SDL3Config.cmake").exists():
        with zipfile.ZipFile(sdl_zip) as z:
            z.extractall(dep_dir)
    vk_zip = dep_dir / f"Vulkan-Headers-{VULKAN_VERSION}.zip"
    download(VULKAN_URL, vk_zip, VULKAN_SHA256)
    vk_include = dep_dir / f"Vulkan-Headers-{VULKAN_VERSION}" / "include"
    if not (vk_include / "vulkan" / "vulkan_core.h").exists():
        with zipfile.ZipFile(vk_zip) as z:
            z.extractall(dep_dir)
    paddb = dep_dir / "gamecontrollerdb.txt"
    download(PADDB_URL, paddb, PADDB_SHA256)
    fsr = dep_dir / f"FidelityFX-{FSR_VERSION}"
    for name, digest in FSR_FILES.items():
        (fsr / name).parent.mkdir(parents=True, exist_ok=True)
        download(FSR_URL + name, fsr / name, digest)
    return pydir, sdl_dir / "cmake", vk_include, paddb, fsr


def pipeline(xbe, out, pydir, xp=False, reuse=False):
    """The game as C in out/gen. reuse: the analysis that is there, and the C too while it still fits."""
    env = dict(os.environ)
    env["PYTHONHASHSEED"] = "0"         # the same C from the same game, every time
    env["PYTHONPATH"] = os.pathsep.join([str(pydir), str(XR)])
    env["PYTHONIOENCODING"] = "utf-8"
    logs = out / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    gen = out / "gen"
    py = [sys.executable, "-m"]
    steps = [
        ("parse", py + ["tools.xbe_parser", str(xbe), "--json", str(out / "analysis.json")]),
        ("disasm", py + ["tools.disasm", str(xbe), "-o", str(out / "disasm"), "--analysis-json",
                         str(out / "analysis.json"), "-v", "--text-only", "--extra-sections",
                         CODE_SECTIONS, "--seed-functions", str(PROJECT / "seed_functions.json")]),
        ("funcid", py + ["tools.func_id", str(xbe), "-v", "-o", str(out / "func_id"),
                         "--functions", str(out / "disasm" / "functions.json"),
                         "--strings", str(out / "disasm" / "strings.json"),
                         "--xrefs", str(out / "disasm" / "xrefs.json")]),
        ("abi", py + ["tools.abi_analysis", str(xbe), "-v", "--disasm-dir", str(out / "disasm"),
                      "--func-id-dir", str(out / "func_id"), "--output-dir", str(out / "abi")]),
    ]
    # The translation and its passes: `pc`, or `xp` for a processor with SSE1
    # alone and few registers.
    lift = ["tools.recomp.optimize", str(xbe), "--profile", "xp" if xp else "pc", "--all", "--split", "250",
            "--disasm-dir", str(out / "disasm"), "--func-id-dir", str(out / "func_id"),
            "--abi-dir", str(out / "abi"), "--gen-dir", str(gen), "-o", str(out / "recomp"),
            "--exclude-manual", str(PROJECT / "src" / "recomp_manual.c"), "--mmio-functions",
            str(PROJECT / ("mmio_functions_addrmask.json" if xp else "mmio_functions.json")), "--back-edge-yield"]
    leaf = PROJECT / "src" / "recomp_leaf.h"
    if xp:
        lift += ["--no-sse-through-pointers"]
    else:
        text = pc_leaves(leaf.read_text(encoding="utf-8")).encode("utf-8")
        leaf = out / "leaves" / leaf.name
        leaf.parent.mkdir(exist_ok=True)
        leaf.write_bytes(text)
    lift += ["--leaf", str(leaf), "--manual"] + sorted(
        glob.glob(str(PROJECT / "src" / "*.c")) + glob.glob(str(PROJECT / "src" / "native" / "*.c")))
    if reuse:
        steps = []
        if subprocess.run(py + lift + ["--check"], stdout=subprocess.DEVNULL, env=env, cwd=str(XR)).returncode == 0:
            say("lift: reusing the translated code")
            return
    if gen.exists() and not list(gen.glob("optimize-manifest*.json")):
        shutil.rmtree(gen)          # made before tools.recomp.optimize, which now looks after it
    steps.append(("recomp", py + lift))
    for name, cmd in steps:
        say(f"lift: {name} ...")
        secs = run(cmd, log=logs / f"{name}.log", env=env, cwd=str(XR))
        say(f"lift: {name} done ({secs:.0f} s)")


# ceil and floor: for a NaN the C runtime's own also set the thread's errno,
# which the inline ones do not.
PC_NO_LEAF = ("002F8F46", "002F95E7")


def pc_leaves(text, host_sse=True):
    """recomp_leaf.h for the 64-bit build: without PC_NO_LEAF and, for a tree
    without host_sse, without the leaves that work in SSE registers."""
    for addr in PC_NO_LEAF:
        first = text.index(f"/* RECOMP_LEAF {addr} ")
        text = text[:first] + text[text.index("/* RECOMP_LEAF ", first + 1):]
    if not host_sse:
        text = text[:text.index("#if defined(RECOMP_HOST_SSE)")] + "#endif\n"
    return text


def gp_effects(recording, work, cmake, generator):
    """Compile the game's audio effects program (DSP code) ahead of time: the
    frames the player recorded give forza/src/gp/gp_effects.c, which the
    project's CMakeLists.txt picks up when it is there."""
    build = work / "gp_replay"
    say("audio effects: building gp_replay ...")
    run([cmake, "-S", str(PROJECT / "tools" / "gp_replay"), "-B", str(build), "-G", generator,
         "-A", "x64", f"-DXBOXRECOMP_SRC={XR / 'src'}"], log=work / "gp_configure.log")
    run([cmake, "--build", str(build), "--config", "Release"], log=work / "gp_build.log")
    dest = PROJECT / "src" / "gp" / "gp_effects.c"
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = work / "gp_effects.c"
    tmp.unlink(missing_ok=True)
    log = work / "gp_replay.log"
    with open(log, "w", encoding="utf-8", errors="replace") as f:
        rc = subprocess.run([str(build / "Release" / "gp_replay.exe"), str(recording), "--emit-c", str(tmp),
                             "--emit-name", "fz_gp_compiled"], stdout=f, stderr=subprocess.STDOUT).returncode
    # 1: some frames differ from the recording, which is normal (the game
    # wrote the DSP's memory during them); the C is complete either way.
    if rc not in (0, 1) or not tmp.exists():
        fail(f"gp_replay failed (exit {rc}); full log: {log}")
    if dest.exists() and dest.read_bytes() == tmp.read_bytes():
        tmp.unlink()        # unchanged: do not compile it again
    else:
        shutil.move(str(tmp), str(dest))
    say("audio effects: forza/src/gp/gp_effects.c is ready")


def build_xp(a, game, xbe):
    """The 32-bit program for Windows XP: work/xp, out-xp."""
    vs_path, vs_major = find_vs_xp()
    cmake = find_cmake(vs_path)
    same_tools = check_xp_tools(vs_path)
    say(f"Visual Studio {vs_major} at {vs_path}, compiler {XP_MSVC}; CMake {cmake}")
    work, dep_dir = ROOT / "work" / "xp", ROOT / "deps"
    pydir = capstone(dep_dir)
    yy_zip = dep_dir / "YY-Thunks-1.2.3-Objs.zip"
    download(YY_URL, yy_zip, YY_SHA256)
    thunks = dep_dir / "YY_Thunks_for_WinXP.obj"
    with zipfile.ZipFile(yy_zip) as z:
        thunks.write_bytes(z.read(YY_OBJ))

    gen, build = work / "pipeline" / "gen", work / "build"
    pipeline(xbe, work / "pipeline", pydir, xp=True,
             reuse=a.skip_pipeline and (work / "pipeline" / "abi").is_dir())
    cache = build / "CMakeCache.txt"
    if cache.exists() and "XBOXRECOMP_PRESET:STRING=xp" not in cache.read_text(encoding="utf-8", errors="replace"):
        shutil.rmtree(build)        # configured before there was a preset

    # The linker writes into the profile it uses: a fresh copy every time.
    build.mkdir(parents=True, exist_ok=True)
    pgd, mode = build / "forza.pgd", {"none": "", "train": "instrument"}.get(a.profile, "use")
    if mode == "use":
        packed = Path(a.profile) if a.profile else dep_dir / "forza-xp.pgd.zip"
        if not a.profile:
            download(PROFILE_URL, packed, PROFILE_SHA256)
        with zipfile.ZipFile(packed) as z:
            pgd.write_bytes(z.read("forza.pgd"))
    exe = build / "Release" / "forza_recomp.exe"
    exe.unlink(missing_ok=True)

    say("configure ...")
    run([cmake, "-S", str(PROJECT), "-B", str(build), "-G", VS_GENERATORS[vs_major], "-A", "Win32",
         "-T", f"v142,host=x64,version={XP_MSVC}", f"-DCMAKE_SYSTEM_VERSION={XP_SDK}",
         f"-DXBOXRECOMP_DIR={XR}", f"-DRECOMP_GEN_DIR={gen}", "-DFORZA_SDL3_DIR=NONE",
         "-DXBOXRECOMP_PRESET=xp", f"-DXBOXRECOMP_XP_THUNKS_OBJ={thunks}", "-DXBOXRECOMP_BUILD_TESTS=OFF",
         # Without the game's own effects program: DirectSound does the sound there.
         "-DFORZA_GP_EFFECTS=OFF", "-DFORZA_LTCG=ON", "-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON",
         f"-DFORZA_PGO={mode}", f"-DFORZA_PGO_FILE={pgd}"],
        log=work / "configure.log")
    say("compile (the generated code is large: 15-60 minutes) ...")
    secs = run([cmake, "--build", str(build), "--config", "Release", "--target", "forza_recomp",
                "--", f"/m:{max(1, a.jobs)}", "/nodeReuse:false", "/v:minimal"],
               log=work / "build.log")
    say(f"compile done ({secs / 60:.0f} min)")

    out = Path(a.out or ROOT / "out-xp").absolute()
    out.mkdir(parents=True, exist_ok=True)
    for src in (exe, exe.with_suffix(".map"), ROOT / "retro" / "scripts" / "run_forza_xp.cmd"):
        shutil.copy2(src, out / src.name)
    digest = sha256(out / "forza_recomp.exe")
    say(f"done: {out / 'forza_recomp.exe'}, SHA-256 {digest}")
    known = ROOT / "retro" / "xp-build.sha256"
    if mode != "use" or a.profile or not known.exists():
        return
    if digest == known.read_text().split()[0]:
        say("byte for byte the published build")
    else:
        say("NOT identical to the published build"
            + (" (the sources are not those of its release?)" if same_tools else ": other tools, see above"))


def write_settings(out_dir, game_dir):
    ini = out_dir / "runs" / "settings.ini"
    ini.parent.mkdir(parents=True, exist_ok=True)
    cp = configparser.ConfigParser(interpolation=None)
    cp.optionxform = str
    if ini.exists():
        cp.read(ini, encoding="mbcs")  # GetPrivateProfileStringA reads the ANSI code page
    if not cp.has_section("paths"):
        cp.add_section("paths")
    # Relative to out_dir, the folder the exe starts in (main.c fz_find_home);
    # absolute only when the game is on another drive.
    try:
        rel = os.path.relpath(game_dir, out_dir)
    except ValueError:
        rel = str(game_dir)
    cp.set("paths", "game_dir", rel)
    with open(ini, "w", encoding="mbcs") as f:
        cp.write(f, space_around_delimiters=False)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("game_dir", help="folder with the game's default.xbe and media")
    ap.add_argument("--out", help="where the game goes (default: out; out-xp with --xp)")
    ap.add_argument("--jobs", type=int, default=4, help="parallel MSBuild projects (default 4)")
    ap.add_argument("--no-ltcg", action="store_true",
                    help="no whole-program optimisation: faster, lighter build, slower game")
    ap.add_argument("--skip-pipeline", action="store_true",
                    help="reuse work/pipeline/gen from an earlier run")
    ap.add_argument("--any-xbe", action="store_true",
                    help="build even if default.xbe is not the expected v1.0 build")
    ap.add_argument("--gp-recording", metavar="FILE",
                    help="compile the audio effects program ahead of time from this"
                         " recording (README, section 5); kept for later builds")
    ap.add_argument("--xp", action="store_true", help="the 32-bit build for Windows XP (README, \"Windows XP\")")
    ap.add_argument("--profile", metavar="FILE|none|train",
                    help="another profile (a zip with forza.pgd) or none; train, with --xp only: a build"
                         " that counts for a new one")
    a = ap.parse_args()
    if a.gp_recording and not Path(a.gp_recording).is_file():
        fail(f"{a.gp_recording} not found.")

    if sys.version_info < (3, 10):
        fail("Python 3.10 or newer is needed.")
    game = Path(a.game_dir).resolve()
    xbe = game / "default.xbe"
    if not xbe.exists():
        fail(f"{xbe} not found: give the folder that contains default.xbe.")
    if sha256(xbe) != XBE_SHA256:
        if not a.any_xbe:
            fail("default.xbe is not the retail v1.0 build this port was made for"
                 " (a different region, revision or a patched file). --any-xbe builds anyway,"
                 " but the result will most likely not run.")
        say("warning: default.xbe differs from the expected build (--any-xbe)")
    if not (XR / "src" / "kernel").is_dir():
        fail("xboxrecomp/ is empty: clone with --recurse-submodules, or run"
             " 'git submodule update --init' in this folder.")
    if a.profile == "train" and not a.xp:
        fail("--profile train goes with --xp only.")
    if a.profile not in (None, "none", "train") and not Path(a.profile).is_file():
        fail(f"{a.profile} not found.")
    if a.xp:
        return build_xp(a, game, xbe)
    vs_path, vs_major = find_vs()
    cmake = find_cmake(vs_path)
    say(f"Visual Studio {vs_major} at {vs_path}; CMake {cmake}")

    work = ROOT / "work"
    pydir, sdl_cmake, vk_include, paddb, fsr = deps(ROOT / "deps")

    gen = work / "pipeline" / "gen"
    pipeline(xbe, work / "pipeline", pydir, reuse=a.skip_pipeline and (work / "pipeline" / "abi").is_dir())

    if a.gp_recording:
        gp_effects(Path(a.gp_recording).resolve(), work, cmake, VS_GENERATORS[vs_major])

    packed = pc_profile(a, vs_path, ROOT / "deps")
    build = work / ("build-pgo" if packed else "build")
    pgd, exe = build / "forza.pgd", build / "Release" / "forza_recomp.exe"
    toolset = []
    if packed:
        build.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(packed) as z:      # a fresh copy: the linker writes into the one it uses
            pgd.write_bytes(z.read("forza.pgd"))
        exe.unlink(missing_ok=True)
        toolset = ["-T", f"v142,host=x64,version={PC_MSVC}"]
    say("configure ...")
    run([cmake, "-S", str(PROJECT), "-B", str(build), "-G", VS_GENERATORS[vs_major], "-A", "x64", *toolset,
         f"-DXBOXRECOMP_DIR={XR}", f"-DRECOMP_GEN_DIR={gen}",
         f"-DFORZA_SDL3_DIR={sdl_cmake}", f"-DFORZA_PAD_DB={paddb}",
         # Both: a build tree from before Vulkan keeps "off" in its cache.
         "-DXBOXRECOMP_NV2A_VK=ON", f"-DXBOXRECOMP_VULKAN_INCLUDE={vk_include}",
         f"-DXBOXRECOMP_FSR_SDK={fsr.as_posix()}",
         "-DXBOXRECOMP_BUILD_TESTS=OFF",
         f"-DFORZA_LTCG={'OFF' if a.no_ltcg else 'ON'}",
         "-DFORZA_NATIVE=ON",         # a build folder of an older version keeps its OFF
         # The values the profile was made and measured at, or those of the build without one.
         f"-DFORZA_VOLATILE_ISO={'OFF' if a.no_ltcg or packed else 'ON'}",
         f"-DCMAKE_INTERPROCEDURAL_OPTIMIZATION={'ON' if packed else 'OFF'}",
         f"-DFORZA_PGO={'use' if packed else ''}", f"-DFORZA_PGO_FILE={pgd}"],
        log=work / "configure.log")
    say("compile (the generated code is large: 15-60 minutes) ...")
    secs = run([cmake, "--build", str(build), "--config", "Release", "--target", "forza_recomp",
                "--", f"/m:{max(1, a.jobs)}", "/nodeReuse:false", "/v:minimal"],
               log=work / "build.log")
    say(f"compile done ({secs / 60:.0f} min)")
    if packed:
        for line in (work / "build.log").read_text(encoding="utf-8", errors="replace").splitlines():
            if "were optimized using profile data" in line:
                say(f"profile: {line.strip()}")

    rel = build / "Release"
    out = Path(a.out or ROOT / "out").resolve()
    out.mkdir(parents=True, exist_ok=True)
    for name in ("forza_recomp.exe", "SDL3.dll", "gamecontrollerdb.txt", "forza_recomp.map"):
        if (rel / name).exists():
            shutil.copy2(rel / name, out / name)
    for name in FSR_FILES:
        if name.endswith(".dll"):
            shutil.copy2(fsr / name, out / Path(name).name)
    shutil.copy2(fsr / "docs/license.md", out / "amd_fidelityfx_license.md")
    write_settings(out, game)
    say(f"done: {out / 'forza_recomp.exe'}")
    say("start it with a double-click; the settings window opens first"
        " (Files tab: saves and console keys are optional).")


if __name__ == "__main__":
    main()
