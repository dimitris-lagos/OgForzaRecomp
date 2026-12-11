/*
 * glprobe: what the machine's OpenGL driver offers, for an OpenGL back end.
 *
 * Writes <output> (default glinfo.txt next to the exe): GL_VENDOR, GL_RENDERER,
 * GL_VERSION, the GL and WGL extension strings, the limits the NV2A mapping
 * needs (general combiners, texture units, texture sizes, vertex program
 * temporaries/parameters when the extensions exist) and the pixel formats with
 * a depth buffer. Also prints a short summary for the extensions that matter.
 *
 * Built without the C runtime (kernel32, user32, gdi32, opengl32 only) and for
 * subsystem 5.01, so it starts on Windows XP as is. Usage: glprobe [output]
 */
#include <windows.h>
#include <GL/gl.h>

#define GL_MAX_TEXTURE_UNITS_ARB        0x84E2
#define GL_MAX_GENERAL_COMBINERS_NV     0x854D
#define GL_MAX_3D_TEXTURE_SIZE          0x8073
#define GL_MAX_CUBE_MAP_TEXTURE_SIZE    0x851C
#define GL_MAX_TRACK_MATRICES_NV        0x862F
#define GL_MAX_PROGRAM_TEMPORARIES_ARB  0x88A4
#define GL_MAX_PROGRAM_PARAMETERS_ARB   0x88A8
#define GL_MAX_PROGRAM_INSTRUCTIONS_ARB 0x88A1
#define GL_VERTEX_PROGRAM_ARB           0x8620

/* No C runtime: the compiler still emits memset for zeroed structures. */
#pragma function(memset)
void *__cdecl memset(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--)
        *p++ = (unsigned char)c;
    return d;
}

typedef const char *(WINAPI *PFN_wglGetExtensionsStringARB)(HDC);
typedef void (WINAPI *PFN_glGetProgramivARB)(GLenum, GLenum, GLint *);

static HANDLE s_out;
static char s_buf[256];

static void out(const char *s)
{
    DWORD n;
    WriteFile(s_out, s, (DWORD)lstrlenA(s), &n, NULL);
}

static void outf_int(const char *name, int v)
{
    wsprintfA(s_buf, "%s %d\r\n", name, v);
    out(s_buf);
}

/* Extension strings are long: write them one name per line. */
static void out_list(const char *title, const char *list)
{
    const char *p = list;
    out(title);
    out(":\r\n");
    if (!p) {
        out("  (none)\r\n");
        return;
    }
    while (*p) {
        const char *q = p;
        DWORD n;
        while (*q && *q != ' ')
            q++;
        if (q > p) {
            WriteFile(s_out, "  ", 2, &n, NULL);
            WriteFile(s_out, p, (DWORD)(q - p), &n, NULL);
            WriteFile(s_out, "\r\n", 2, &n, NULL);
        }
        p = *q ? q + 1 : q;
    }
}

static int has(const char *list, const char *name)
{
    int len = lstrlenA(name);
    const char *p = list;
    if (!p)
        return 0;
    while (*p) {
        const char *q = p;
        while (*q && *q != ' ')
            q++;
        if (q - p == len) {
            int i = 0;
            while (i < len && p[i] == name[i])
                i++;
            if (i == len)
                return 1;
        }
        p = *q ? q + 1 : q;
    }
    return 0;
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    return DefWindowProcA(h, m, w, l);
}

/* The output path: argv[1] or glinfo.txt beside the exe. */
static void output_path(char *path, int cap)
{
    const char *cmd = GetCommandLineA();
    int i = 0, quoted = 0;
    while (*cmd && (quoted || *cmd != ' ')) {       /* skip the program name */
        if (*cmd == '"')
            quoted = !quoted;
        cmd++;
    }
    while (*cmd == ' ')
        cmd++;
    if (*cmd) {
        for (; *cmd && i < cap - 1; cmd++)
            if (*cmd != '"')
                path[i++] = *cmd;
        while (i > 0 && path[i - 1] == ' ')
            i--;
        path[i] = 0;
        return;
    }
    i = (int)GetModuleFileNameA(NULL, path, (DWORD)cap);
    while (i > 0 && path[i - 1] != '\\')
        i--;
    lstrcpynA(path + i, "glinfo.txt", cap - i);
}

