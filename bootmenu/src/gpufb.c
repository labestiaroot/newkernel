/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [gpu] Vivante framebuffer GL loader, fb set-up, EGL 1.4, probe. See gpufb.h. Our own code. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stddef.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "gpufb.h"
#include "gles.h"
#include "plat/plat_display.h"                     /* [plat] /dev/fbN */

/* i.MX framebuffer (mxcfb) ioctls: overlay global alpha and colour key */
struct gpufb_gbl_alpha { int enable; int alpha; };
struct gpufb_color_key { int enable; uint32_t color_key; };
#define MXCFB_SET_GBL_ALPHA _IOW('F', 0x21, struct gpufb_gbl_alpha)
#define MXCFB_SET_CLR_KEY _IOW('F', 0x22, struct gpufb_color_key)

/* EGL 1.4 values */
#define E_NONE 0x3038
#define E_RED 0x3024
#define E_GREEN 0x3023
#define E_BLUE 0x3022
#define E_ALPHA 0x3021
#define E_SURFACE_TYPE 0x3033
#define E_RENDERABLE 0x3040
#define E_WINDOW_BIT 0x0004
#define E_PRESERVED_BIT 0x0400
#define E_ES2_BIT 0x0004
#define E_CONTEXT_CLIENT_VERSION 0x3098
#define E_OPENGL_ES_API 0x30A0
#define E_VENDOR 0x3053
#define E_VERSION 0x3054
#define E_EXTENSIONS 0x3055
#define E_WIDTH 0x3057
#define E_HEIGHT 0x3056
#define E_BUFFER_AGE 0x313D
#define E_SUCCESS 0x3000

typedef void *P;
typedef unsigned U;

struct gpufb {
    int fb, stub;
    void *lib[3];
    P (*fbGetDisplayByIndex)(int);
    P (*fbCreateWindow)(P, int, int, int, int);
    void (*fbDestroyWindow)(P);
    void (*fbDestroyDisplay)(P);
    P (*eglGetDisplay)(P);
    U (*eglInitialize)(P, int *, int *);
    U (*eglBindAPI)(U);
    U (*eglChooseConfig)(P, const int *, P *, int, int *);
    U (*eglGetConfigAttrib)(P, P, int, int *);
    P (*eglCreateWindowSurface)(P, P, P, const int *);
    P (*eglCreateContext)(P, P, P, const int *);
    U (*eglMakeCurrent)(P, P, P, P);
    U (*eglSwapInterval)(P, int);
    U (*eglSwapBuffers)(P, P);
    U (*eglQuerySurface)(P, P, int, int *);
    const char *(*eglQueryString)(P, int);
    U (*eglDestroySurface)(P, P);
    U (*eglDestroyContext)(P, P);
    U (*eglTerminate)(P);
    int (*eglGetError)(void);
    P ndpy, nwin, dpy, surf, ctx;
    int age_ext;
};

static int fb_open(int fb, int mode) { return plat_display_fb_open(fb, mode); }

void gpufb_fb_info(int fb, char *out, int n)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo x;
    int fd = fb_open(fb, O_RDONLY);
    if (fd < 0) { snprintf(out, (size_t)n, "fb%d not openable (%s)", fb, strerror(errno)); return; }
    memset(&v, 0, sizeof v); memset(&x, 0, sizeof x);
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &x)) snprintf(out, (size_t)n, "fb%d no screen info", fb);
    else snprintf(out, (size_t)n, "fb%d %ux%u virt %ux%u %ubpp off %u,%u line %u mem %u r%u/%u g%u/%u b%u/%u", fb, v.xres, v.yres,
                  v.xres_virtual, v.yres_virtual, v.bits_per_pixel, v.xoffset, v.yoffset, x.line_length, x.smem_len,
                  v.red.offset, v.red.length, v.green.offset, v.green.length, v.blue.offset, v.blue.length);
    close(fd);
}

