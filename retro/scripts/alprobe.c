/*
 * alprobe.c - how many hardware voices a sound card gives, through OpenAL and
 * DirectSound
 *
 * Writes <output> (default alinfo.txt next to the exe):
 *   - DirectSound caps of the default device: hardware mixing and 3D buffers
 *     (all, static, streaming) and how many are free;
 *   - every OpenAL device (OpenAL32.dll from the system), and for each a set
 *     of context requests (default, mono only, stereo only, a mix): the
 *     ALC_MONO_SOURCES / ALC_STEREO_SOURCES the device reports and how many
 *     sources alGenSources really hands out one by one, with EFX and its
 *     number of sends.
 * Built without the C runtime (kernel32, user32 only; OpenAL and DirectSound
 * loaded at run time) and for subsystem 5.01, so it starts on Windows XP as
 * is. Usage: alprobe [output]
 */
#include <windows.h>

#define ALC_DEVICE_SPECIFIER         0x1005
#define ALC_ALL_DEVICES_SPECIFIER    0x1013
#define ALC_MONO_SOURCES             0x1010
#define ALC_STEREO_SOURCES           0x1011
#define ALC_MAX_AUXILIARY_SENDS      0x20003
#define AL_VENDOR                    0xB001
#define AL_VERSION                   0xB002
#define AL_RENDERER                  0xB003
#define AL_NO_ERROR                  0

typedef void *(__cdecl *OpenDev)(const char *);
typedef char (__cdecl *CloseDev)(void *);
typedef void *(__cdecl *CreateCtx)(void *, const int *);
typedef void (__cdecl *DestroyCtx)(void *);
typedef char (__cdecl *MakeCurrent)(void *);
typedef const char *(__cdecl *GetStr)(void *, int);
typedef void (__cdecl *GetInts)(void *, int, int, int *);
typedef char (__cdecl *IsExt)(void *, const char *);
typedef const char *(__cdecl *AlGetStr)(int);
typedef void (__cdecl *GenSrc)(int, unsigned *);
typedef void (__cdecl *DelSrc)(int, const unsigned *);
typedef int (__cdecl *GetErr)(void);

static HANDLE s_out;
static char s_buf[1024];

static void out(const char *s)
{
    DWORD n;
    WriteFile(s_out, s, (DWORD)lstrlenA(s), &n, NULL);
}

/* DirectSound: the caps structure (dsound.h DSCAPS), filled through the
 * IDirectSound vtable (slot 4: GetCaps). */
typedef struct {
    DWORD dwSize, dwFlags, dwMinSecondarySampleRate, dwMaxSecondarySampleRate;
    DWORD dwPrimaryBuffers, dwMaxHwMixingAllBuffers, dwMaxHwMixingStaticBuffers;
    DWORD dwMaxHwMixingStreamingBuffers, dwFreeHwMixingAllBuffers;
    DWORD dwFreeHwMixingStaticBuffers, dwFreeHwMixingStreamingBuffers;
    DWORD dwMaxHw3DAllBuffers, dwMaxHw3DStaticBuffers, dwMaxHw3DStreamingBuffers;
    DWORD dwFreeHw3DAllBuffers, dwFreeHw3DStaticBuffers, dwFreeHw3DStreamingBuffers;
    DWORD dwTotalHwMemBytes, dwFreeHwMemBytes, dwMaxContigFreeHwMemBytes;
    DWORD dwUnlockTransferRateHwBuffers, dwPlayCpuOverheadSwBuffers;
    DWORD dwReserved1, dwReserved2;
} DsCaps;

typedef HRESULT (WINAPI *DsCreate)(const GUID *, void **, void *);
typedef HRESULT (STDMETHODCALLTYPE *DsGetCaps)(void *, DsCaps *);
typedef ULONG (STDMETHODCALLTYPE *DsRelease)(void *);