void __cdecl start(void)
{
    char path[MAX_PATH];
    WNDCLASSA wc;
    HWND wnd;
    HDC dc;
    HGLRC rc;
    PIXELFORMATDESCRIPTOR pfd;
    int pf, n, i;
    GLint v;
    const char *gl_ext, *wgl_ext = NULL;
    PFN_wglGetExtensionsStringARB get_wgl_ext;

    output_path(path, MAX_PATH);
    s_out = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    if (s_out == INVALID_HANDLE_VALUE)
        ExitProcess(2);

    ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "glprobe";
    wc.style = CS_OWNDC;
    RegisterClassA(&wc);
    wnd = CreateWindowA("glprobe", "glprobe", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, NULL, NULL,
                        wc.hInstance, NULL);
    dc = GetDC(wnd);
    ZeroMemory(&pfd, sizeof pfd);
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pf = ChoosePixelFormat(dc, &pfd);
    if (!pf || !SetPixelFormat(dc, pf, &pfd) || (rc = wglCreateContext(dc)) == NULL
        || !wglMakeCurrent(dc, rc)) {
        out("no OpenGL context\r\n");
        CloseHandle(s_out);
        ExitProcess(1);
    }

    out("GL_VENDOR "); out((const char *)glGetString(GL_VENDOR)); out("\r\n");
    out("GL_RENDERER "); out((const char *)glGetString(GL_RENDERER)); out("\r\n");
    out("GL_VERSION "); out((const char *)glGetString(GL_VERSION)); out("\r\n");
    gl_ext = (const char *)glGetString(GL_EXTENSIONS);
    get_wgl_ext = (PFN_wglGetExtensionsStringARB)wglGetProcAddress("wglGetExtensionsStringARB");
    if (get_wgl_ext)
        wgl_ext = get_wgl_ext(dc);

    out("\r\nsummary (1 = present):\r\n");
    {
        static const char *const want[] = {
            "GL_NV_register_combiners", "GL_NV_register_combiners2", "GL_NV_texture_shader",
            "GL_NV_texture_shader2", "GL_NV_texture_shader3", "GL_NV_vertex_program",
            "GL_NV_vertex_program1_1", "GL_ARB_vertex_program", "GL_ARB_fragment_program",
            "GL_ARB_vertex_buffer_object", "GL_ARB_depth_texture", "GL_ARB_shadow",
            "GL_SGIX_shadow", "GL_SGIX_depth_texture", "GL_EXT_framebuffer_object",
            "GL_ARB_texture_cube_map", "GL_EXT_texture3D", "GL_EXT_texture_compression_s3tc",
            "GL_NV_texture_rectangle", "GL_EXT_texture_rectangle", "GL_NV_fog_distance",
            "GL_EXT_fog_coord", "GL_EXT_blend_func_separate", "GL_EXT_blend_equation_separate",
            "GL_NV_occlusion_query", "GL_NV_fence", "GL_NV_vertex_array_range",
            "GL_EXT_stencil_wrap", "GL_EXT_stencil_two_side", "GL_NV_depth_clamp",
            "GL_ARB_texture_border_clamp", "GL_ARB_texture_mirrored_repeat",
            "GL_EXT_texture_lod_bias", "GL_EXT_secondary_color", "GL_NV_point_sprite",
            "GL_ARB_multitexture", "GL_EXT_packed_depth_stencil", "GL_NV_packed_depth_stencil",
            NULL
        };
        static const char *const want_wgl[] = {
            "WGL_ARB_pbuffer", "WGL_ARB_render_texture", "WGL_NV_render_depth_texture",
            "WGL_ARB_pixel_format", "WGL_EXT_swap_control", NULL
        };
        for (i = 0; want[i]; i++) {
            out("  "); out(want[i]); out(has(gl_ext, want[i]) ? " 1\r\n" : " 0\r\n");
        }
        for (i = 0; want_wgl[i]; i++) {
            out("  "); out(want_wgl[i]); out(has(wgl_ext, want_wgl[i]) ? " 1\r\n" : " 0\r\n");
        }
    }

    out("\r\nlimits:\r\n");
    v = 0; glGetIntegerv(GL_MAX_TEXTURE_SIZE, &v); outf_int("  GL_MAX_TEXTURE_SIZE", v);
    v = 0; glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &v); outf_int("  GL_MAX_TEXTURE_UNITS", v);
    if (has(gl_ext, "GL_NV_register_combiners")) {
        v = 0; glGetIntegerv(GL_MAX_GENERAL_COMBINERS_NV, &v);
        outf_int("  GL_MAX_GENERAL_COMBINERS_NV", v);
    }
    if (has(gl_ext, "GL_EXT_texture3D")) {
        v = 0; glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &v); outf_int("  GL_MAX_3D_TEXTURE_SIZE", v);
    }
    if (has(gl_ext, "GL_ARB_texture_cube_map")) {
        v = 0; glGetIntegerv(GL_MAX_CUBE_MAP_TEXTURE_SIZE, &v);
        outf_int("  GL_MAX_CUBE_MAP_TEXTURE_SIZE", v);
    }
    if (has(gl_ext, "GL_ARB_vertex_program")) {
        PFN_glGetProgramivARB gp = (PFN_glGetProgramivARB)wglGetProcAddress("glGetProgramivARB");
        if (gp) {
            v = 0; gp(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_TEMPORARIES_ARB, &v);
            outf_int("  ARB vertex program temporaries", v);
            v = 0; gp(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_PARAMETERS_ARB, &v);
            outf_int("  ARB vertex program parameters", v);
            v = 0; gp(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_INSTRUCTIONS_ARB, &v);
            outf_int("  ARB vertex program instructions", v);
        }
    }

    out("\r\npixel formats with depth (index: colour depth stencil flags):\r\n");
    n = DescribePixelFormat(dc, 1, sizeof pfd, &pfd);
    for (i = 1; i <= n; i++) {
        if (!DescribePixelFormat(dc, i, sizeof pfd, &pfd))
            continue;
        if (!(pfd.dwFlags & PFD_SUPPORT_OPENGL) || pfd.cDepthBits == 0)
            continue;
        wsprintfA(s_buf, "  %d: %u %u %u %08lX%s\r\n", i, pfd.cColorBits, pfd.cDepthBits,
                  pfd.cStencilBits, pfd.dwFlags,
                  (pfd.dwFlags & PFD_GENERIC_FORMAT) ? " (generic, software)" : "");
        out(s_buf);
    }

    out("\r\n");
    out_list("GL extensions", gl_ext);
    out_list("WGL extensions", wgl_ext);

    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    ReleaseDC(wnd, dc);
    DestroyWindow(wnd);
    CloseHandle(s_out);
    ExitProcess(0);
}
