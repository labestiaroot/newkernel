/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2026 the EMBER16 authors */
/* [gpu] The GL ES 2 calls our GPU back end (gles.c) uses, as a table of function pointers. Filled either by our own
 * loader of the unit's Vivante framebuffer libraries (gpufb.c, dlopen of one driver flavour) or, on the Mac, from the
 * system's desktop OpenGL (tools/gpu_mac.c). No GL headers are needed: the few enum values are defined here. */
#ifndef SP16_GLAPI_H
#define SP16_GLAPI_H

typedef struct gl_api {
    void (*ActiveTexture)(unsigned);
    void (*AttachShader)(unsigned, unsigned);
    void (*BindAttribLocation)(unsigned, unsigned, const char *);
    void (*BindBuffer)(unsigned, unsigned);
    void (*BindFramebuffer)(unsigned, unsigned);
    void (*BindTexture)(unsigned, unsigned);
    void (*BlendFunc)(unsigned, unsigned);
    void (*BufferData)(unsigned, long, const void *, unsigned);
    unsigned (*CheckFramebufferStatus)(unsigned);
    void (*Clear)(unsigned);
    void (*ClearColor)(float, float, float, float);
    void (*CompileShader)(unsigned);
    unsigned (*CreateProgram)(void);
    unsigned (*CreateShader)(unsigned);
    void (*DeleteBuffers)(int, const unsigned *);
    void (*DeleteFramebuffers)(int, const unsigned *);
    void (*DeleteProgram)(unsigned);
    void (*DeleteShader)(unsigned);
    void (*DeleteTextures)(int, const unsigned *);
    void (*Disable)(unsigned);
    void (*DrawElements)(unsigned, int, unsigned, const void *);
    void (*Enable)(unsigned);
    void (*EnableVertexAttribArray)(unsigned);
    void (*Finish)(void);
    void (*FramebufferTexture2D)(unsigned, unsigned, unsigned, unsigned, int);
    void (*GenBuffers)(int, unsigned *);
    void (*GenFramebuffers)(int, unsigned *);
    void (*GenTextures)(int, unsigned *);
    unsigned (*GetError)(void);
    void (*GetIntegerv)(unsigned, int *);
    void (*GetProgramInfoLog)(unsigned, int, int *, char *);
    void (*GetProgramiv)(unsigned, unsigned, int *);
    void (*GetShaderInfoLog)(unsigned, int, int *, char *);
    void (*GetShaderiv)(unsigned, unsigned, int *);
    void (*GetShaderPrecisionFormat)(unsigned, unsigned, int *, int *);   /* may be NULL (desktop GL 2.1) */
    const unsigned char *(*GetString)(unsigned);
    int (*GetUniformLocation)(unsigned, const char *);
    void (*LinkProgram)(unsigned);
    void (*PixelStorei)(unsigned, int);
    void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *);
    void (*Scissor)(int, int, int, int);
    void (*ShaderSource)(unsigned, int, const char *const *, const int *);
    void (*TexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
    void (*TexParameteri)(unsigned, unsigned, int);
    void (*TexSubImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
    void (*Uniform1f)(int, float);
    void (*Uniform1i)(int, int);
    void (*Uniform2f)(int, float, float);
    void (*Uniform3f)(int, float, float, float);          /* [theme] */
    void (*Uniform4f)(int, float, float, float, float);   /* [theme] */
    void (*UseProgram)(unsigned);
    void (*VertexAttribPointer)(unsigned, int, unsigned, unsigned char, int, const void *);
    void (*Viewport)(int, int, int, int);
    void (*BufferSubData)(unsigned, long, long, const void *);   /* [gpu612] optional (NULL = BufferData only) */
    int desktop;                 /* 1 = desktop GL (GLSL 1.20 prefix instead of the ES precision lines) */
} gl_api_t;

/* enum values (GLES 2.0, same numbers in desktop GL) */
#define GLV_NO_ERROR 0
#define GLV_TRIANGLES 0x0004
#define GLV_SRC_ALPHA 0x0302
#define GLV_ONE_MINUS_SRC_ALPHA 0x0303
#define GLV_ONE 1
#define GLV_ZERO 0
#define GLV_BLEND 0x0BE2
#define GLV_DITHER 0x0BD0
#define GLV_SCISSOR_TEST 0x0C11
#define GLV_DEPTH_TEST 0x0B71
#define GLV_CULL_FACE 0x0B44
#define GLV_UNPACK_ALIGNMENT 0x0CF5
#define GLV_PACK_ALIGNMENT 0x0D05
#define GLV_MAX_TEXTURE_SIZE 0x0D33
#define GLV_TEXTURE_2D 0x0DE1
#define GLV_UNSIGNED_BYTE 0x1401
#define GLV_UNSIGNED_SHORT 0x1403
#define GLV_FLOAT 0x1406
#define GLV_RGBA 0x1908
#define GLV_RGB 0x1907
#define GLV_VENDOR 0x1F00
#define GLV_RENDERER 0x1F01
#define GLV_VERSION 0x1F02
#define GLV_EXTENSIONS 0x1F03
#define GLV_NEAREST 0x2600
#define GLV_TEXTURE_MAG_FILTER 0x2800
#define GLV_TEXTURE_MIN_FILTER 0x2801
#define GLV_TEXTURE_WRAP_S 0x2802
#define GLV_TEXTURE_WRAP_T 0x2803
#define GLV_CLAMP_TO_EDGE 0x812F
#define GLV_TEXTURE0 0x84C0
#define GLV_ARRAY_BUFFER 0x8892
#define GLV_ELEMENT_ARRAY_BUFFER 0x8893
#define GLV_STREAM_DRAW 0x88E0
#define GLV_DYNAMIC_DRAW 0x88E8
#define GLV_STATIC_DRAW 0x88E4
#define GLV_FRAGMENT_SHADER 0x8B30
#define GLV_VERTEX_SHADER 0x8B31
#define GLV_COMPILE_STATUS 0x8B81
#define GLV_LINK_STATUS 0x8B82
#define GLV_HIGH_FLOAT 0x8DF2
#define GLV_COLOR_BUFFER_BIT 0x4000
#define GLV_FRAMEBUFFER 0x8D40
#define GLV_COLOR_ATTACHMENT0 0x8CE0
#define GLV_FRAMEBUFFER_COMPLETE 0x8CD5
#define GLV_OUT_OF_MEMORY 0x0505

#endif