int gpufb_restore_screen(int fb)
{
    int fd = fb_open(fb, O_RDWR), rc = 0;
    if (fd < 0) return -1;
    if (fb == 1) {
        /* [splash] clear the overlay's memory first: a stale splash / last frame in the other flip buffer showed for
         * ~1.5 s while the app stopped (unit 2026-12-08); then the overlay off: fb0 (X) shows */
        struct fb_fix_screeninfo x;
        if (ioctl(fd, FBIOGET_FSCREENINFO, &x) == 0 && x.smem_len > 0) {
            void *m = mmap(NULL, x.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (m != MAP_FAILED) { memset(m, 0, x.smem_len); munmap(m, x.smem_len); }
        }
        rc = ioctl(fd, FBIOBLANK, FB_BLANK_POWERDOWN);
    }
    else {
        struct fb_var_screeninfo v;
        if (ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0 && (v.yoffset || v.xoffset)) {
            v.xoffset = 0; v.yoffset = 0;                         /* X draws in buffer 0 */
            rc = ioctl(fd, FBIOPAN_DISPLAY, &v);
        }
    }
    close(fd);
    return rc;
}

int gpufb_read_visible(int fb, int x, int y)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    int fd = fb_open(fb, O_RDONLY), px = -1;
    void *m;
    if (fd < 0) return -1;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &f) || v.bits_per_pixel != 16) { close(fd); return -1; }
    m = mmap(NULL, f.smem_len, PROT_READ, MAP_SHARED, fd, 0);
    if (m != MAP_FAILED) {
        const size_t off = (size_t)(v.yoffset + (unsigned)y) * f.line_length + (size_t)(v.xoffset + (unsigned)x) * 2;
        if (off + 2 <= f.smem_len) px = *(const uint16_t *)((const char *)m + off);
        munmap(m, f.smem_len);
    }
    close(fd);
    return px;
}

int gpufb_temp_mc(void)
{
    glob_t gl;
    size_t i;
    int t = -1;
    if (glob("/sys/class/thermal/thermal_zone*/temp", 0, NULL, &gl) != 0) return -1;
    for (i = 0; i < gl.gl_pathc && t < 0; i++) {
        FILE *f = fopen(gl.gl_pathv[i], "r");
        if (f) { if (fscanf(f, "%d", &t) != 1) t = -1; fclose(f); }
    }
    globfree(&gl);
    return t;
}

/* fb set-up before the driver loads: RGB565, two screens of virtual height when it fits (page flipping);
 * fb1 = the overlay plane, shown fully opaque over fb0 */
static int fb_prepare(int fb, int *multi, char *err, int errn)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo x;
    int fd = fb_open(fb, O_RDWR);
    if (fd < 0) { snprintf(err, (size_t)errn, "open /dev/fb%d: %s", fb, strerror(errno)); return -1; }
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v)) { snprintf(err, (size_t)errn, "fb%d: no screen info", fb); close(fd); return -1; }
    if (fb == 1) {
        struct fb_var_screeninfo w = v;
        struct gpufb_gbl_alpha ga = {1, 255};
        struct gpufb_color_key ck = {0, 0};
        w.xres = w.xres_virtual = 800; w.yres = 480; w.yres_virtual = 960;
        w.xoffset = w.yoffset = 0;
        w.bits_per_pixel = 16;
        w.red.offset = 11; w.red.length = 5; w.green.offset = 5; w.green.length = 6; w.blue.offset = 0; w.blue.length = 5;
        w.transp.offset = 0; w.transp.length = 0;
        w.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
        if (v.xres == 800 && v.yres == 480 && v.bits_per_pixel == 16 && v.yres_virtual == 960 && v.red.offset == 11
            && v.green.length == 6 && !v.xoffset && !v.yoffset) {
            /* [splash] already set up (the splash did it): no second mode set, which re-inits the plane mid-picture */
        } else if (ioctl(fd, FBIOPUT_VSCREENINFO, &w)) {
            w.yres_virtual = 480;                                  /* no room for two: one buffer */
            if (ioctl(fd, FBIOPUT_VSCREENINFO, &w)) { snprintf(err, (size_t)errn, "fb1: set 800x480x16 failed (%s)", strerror(errno)); close(fd); return -1; }
        }
        (void)ioctl(fd, MXCFB_SET_CLR_KEY, &ck);                   /* no see-through colour */
        (void)ioctl(fd, MXCFB_SET_GBL_ALPHA, &ga);                 /* overlay fully opaque */
        if (ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK)) { snprintf(err, (size_t)errn, "fb1: unblank failed (%s)", strerror(errno)); close(fd); return -1; }
        ioctl(fd, FBIOGET_VSCREENINFO, &v);
    }
    if (ioctl(fd, FBIOGET_FSCREENINFO, &x)) memset(&x, 0, sizeof x);
    *multi = (v.yres_virtual >= 2 * v.yres && x.smem_len >= x.line_length * v.yres * 2) ? 2 : 1;
    close(fd);
    return 0;
}