static void probe_dsound(void)
{
    HMODULE m = LoadLibraryA("dsound.dll");
    DsCreate create;
    void *ds = NULL;
    DsCaps c;

    out("[DirectSound default device]\r\n");
    create = m ? (DsCreate)(void (*)(void))GetProcAddress(m, "DirectSoundCreate") : NULL;
    if (!create) {
        out("dsound.dll not loaded\r\n\r\n");
        return;
    }
    if (FAILED(create(NULL, &ds, NULL)) || !ds) {
        out("DirectSoundCreate failed\r\n\r\n");
        return;
    }
    SecureZeroMemory(&c, sizeof c);
    c.dwSize = sizeof c;
    if (FAILED(((DsGetCaps)(*(void ***)ds)[4])(ds, &c))) {
        out("GetCaps failed\r\n\r\n");
    } else {
        wsprintfA(s_buf, "flags %08lX\r\nhardware mixing buffers: max all %lu static %lu streaming "
                  "%lu; free all %lu\r\nhardware 3D buffers: max all %lu static %lu streaming %lu; "
                  "free all %lu\r\nhardware memory %lu bytes\r\n\r\n", c.dwFlags,
                  c.dwMaxHwMixingAllBuffers, c.dwMaxHwMixingStaticBuffers,
                  c.dwMaxHwMixingStreamingBuffers, c.dwFreeHwMixingAllBuffers,
                  c.dwMaxHw3DAllBuffers, c.dwMaxHw3DStaticBuffers, c.dwMaxHw3DStreamingBuffers,
                  c.dwFreeHw3DAllBuffers, c.dwTotalHwMemBytes);
        out(s_buf);
    }
    ((DsRelease)(*(void ***)ds)[2])(ds);
}

static OpenDev p_open;
static CloseDev p_close;
static CreateCtx p_create;
static DestroyCtx p_destroy;
static MakeCurrent p_current;
static GetStr p_str;
static GetInts p_ints;
static IsExt p_isext;
static AlGetStr p_alstr;
static GenSrc p_gen;
static DelSrc p_del;
static GetErr p_err;

static void probe_device(const char *name)
{
    static const struct { const char *what; int attrs[7]; } req[] = {
        { "default", { 0 } },
        { "mono 64", { ALC_MONO_SOURCES, 64, ALC_STEREO_SOURCES, 0, 0 } },
        { "mono 32 stereo 32", { ALC_MONO_SOURCES, 32, ALC_STEREO_SOURCES, 32, 0 } },
        { "stereo 64 mono 32 (the game's request)",
          { ALC_STEREO_SOURCES, 64, ALC_MONO_SOURCES, 32, ALC_MAX_AUXILIARY_SENDS, 2, 0 } },
    };
    static unsigned src[512];
    int r;

    wsprintfA(s_buf, "[OpenAL device '%s']\r\n", name);
    out(s_buf);
    for (r = 0; r < (int)(sizeof req / sizeof req[0]); r++) {
        void *dev = p_open(name), *ctx;
        int mono = -1, stereo = -1, sends = -1, n = 0;
        if (!dev) {
            out("  alcOpenDevice failed\r\n");
            return;
        }
        ctx = p_create(dev, req[r].attrs[0] ? req[r].attrs : NULL);
        if (!ctx || !p_current(ctx)) {
            wsprintfA(s_buf, "  %s: no context\r\n", req[r].what);
            out(s_buf);
            if (ctx)
                p_destroy(ctx);
            p_close(dev);
            continue;
        }
        p_ints(dev, ALC_MONO_SOURCES, 1, &mono);
        p_ints(dev, ALC_STEREO_SOURCES, 1, &stereo);
        if (p_isext(dev, "ALC_EXT_EFX"))
            p_ints(dev, ALC_MAX_AUXILIARY_SENDS, 1, &sends);
        if (r == 0) {
            wsprintfA(s_buf, "  vendor %s, renderer %s, version %s, EFX %s\r\n",
                      p_alstr(AL_VENDOR) ? p_alstr(AL_VENDOR) : "?",
                      p_alstr(AL_RENDERER) ? p_alstr(AL_RENDERER) : "?",
                      p_alstr(AL_VERSION) ? p_alstr(AL_VERSION) : "?",
                      sends >= 0 ? "yes" : "no");
            out(s_buf);
        }
        p_err();
        while (n < (int)(sizeof src / sizeof src[0])) {
            p_gen(1, &src[n]);
            if (p_err() != AL_NO_ERROR)
                break;
            n++;
        }
        if (n)
            p_del(n, src);
        wsprintfA(s_buf, "  %s: reports mono %d stereo %d, sends %d; alGenSources gave %d\r\n",
                  req[r].what, mono, stereo, sends, n);
        out(s_buf);
        p_current(NULL);
        p_destroy(ctx);
        p_close(dev);
    }
    out("\r\n");
}

