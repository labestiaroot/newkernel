/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [gpu] GL ES 2 back end for our draw operations (sp16.h draw_op_t). Our own code.
 *
 * Two halves, so the GL work can live on its own thread:
 *   builder (one thread, the one that runs the page walkers): gles_begin / gles_emit / gles_end turn draw ops into a
 *     frame: one vertex list in painter's order, the texture uploads it needs (skin pictures and glyphs packed into
 *     atlas pages on first sight) and the damage rectangles. No GL calls.
 *   GL side (the thread with the context current): gles_gl_init / gles_gl_draw / gles_gl_release.
 * A frame is built by the builder, then handed to the GL side; frames are executed in the order they were built and
 * never dropped (uploads ride in them).
 *
 * Pixel rules (same numbers as the C canvas, gfx.c / render_c.c / text.c): pictures straight alpha, sampled at texel
 * centres on whole pixels (no filtering), tint = per channel (s * t + 127) / 255, alpha = a * opacity / 100; OP_FILL
 * alpha = the colour's alpha; text = text.c's FreeType glyphs at text.c's positions; OP_IMAGE_XF = rotated with a
 * 4-tap bilinear on alpha-weighted pixels and the pie mask around the pivot. Drawn into an 8-bit RGBA texture (the
 * whole frame, kept between frames), then copied to the window surface (RGB565 on the unit) - so the 16-bit rounding
 * happens once, as on the CPU path. */
#ifndef SP16_GLES_H
#define SP16_GLES_H
#include "sp16.h"
#include "glapi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gles gles_t;
typedef struct gles_frame gles_frame_t;

typedef struct {
    int max_tex;               /* GL_MAX_TEXTURE_SIZE */
    int page;                  /* atlas page side used */
    int fbo;                   /* 1 = drawing into the kept RGBA8 frame texture (partial redraw), 0 = straight to the window */
    int highp;                 /* fragment shader got highp */
    int highp_bits;            /* precision bits of highp float in the fragment shader (0 = not asked) */
    char vendor[64], renderer[96], version[96];
    char ext[1024];            /* GL extensions (cut) */
} gles_caps_t;

typedef struct {
    int quads, batches, uploads, upload_px, culled, rects;
} gles_stats_t;

gles_t *gles_new(int page_size, int max_pages);
void gles_set_page_size(gles_t *g, int page_size);       /* before the first gles_begin */
void gles_free(gles_t *g);                               /* after gles_gl_release */
gles_frame_t *gles_frame_new(void);
void gles_frame_free(gles_frame_t *f);

/* ---- builder ---- */
void gles_begin(gles_t *g, gles_frame_t *f, const rect_t *damage, int n);   /* n = 0: the whole screen */
void gles_emit(void *gles, const draw_op_t *op);                            /* an emit_fn */
int gles_hit(const gles_t *g, int x0, int y0, int x1, int y1);   /* [optui] does the box meet this frame's damage? */
void gles_dynamic(gles_t *g, const image_t *im);         /* its pixels changed: upload again on its next use */
/* [plaits-wide] only this part of it changed (more than one before it is drawn: their box) */
void gles_dynamic_part(gles_t *g, const image_t *im, int x, int y, int w, int h);
/* [picture] the box of an engine's picture (screen pixels): shown in its own colours when a theme recolours the frame;
 * x1 <= x0 = none. Builder side; the caller repaints the box when it changes */
void gles_raw(gles_t *g, int x0, int y0, int x1, int y1);
/* [optui] the start-up pictures are in (before that frame's gles_end): later ones get small textures, not the big page (gles.c page_t) */
void gles_seal(gles_t *g);
int gles_reserve_glyph(gles_t *g, unsigned ch, int size, int xscale);   /* a character that will be drawn: made and uploaded now; 0 ok */
int gles_reserve(gles_t *g, const image_t *im);          /* pack (and stage the upload) now; 0 ok, -1 no room */
void gles_end(gles_t *g);
const gles_stats_t *gles_frame_stats(const gles_frame_t *f);
int gles_pages_used(const gles_t *g);
long gles_atlas_px(const gles_t *g);                      /* texels packed so far */
void gles_test_tint(gles_t *g, uint32_t rgb);
void gles_test_window(gles_t *g, unsigned fbo);            /* testing (Mac): the "window" is this FBO, not 0 */             /* testing: multiply every picture by this (proves the path) */

/* ---- GL side ---- */
/* flags: GLES_FBO = draw into the kept frame texture (else straight to the window), GLES_NO_WINDOW = no window
 * copy (headless: the Mac compares, gles_gl_readback) */
enum { GLES_FBO = 1, GLES_NO_WINDOW = 2 };
int gles_gl_init(gles_t *g, const gl_api_t *gl, int w, int h, int flags, gles_caps_t *caps, char *err, int errn);
/* buffer_age: the window buffer's age (EGL_EXT_buffer_age), 0 = unknown = copy the whole frame */
int gles_gl_draw(gles_t *g, gles_frame_t *f, int buffer_age);   /* 0 ok, else the GL error */
long gles_copied(const gles_t *g);           /* [smooth] px the last frame copied to the window */
int gles_gl_readback(gles_t *g, uint32_t *rgb);           /* the kept frame -> 0x00RRGGBB, screen order (fbo only) */
void gles_gl_release(gles_t *g);
#if SP16_GPU_GBM
/* [gpu612] the GL side's time split since the last take (GL thread only): ms summed over frames */
typedef struct { long frames, quads, batches, rects, draws, copy_px; double upload_ms, vbo_ms, fbo_ms, copy_ms, finish_ms; } gles_glprof_t;
void gles_glprof_take(gles_t *g, gles_glprof_t *out);
#endif

#ifdef __cplusplus
}
#endif
#endif