/* [splash] fb1 as a plain picture before any GL: the same set-up as the GPU path (RGB565, opaque, unblanked), buffer 0
 * shown and mapped for writing. Returns the fd (keep it for gpufb_splash_close) or -1 (then there is simply no splash). */
int gpufb_splash_open(uint16_t **px, int *stride_px, int *buffers, char *err, int errn)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo x;
    int multi = 1, fd;
    void *m;
    *px = NULL; *stride_px = 0; *buffers = 1;
    if (fb_prepare(1, &multi, err, errn)) return -1;
    fd = fb_open(1, O_RDWR);
    if (fd < 0) { snprintf(err, (size_t)errn, "open /dev/fb1: %s", strerror(errno)); return -1; }
    if (ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &x) || v.bits_per_pixel != 16 || v.xres < 800 || v.yres < 480
        || x.line_length < 1600) { snprintf(err, (size_t)errn, "fb1: not 800x480x16"); close(fd); return -1; }
    /* [splash] both page-flip buffers when there are two: whichever one the GL set-up shows first holds the splash */
    *buffers = (v.yres_virtual >= 960 && x.smem_len >= x.line_length * 960) ? 2 : 1;
    m = mmap(NULL, (size_t)x.line_length * 480 * (size_t)*buffers, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { snprintf(err, (size_t)errn, "fb1: mmap failed (%s)", strerror(errno)); close(fd); return -1; }
    if (v.yoffset || v.xoffset) { v.xoffset = v.yoffset = 0; (void)ioctl(fd, FBIOPAN_DISPLAY, &v); }
    *px = (uint16_t *)m; *stride_px = (int)(x.line_length / 2);
    return fd;
}
void gpufb_splash_close(int fd, uint16_t *px, int stride_px, int buffers)
{
    if (px) munmap(px, (size_t)stride_px * 2 * 480 * (size_t)(buffers > 1 ? 2 : 1));
    if (fd >= 0) close(fd);
}

#define SYM(lib, name) do { *(void **)&f->name = dlsym(lib, #name); if (!f->name) { snprintf(err, (size_t)errn, "missing %s", #name); goto fail; } } while (0)
#define GLS(field, name) do { *(void **)&api->field = dlsym(f->lib[2], name); if (!api->field) { snprintf(err, (size_t)errn, "missing %s", name); goto fail; } } while (0)

static void *open_one(const char *a, const char *b, char *libs, size_t n)
{
    void *h = dlopen(a, RTLD_NOW | RTLD_GLOBAL);
    const char *used = a;
    if (!h && b) { h = dlopen(b, RTLD_NOW | RTLD_GLOBAL); used = b; }
    if (h) { size_t l = strlen(libs); snprintf(libs + l, n - l, "%s%s", l ? " " : "", used); }
    return h;
}