static void probe_openal(void)
{
    HMODULE m = LoadLibraryA("OpenAL32.dll");
    const char *list;

    if (!m) {
        out("[OpenAL] OpenAL32.dll not found\r\n");
        return;
    }
#define LOAD(var, type, fn) var = (type)(void (*)(void))GetProcAddress(m, fn)
    LOAD(p_open, OpenDev, "alcOpenDevice");
    LOAD(p_close, CloseDev, "alcCloseDevice");
    LOAD(p_create, CreateCtx, "alcCreateContext");
    LOAD(p_destroy, DestroyCtx, "alcDestroyContext");
    LOAD(p_current, MakeCurrent, "alcMakeContextCurrent");
    LOAD(p_str, GetStr, "alcGetString");
    LOAD(p_ints, GetInts, "alcGetIntegerv");
    LOAD(p_isext, IsExt, "alcIsExtensionPresent");
    LOAD(p_alstr, AlGetStr, "alGetString");
    LOAD(p_gen, GenSrc, "alGenSources");
    LOAD(p_del, DelSrc, "alDeleteSources");
    LOAD(p_err, GetErr, "alGetError");
#undef LOAD
    if (!p_open || !p_close || !p_create || !p_destroy || !p_current || !p_str || !p_ints
        || !p_isext || !p_alstr || !p_gen || !p_del || !p_err) {
        out("[OpenAL] OpenAL32.dll lacks an entry point\r\n");
        return;
    }
    list = p_isext(NULL, "ALC_ENUMERATE_ALL_EXT") ? p_str(NULL, ALC_ALL_DEVICES_SPECIFIER)
                                                    : p_str(NULL, ALC_DEVICE_SPECIFIER);
    if (!list || !*list) {
        out("[OpenAL] no devices listed\r\n");
        return;
    }
    while (*list) {
        probe_device(list);
        list += lstrlenA(list) + 1;
    }
}

void __cdecl start(void)
{
    char path[MAX_PATH];
    LPSTR cmd = GetCommandLineA();

    /* The first argument after the program name, if any, is the output. */
    if (*cmd == '"') {
        cmd++;
        while (*cmd && *cmd != '"')
            cmd++;
        if (*cmd)
            cmd++;
    } else {
        while (*cmd && *cmd != ' ')
            cmd++;
    }
    while (*cmd == ' ')
        cmd++;
    if (*cmd) {
        lstrcpynA(path, cmd, sizeof path);
    } else {
        char *slash = path;
        char *p;
        GetModuleFileNameA(NULL, path, sizeof path);
        for (p = path; *p; p++)
            if (*p == '\\')
                slash = p + 1;
        lstrcpyA(slash, "alinfo.txt");
    }
    s_out = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s_out == INVALID_HANDLE_VALUE)
        ExitProcess(1);
    probe_dsound();
    probe_openal();
    CloseHandle(s_out);
    MessageBoxA(NULL, path, "alprobe: written", MB_OK);
    ExitProcess(0);
}