void (*gpufb_after_open)(int fb) = NULL;
int gpufb_open(gpufb_t **out, int fbi, gpufb_info_t *info, gl_api_t *api, char *err, int errn)
{
    gpufb_t *f = calloc(1, sizeof *f);
    static const int ctx_attr[] = {E_CONTEXT_CLIENT_VERSION, 2, E_NONE};
    int cfg565[] = {E_RED, 5, E_GREEN, 6, E_BLUE, 5, E_ALPHA, 0, E_SURFACE_TYPE, E_WINDOW_BIT, E_RENDERABLE, E_ES2_BIT, E_NONE};
    P cfg[16];
    int n = 0, i, best = -1;
    const char *mb;
    *out = NULL;
    memset(info, 0, sizeof *info);
    memset(api, 0, sizeof *api);
    if (!f) { snprintf(err, (size_t)errn, "out of memory"); return -1; }
    f->fb = info->fb = fbi;
    if (fb_prepare(fbi, &info->multi, err, errn)) { free(f); return -1; }
    mb = getenv("FB_MULTI_BUFFER");                            /* a value the user set wins */
    if (mb && *mb) info->multi = atoi(mb);
    else { char v[4]; snprintf(v, sizeof v, "%d", info->multi); setenv("FB_MULTI_BUFFER", v, 1); }
    /* one flavour only: -fb (the plain names are links to it on stock 1.60) */
    f->lib[0] = open_one("libGAL-fb.so", "libGAL.so", info->libs, sizeof info->libs);
    f->lib[1] = open_one("libEGL-fb.so", "libEGL.so.1", info->libs, sizeof info->libs);
    f->lib[2] = open_one("libGLESv2-fb.so.2.0.0", "libGLESv2.so.2", info->libs, sizeof info->libs);
    if (!f->lib[0] || !f->lib[1] || !f->lib[2]) { snprintf(err, (size_t)errn, "dlopen: %s", dlerror()); goto fail; }
    SYM(f->lib[1], fbGetDisplayByIndex); SYM(f->lib[1], fbCreateWindow); SYM(f->lib[1], fbDestroyWindow);
    SYM(f->lib[1], fbDestroyDisplay); SYM(f->lib[1], eglGetDisplay); SYM(f->lib[1], eglInitialize);
    SYM(f->lib[1], eglBindAPI); SYM(f->lib[1], eglChooseConfig); SYM(f->lib[1], eglGetConfigAttrib);
    SYM(f->lib[1], eglCreateWindowSurface); SYM(f->lib[1], eglCreateContext); SYM(f->lib[1], eglMakeCurrent);
    SYM(f->lib[1], eglSwapInterval); SYM(f->lib[1], eglSwapBuffers); SYM(f->lib[1], eglQuerySurface);
    SYM(f->lib[1], eglQueryString); SYM(f->lib[1], eglDestroySurface); SYM(f->lib[1], eglDestroyContext);
    SYM(f->lib[1], eglTerminate); SYM(f->lib[1], eglGetError);
    GLS(ActiveTexture, "glActiveTexture"); GLS(AttachShader, "glAttachShader"); GLS(BindAttribLocation, "glBindAttribLocation");
    GLS(BindBuffer, "glBindBuffer"); GLS(BindFramebuffer, "glBindFramebuffer"); GLS(BindTexture, "glBindTexture");
    GLS(BlendFunc, "glBlendFunc"); GLS(BufferData, "glBufferData"); GLS(CheckFramebufferStatus, "glCheckFramebufferStatus");
    GLS(Clear, "glClear"); GLS(ClearColor, "glClearColor"); GLS(CompileShader, "glCompileShader");
    GLS(CreateProgram, "glCreateProgram"); GLS(CreateShader, "glCreateShader"); GLS(DeleteBuffers, "glDeleteBuffers");
    GLS(DeleteFramebuffers, "glDeleteFramebuffers"); GLS(DeleteProgram, "glDeleteProgram"); GLS(DeleteShader, "glDeleteShader");
    GLS(DeleteTextures, "glDeleteTextures"); GLS(Disable, "glDisable"); GLS(DrawElements, "glDrawElements");
    GLS(Enable, "glEnable"); GLS(EnableVertexAttribArray, "glEnableVertexAttribArray"); GLS(Finish, "glFinish");
    GLS(FramebufferTexture2D, "glFramebufferTexture2D"); GLS(GenBuffers, "glGenBuffers"); GLS(GenFramebuffers, "glGenFramebuffers");
    GLS(GenTextures, "glGenTextures"); GLS(GetError, "glGetError"); GLS(GetIntegerv, "glGetIntegerv");
    GLS(GetProgramInfoLog, "glGetProgramInfoLog"); GLS(GetProgramiv, "glGetProgramiv"); GLS(GetShaderInfoLog, "glGetShaderInfoLog");
    GLS(GetShaderiv, "glGetShaderiv"); GLS(GetString, "glGetString"); GLS(GetUniformLocation, "glGetUniformLocation");
    GLS(LinkProgram, "glLinkProgram"); GLS(PixelStorei, "glPixelStorei"); GLS(ReadPixels, "glReadPixels");
    GLS(Scissor, "glScissor"); GLS(ShaderSource, "glShaderSource"); GLS(TexImage2D, "glTexImage2D");
    GLS(TexParameteri, "glTexParameteri"); GLS(TexSubImage2D, "glTexSubImage2D"); GLS(Uniform1f, "glUniform1f");
    GLS(Uniform1i, "glUniform1i"); GLS(Uniform2f, "glUniform2f"); GLS(Uniform3f, "glUniform3f"); GLS(Uniform4f, "glUniform4f"); GLS(UseProgram, "glUseProgram");
    GLS(VertexAttribPointer, "glVertexAttribPointer"); GLS(Viewport, "glViewport");
    *(void **)&api->GetShaderPrecisionFormat = dlsym(f->lib[2], "glGetShaderPrecisionFormat");   /* optional */
    api->desktop = 0;

    f->ndpy = f->fbGetDisplayByIndex(fbi);
    if (!f->ndpy) { snprintf(err, (size_t)errn, "fbGetDisplayByIndex(%d) failed", fbi); goto fail; }
    f->nwin = f->fbCreateWindow(f->ndpy, 0, 0, 0, 0);          /* 0 x 0 = the whole display */
    if (!f->nwin) { snprintf(err, (size_t)errn, "fbCreateWindow failed"); goto fail; }
    f->dpy = f->eglGetDisplay(f->ndpy);
    if (!f->dpy || !f->eglInitialize(f->dpy, &info->egl_major, &info->egl_minor)) {
        snprintf(err, (size_t)errn, "eglInitialize failed (0x%x)", f->eglGetError()); goto fail;
    }
    f->eglBindAPI(E_OPENGL_ES_API);
    snprintf(info->egl_vendor, sizeof info->egl_vendor, "%s", f->eglQueryString(f->dpy, E_VENDOR) ? f->eglQueryString(f->dpy, E_VENDOR) : "?");
    snprintf(info->egl_version, sizeof info->egl_version, "%s", f->eglQueryString(f->dpy, E_VERSION) ? f->eglQueryString(f->dpy, E_VERSION) : "?");
    snprintf(info->egl_ext, sizeof info->egl_ext, "%s", f->eglQueryString(f->dpy, E_EXTENSIONS) ? f->eglQueryString(f->dpy, E_EXTENSIONS) : "");
    f->age_ext = info->ext_buffer_age = strstr(info->egl_ext, "EGL_EXT_buffer_age") != NULL;
    {   /* is there a config that keeps the back buffer on swap? (logged; the kept frame texture does not need it) */
        int pres[] = {E_SURFACE_TYPE, E_WINDOW_BIT | E_PRESERVED_BIT, E_RENDERABLE, E_ES2_BIT, E_NONE};
        P c; int k = 0;
        info->preserved_config = f->eglChooseConfig(f->dpy, pres, &c, 1, &k) && k > 0;
    }
    if (!f->eglChooseConfig(f->dpy, cfg565, cfg, 16, &n) || n < 1) { snprintf(err, (size_t)errn, "no RGB565 ES2 window config (0x%x)", f->eglGetError()); goto fail; }
    for (i = 0; i < n && best < 0; i++) {                       /* exactly 5/6/5 */
        int r = 0, g = 0, b = 0;
        f->eglGetConfigAttrib(f->dpy, cfg[i], E_RED, &r); f->eglGetConfigAttrib(f->dpy, cfg[i], E_GREEN, &g); f->eglGetConfigAttrib(f->dpy, cfg[i], E_BLUE, &b);
        if (r == 5 && g == 6 && b == 5) best = i;
    }
    if (best < 0) best = 0;
    f->eglGetConfigAttrib(f->dpy, cfg[best], E_RED, &info->r); f->eglGetConfigAttrib(f->dpy, cfg[best], E_GREEN, &info->g);
    f->eglGetConfigAttrib(f->dpy, cfg[best], E_BLUE, &info->b); f->eglGetConfigAttrib(f->dpy, cfg[best], E_ALPHA, &info->a);
    f->surf = f->eglCreateWindowSurface(f->dpy, cfg[best], f->nwin, NULL);
    if (!f->surf) { snprintf(err, (size_t)errn, "eglCreateWindowSurface failed (0x%x)", f->eglGetError()); goto fail; }
    f->ctx = f->eglCreateContext(f->dpy, cfg[best], NULL, ctx_attr);
    if (!f->ctx) { snprintf(err, (size_t)errn, "eglCreateContext failed (0x%x)", f->eglGetError()); goto fail; }
    if (!f->eglMakeCurrent(f->dpy, f->surf, f->surf, f->ctx)) { snprintf(err, (size_t)errn, "eglMakeCurrent failed (0x%x)", f->eglGetError()); goto fail; }
    f->eglQuerySurface(f->dpy, f->surf, E_WIDTH, &info->w);
    f->eglQuerySurface(f->dpy, f->surf, E_HEIGHT, &info->h);
    info->swap_interval_ok = f->eglSwapInterval(f->dpy, 1) ? 1 : 0;
    gpufb_fb_info(fbi, info->fbvar, sizeof info->fbvar);
    if (gpufb_after_open) gpufb_after_open(fbi);   /* [splash] the driver cleared the plane: the splash back on it */
    *out = f;
    return 0;
fail:
    gpufb_close(f);
    return -1;
}

/* ---------------------------------------------------------------- the test stand-in (see gpufb.h) */
static int s_err_at = -1, s_hang_at = -1, s_draws, s_swaps;
static void s_v(void) {}
static unsigned s_u(void) { return 1; }
static unsigned s_geterror(void) { return s_err_at >= 0 && s_draws >= s_err_at ? GLV_OUT_OF_MEMORY : GLV_NO_ERROR; }
static void s_draw(unsigned a, int b, unsigned c, const void *d) { (void)a; (void)b; (void)c; (void)d; s_draws++; }
static void s_iv(unsigned what, int *v) { *v = what == GLV_MAX_TEXTURE_SIZE ? 4096 : 0; }
static void s_shiv(unsigned a, unsigned b, int *v) { (void)a; (void)b; *v = 1; }
static unsigned s_fbstatus(unsigned a) { (void)a; return GLV_FRAMEBUFFER_COMPLETE; }
static const unsigned char *s_str(unsigned a) { (void)a; return (const unsigned char *)"stub"; }
static void s_gen(int n, unsigned *ids) { static unsigned next = 1; int i; for (i = 0; i < n; i++) ids[i] = next++; }
static int s_loc(unsigned a, const char *b) { (void)a; (void)b; return 0; }

int gpufb_open_stub(gpufb_t **out, const char *mode, gpufb_info_t *info, gl_api_t *api)
{
    void **slot = (void **)api;
    size_t i;
    gpufb_t *f = calloc(1, sizeof *f);
    *out = NULL;
    if (!f) return -1;
    memset(info, 0, sizeof *info);
    for (i = 0; i < offsetof(gl_api_t, desktop) / sizeof(void *); i++) slot[i] = (void *)s_v;   /* every call: nothing */
    *(void **)&api->CreateShader = (void *)s_u; *(void **)&api->CreateProgram = (void *)s_u;
    *(void **)&api->GetError = (void *)s_geterror; *(void **)&api->DrawElements = (void *)s_draw;
    *(void **)&api->GetIntegerv = (void *)s_iv; *(void **)&api->GetShaderiv = (void *)s_shiv; *(void **)&api->GetProgramiv = (void *)s_shiv;
    *(void **)&api->CheckFramebufferStatus = (void *)s_fbstatus; *(void **)&api->GetString = (void *)s_str;
    *(void **)&api->GenTextures = (void *)s_gen; *(void **)&api->GenBuffers = (void *)s_gen; *(void **)&api->GenFramebuffers = (void *)s_gen;
    *(void **)&api->GetUniformLocation = (void *)s_loc;
    api->GetShaderPrecisionFormat = NULL;
    api->desktop = 0;
    s_err_at = s_hang_at = -1; s_draws = s_swaps = 0;
    if (mode && !strncmp(mode, "error", 5)) s_err_at = atoi(mode + 5);
    if (mode && !strncmp(mode, "hang", 4)) s_hang_at = atoi(mode + 4);
    f->stub = 1; f->fb = info->fb = -1;
    info->w = 800; info->h = 480; info->multi = 1; info->egl_major = 1; info->egl_minor = 4;
    snprintf(info->libs, sizeof info->libs, "STUB (%s)", mode ? mode : "ok");
    snprintf(info->fbvar, sizeof info->fbvar, "no fb (stub)");
    *out = f;
    return 0;
}

int gpufb_swap(gpufb_t *f)
{
    if (f->stub) {
        if (s_hang_at >= 0 && ++s_swaps >= s_hang_at) for (;;) pause();
        usleep(16000);
        return 0;
    }
    if (f->eglSwapBuffers(f->dpy, f->surf)) return 0;
    {
        const int e = f->eglGetError();
        return e ? e : -1;
    }
}

int gpufb_age(gpufb_t *f)
{
    int age = 0;
    if (f->stub) return 0;
    if (!f->age_ext || !f->eglQuerySurface(f->dpy, f->surf, E_BUFFER_AGE, &age)) return 0;
    return age;
}

void gpufb_close(gpufb_t *f)
{
    if (!f) return;
    if (f->stub) { free(f); return; }
    if (f->dpy) {
        if (f->eglMakeCurrent) f->eglMakeCurrent(f->dpy, NULL, NULL, NULL);
        if (f->ctx) f->eglDestroyContext(f->dpy, f->ctx);
        if (f->surf) f->eglDestroySurface(f->dpy, f->surf);
        f->eglTerminate(f->dpy);
    }
    if (f->nwin && f->fbDestroyWindow) f->fbDestroyWindow(f->nwin);
    if (f->ndpy && f->fbDestroyDisplay) f->fbDestroyDisplay(f->ndpy);
    /* the libraries stay loaded (unloading a GPU driver mid-process is not worth the risk) */
    gpufb_restore_screen(f->fb);
    free(f);
}

/* ---------------------------------------------------------------- probe */
static void fill(gles_t *g, int x, int y, int w, int h, uint32_t argb)
{
    draw_op_t o;
    memset(&o, 0, sizeof o);
    o.kind = OP_FILL; o.x = x; o.y = y; o.w = w; o.h = h; o.argb = argb;
    gles_emit(g, &o);
}

static uint16_t to565(uint32_t rgb) { return (uint16_t)((rgb >> 8 & 0xf800) | (rgb >> 5 & 0x07e0) | (rgb >> 3 & 0x001f)); }

int gpufb_probe(int fbi, char *line, int n)
{
    static const uint32_t col[2][4] = {{0xff0000, 0x00ff00, 0x0000ff, 0xffffff}, {0x00ffff, 0xff00ff, 0xffff00, 0x808080}};
    static const int at[4][2] = {{200, 120}, {600, 120}, {200, 360}, {600, 360}};
    gl_api_t api;
    gpufb_info_t info;
    gles_caps_t caps;
    gpufb_t *f = NULL;
    gles_t *g = NULL;
    gles_frame_t *fr = NULL;
    char err[600];
    int frame, k, bad = 0, rc;
    if (gpufb_open(&f, fbi, &info, &api, err, sizeof err)) { snprintf(line, (size_t)n, "PROBE fail fb%d open: %s", fbi, err); return 1; }
    g = gles_new(1024, 2);
    fr = gles_frame_new();
    if (!g || !fr || gles_gl_init(g, &api, info.w, info.h, GLES_FBO, &caps, err, sizeof err)) {
        snprintf(line, (size_t)n, "PROBE fail fb%d gl init: %s", fbi, err);
        bad = 2; goto out;
    }
    for (frame = 0; frame < 2 && !bad; frame++) {
        gles_begin(g, fr, NULL, 0);
        for (k = 0; k < 4; k++) fill(g, (k & 1) * 400, (k >> 1) * 240, 400, 240, 0xff000000u | col[frame][k]);
        gles_end(g);
        if ((rc = gles_gl_draw(g, fr, gpufb_age(f)))) { snprintf(line, (size_t)n, "PROBE fail fb%d draw GL 0x%x", fbi, rc); bad = 3; break; }
        if ((rc = gpufb_swap(f))) { snprintf(line, (size_t)n, "PROBE fail fb%d swap EGL 0x%x", fbi, rc); bad = 4; break; }
        api.Finish();
        usleep(40000);                                          /* past the next vsync: the flip is on the panel */
        for (k = 0; k < 4; k++) {
            const int px = gpufb_read_visible(fbi, at[k][0], at[k][1]);
            if (px != to565(col[frame][k])) {
                snprintf(line, (size_t)n, "PROBE fail fb%d frame %d: panel shows %04x at %d,%d, drew %04x (%s)", fbi, frame, px & 0xffff,
                         at[k][0], at[k][1], to565(col[frame][k]), info.fbvar);
                bad = 5; break;
            }
        }
    }
    if (!bad)
        snprintf(line, (size_t)n, "PROBE ok fb%d %dx%d multi %d EGL %d.%d age %d preserved %d max_tex %d fbo %d highp %d/%d GL %s | %s | %s",
                 fbi, info.w, info.h, info.multi, info.egl_major, info.egl_minor, info.ext_buffer_age, info.preserved_config, caps.max_tex,
                 caps.fbo, caps.highp, caps.highp_bits, caps.vendor, caps.renderer, caps.version);
out:
    if (g) { gles_gl_release(g); gles_free(g); }
    gles_frame_free(fr);
    gpufb_close(f);
    return bad;
}
