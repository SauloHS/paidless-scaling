/* hud.c - on-screen HUD overlay: scaling on/off, fps, capture -> output res.
 *
 * Drawn into the final composed framebuffer (screen or dump FBO) by
 * render_internal() right after the final textured quad.
 *
 * Font: font8x8_basic by Daniel Hepper, 8x8 monochrome bitmap font,
 * ASCII 0x20..0x7E, one byte per row, bit set = pixel, bit 0 = leftmost
 * column. Public Domain (see license note below).
 */
#include "paidless.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * 8x8 monochrome bitmap fonts for rendering
 * Author: Daniel Hepper <daniel@hepper.net>
 *
 * License: Public Domain
 *
 * Based on:
 * // Summary: font8x8.h
 * // 8x8 monochrome bitmap fonts for rendering
 * //
 * // Author:
 * //     Marcel Sondaar
 * //     International Business Machines (public domain VGA fonts)
 * //
 * // License:
 * //     Public Domain
 *
 * Fetched from: https://raw.githubusercontent.com/dhepper/font8x8/master/font8x8_basic.h
 * (entries U+0000..U+001F and U+007F..U+007F omitted; array index 0 = U+0020)
 */
static const unsigned char font8x8_basic[95][8] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0x18, 0x3c, 0x3c, 0x18, 0x18, 0x00, 0x18, 0x00 }, /* ! */
    { 0x36, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* " */
    { 0x36, 0x36, 0x7f, 0x36, 0x7f, 0x36, 0x36, 0x00 }, /* # */
    { 0x0c, 0x3e, 0x03, 0x1e, 0x30, 0x1f, 0x0c, 0x00 }, /* $ */
    { 0x00, 0x63, 0x33, 0x18, 0x0c, 0x66, 0x63, 0x00 }, /* % */
    { 0x1c, 0x36, 0x1c, 0x6e, 0x3b, 0x33, 0x6e, 0x00 }, /* & */
    { 0x06, 0x06, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* ' */
    { 0x18, 0x0c, 0x06, 0x06, 0x06, 0x0c, 0x18, 0x00 }, /* ( */
    { 0x06, 0x0c, 0x18, 0x18, 0x18, 0x0c, 0x06, 0x00 }, /* ) */
    { 0x00, 0x66, 0x3c, 0xff, 0x3c, 0x66, 0x00, 0x00 }, /* * */
    { 0x00, 0x0c, 0x0c, 0x3f, 0x0c, 0x0c, 0x00, 0x00 }, /* + */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x0c, 0x06 }, /* , */
    { 0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x00, 0x00 }, /* - */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0c, 0x0c, 0x00 }, /* . */
    { 0x60, 0x30, 0x18, 0x0c, 0x06, 0x03, 0x01, 0x00 }, /* / */
    { 0x3e, 0x63, 0x73, 0x7b, 0x6f, 0x67, 0x3e, 0x00 }, /* 0 */
    { 0x0c, 0x0e, 0x0c, 0x0c, 0x0c, 0x0c, 0x3f, 0x00 }, /* 1 */
    { 0x1e, 0x33, 0x30, 0x1c, 0x06, 0x33, 0x3f, 0x00 }, /* 2 */
    { 0x1e, 0x33, 0x30, 0x1c, 0x30, 0x33, 0x1e, 0x00 }, /* 3 */
    { 0x38, 0x3c, 0x36, 0x33, 0x7f, 0x30, 0x78, 0x00 }, /* 4 */
    { 0x3f, 0x03, 0x1f, 0x30, 0x30, 0x33, 0x1e, 0x00 }, /* 5 */
    { 0x1c, 0x06, 0x03, 0x1f, 0x33, 0x33, 0x1e, 0x00 }, /* 6 */
    { 0x3f, 0x33, 0x30, 0x18, 0x0c, 0x0c, 0x0c, 0x00 }, /* 7 */
    { 0x1e, 0x33, 0x33, 0x1e, 0x33, 0x33, 0x1e, 0x00 }, /* 8 */
    { 0x1e, 0x33, 0x33, 0x3e, 0x30, 0x18, 0x0e, 0x00 }, /* 9 */
    { 0x00, 0x0c, 0x0c, 0x00, 0x00, 0x0c, 0x0c, 0x00 }, /* : */
    { 0x00, 0x0c, 0x0c, 0x00, 0x00, 0x0c, 0x0c, 0x06 }, /* ; */
    { 0x18, 0x0c, 0x06, 0x03, 0x06, 0x0c, 0x18, 0x00 }, /* < */
    { 0x00, 0x00, 0x3f, 0x00, 0x00, 0x3f, 0x00, 0x00 }, /* = */
    { 0x06, 0x0c, 0x18, 0x30, 0x18, 0x0c, 0x06, 0x00 }, /* > */
    { 0x1e, 0x33, 0x30, 0x18, 0x0c, 0x00, 0x0c, 0x00 }, /* ? */
    { 0x3e, 0x63, 0x7b, 0x7b, 0x7b, 0x03, 0x1e, 0x00 }, /* @ */
    { 0x0c, 0x1e, 0x33, 0x33, 0x3f, 0x33, 0x33, 0x00 }, /* A */
    { 0x3f, 0x66, 0x66, 0x3e, 0x66, 0x66, 0x3f, 0x00 }, /* B */
    { 0x3c, 0x66, 0x03, 0x03, 0x03, 0x66, 0x3c, 0x00 }, /* C */
    { 0x1f, 0x36, 0x66, 0x66, 0x66, 0x36, 0x1f, 0x00 }, /* D */
    { 0x7f, 0x46, 0x16, 0x1e, 0x16, 0x46, 0x7f, 0x00 }, /* E */
    { 0x7f, 0x46, 0x16, 0x1e, 0x16, 0x06, 0x0f, 0x00 }, /* F */
    { 0x3c, 0x66, 0x03, 0x03, 0x73, 0x66, 0x7c, 0x00 }, /* G */
    { 0x33, 0x33, 0x33, 0x3f, 0x33, 0x33, 0x33, 0x00 }, /* H */
    { 0x1e, 0x0c, 0x0c, 0x0c, 0x0c, 0x0c, 0x1e, 0x00 }, /* I */
    { 0x78, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1e, 0x00 }, /* J */
    { 0x67, 0x66, 0x36, 0x1e, 0x36, 0x66, 0x67, 0x00 }, /* K */
    { 0x0f, 0x06, 0x06, 0x06, 0x46, 0x66, 0x7f, 0x00 }, /* L */
    { 0x63, 0x77, 0x7f, 0x7f, 0x6b, 0x63, 0x63, 0x00 }, /* M */
    { 0x63, 0x67, 0x6f, 0x7b, 0x73, 0x63, 0x63, 0x00 }, /* N */
    { 0x1c, 0x36, 0x63, 0x63, 0x63, 0x36, 0x1c, 0x00 }, /* O */
    { 0x3f, 0x66, 0x66, 0x3e, 0x06, 0x06, 0x0f, 0x00 }, /* P */
    { 0x1e, 0x33, 0x33, 0x33, 0x3b, 0x1e, 0x38, 0x00 }, /* Q */
    { 0x3f, 0x66, 0x66, 0x3e, 0x36, 0x66, 0x67, 0x00 }, /* R */
    { 0x1e, 0x33, 0x07, 0x0e, 0x38, 0x33, 0x1e, 0x00 }, /* S */
    { 0x3f, 0x2d, 0x0c, 0x0c, 0x0c, 0x0c, 0x1e, 0x00 }, /* T */
    { 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3f, 0x00 }, /* U */
    { 0x33, 0x33, 0x33, 0x33, 0x33, 0x1e, 0x0c, 0x00 }, /* V */
    { 0x63, 0x63, 0x63, 0x6b, 0x7f, 0x77, 0x63, 0x00 }, /* W */
    { 0x63, 0x63, 0x36, 0x1c, 0x1c, 0x36, 0x63, 0x00 }, /* X */
    { 0x33, 0x33, 0x33, 0x1e, 0x0c, 0x0c, 0x1e, 0x00 }, /* Y */
    { 0x7f, 0x63, 0x31, 0x18, 0x4c, 0x66, 0x7f, 0x00 }, /* Z */
    { 0x1e, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1e, 0x00 }, /* [ */
    { 0x03, 0x06, 0x0c, 0x18, 0x30, 0x60, 0x40, 0x00 }, /* \ */
    { 0x1e, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1e, 0x00 }, /* ] */
    { 0x08, 0x1c, 0x36, 0x63, 0x00, 0x00, 0x00, 0x00 }, /* ^ */
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff }, /* _ */
    { 0x0c, 0x0c, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* ` */
    { 0x00, 0x00, 0x1e, 0x30, 0x3e, 0x33, 0x6e, 0x00 }, /* a */
    { 0x07, 0x06, 0x06, 0x3e, 0x66, 0x66, 0x3b, 0x00 }, /* b */
    { 0x00, 0x00, 0x1e, 0x33, 0x03, 0x33, 0x1e, 0x00 }, /* c */
    { 0x38, 0x30, 0x30, 0x3e, 0x33, 0x33, 0x6e, 0x00 }, /* d */
    { 0x00, 0x00, 0x1e, 0x33, 0x3f, 0x03, 0x1e, 0x00 }, /* e */
    { 0x1c, 0x36, 0x06, 0x0f, 0x06, 0x06, 0x0f, 0x00 }, /* f */
    { 0x00, 0x00, 0x6e, 0x33, 0x33, 0x3e, 0x30, 0x1f }, /* g */
    { 0x07, 0x06, 0x36, 0x6e, 0x66, 0x66, 0x67, 0x00 }, /* h */
    { 0x0c, 0x00, 0x0e, 0x0c, 0x0c, 0x0c, 0x1e, 0x00 }, /* i */
    { 0x30, 0x00, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1e }, /* j */
    { 0x07, 0x06, 0x66, 0x36, 0x1e, 0x36, 0x67, 0x00 }, /* k */
    { 0x0e, 0x0c, 0x0c, 0x0c, 0x0c, 0x0c, 0x1e, 0x00 }, /* l */
    { 0x00, 0x00, 0x33, 0x7f, 0x7f, 0x6b, 0x63, 0x00 }, /* m */
    { 0x00, 0x00, 0x1f, 0x33, 0x33, 0x33, 0x33, 0x00 }, /* n */
    { 0x00, 0x00, 0x1e, 0x33, 0x33, 0x33, 0x1e, 0x00 }, /* o */
    { 0x00, 0x00, 0x3b, 0x66, 0x66, 0x3e, 0x06, 0x0f }, /* p */
    { 0x00, 0x00, 0x6e, 0x33, 0x33, 0x3e, 0x30, 0x78 }, /* q */
    { 0x00, 0x00, 0x3b, 0x6e, 0x66, 0x06, 0x0f, 0x00 }, /* r */
    { 0x00, 0x00, 0x3e, 0x03, 0x1e, 0x30, 0x1f, 0x00 }, /* s */
    { 0x08, 0x0c, 0x3e, 0x0c, 0x0c, 0x2c, 0x18, 0x00 }, /* t */
    { 0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x6e, 0x00 }, /* u */
    { 0x00, 0x00, 0x33, 0x33, 0x33, 0x1e, 0x0c, 0x00 }, /* v */
    { 0x00, 0x00, 0x63, 0x6b, 0x7f, 0x7f, 0x36, 0x00 }, /* w */
    { 0x00, 0x00, 0x63, 0x36, 0x1c, 0x36, 0x63, 0x00 }, /* x */
    { 0x00, 0x00, 0x33, 0x33, 0x33, 0x3e, 0x30, 0x1f }, /* y */
    { 0x00, 0x00, 0x3f, 0x19, 0x0c, 0x26, 0x3f, 0x00 }, /* z */
    { 0x38, 0x0c, 0x0c, 0x07, 0x0c, 0x0c, 0x38, 0x00 }, /* { */
    { 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x00 }, /* | */
    { 0x07, 0x0c, 0x0c, 0x38, 0x0c, 0x0c, 0x07, 0x00 }, /* } */
    { 0x6e, 0x3b, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }, /* ~ */};

/* Each font pixel is drawn at HUD_SCALE screen pixels. */
#define HUD_SCALE      2
#define HUD_MARGIN     8
#define HUD_LINE_STEP  (8 * HUD_SCALE + 6)
#define ATLAS_W        (95 * 8)
#define ATLAS_H        8
#define HUD_MAX_CHARS  256

typedef struct {
    bool inited;
    bool failed;
    GLuint prog, tex, vao, vbo;
    GLint loc_res, loc_off, loc_color, loc_tex;
} hud_state;

static hud_state s;

static GLuint hud_compile(GLenum type, const char *src, const char *label)
{
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(sh, sizeof log, NULL, log);
        fprintf(stderr, "[hud] %s compile failed:\n%s\n", label, log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static bool hud_lazy_init(void)
{
    static const char *vs =
        "#version 330 core\n"
        "layout(location=0) in vec2 aPos;\n"   /* pixels, origin top-left */
        "layout(location=1) in vec2 aUV;\n"
        "uniform vec2 uRes;\n"
        "uniform vec2 uOff;\n"
        "out vec2 vUV;\n"
        "void main(){\n"
        "  vec2 p = aPos + uOff;\n"
        "  gl_Position = vec4(p.x / uRes.x * 2.0 - 1.0, 1.0 - p.y / uRes.y * 2.0, 0.0, 1.0);\n"
        "  vUV = aUV;\n"
        "}\n";
    static const char *fs =
        "#version 330 core\n"
        "in vec2 vUV;\n"
        "out vec4 o;\n"
        "uniform sampler2D uTex;\n"
        "uniform vec3 uColor;\n"
        "void main(){\n"
        "  float a = texture(uTex, vUV).r;\n"
        "  o = vec4(uColor, a);\n"
        "}\n";

    GLuint v = hud_compile(GL_VERTEX_SHADER, vs, "hud vs");
    GLuint f = hud_compile(GL_FRAGMENT_SHADER, fs, "hud fs");
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return false; }
    s.prog = glCreateProgram();
    glAttachShader(s.prog, v);
    glAttachShader(s.prog, f);
    glLinkProgram(s.prog);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(s.prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(s.prog, sizeof log, NULL, log);
        fprintf(stderr, "[hud] link failed:\n%s\n", log);
        return false;
    }
    s.loc_res   = glGetUniformLocation(s.prog, "uRes");
    s.loc_off   = glGetUniformLocation(s.prog, "uOff");
    s.loc_color = glGetUniformLocation(s.prog, "uColor");
    s.loc_tex   = glGetUniformLocation(s.prog, "uTex");

    /* 95-glyph atlas, 8 rows, one red channel per font pixel. */
    unsigned char atlas[ATLAS_W * ATLAS_H];
    memset(atlas, 0, sizeof atlas);
    for (int i = 0; i < 95; i++)
        for (int row = 0; row < 8; row++)
            for (int col = 0; col < 8; col++)
                if ((font8x8_basic[i][row] >> col) & 1)
                    atlas[row * ATLAS_W + i * 8 + col] = 0xFF;

    glGenTextures(1, &s.tex);
    glBindTexture(GL_TEXTURE_2D, s.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, ATLAS_W, ATLAS_H, 0,
                 GL_RED, GL_UNSIGNED_BYTE, atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenVertexArrays(1, &s.vao);
    glGenBuffers(1, &s.vbo);
    glBindVertexArray(s.vao);
    glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 (GLsizeiptr)HUD_MAX_CHARS * 6 * 4 * sizeof(float), NULL,
                 GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          (void *)(2 * sizeof(float)));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "[hud] init GL error 0x%x\n", err);
        return false;
    }
    return true;
}

static int emit_text(float *v, int vi, const char *txt, float x, float y)
{
    for (const char *p = txt; *p && vi < HUD_MAX_CHARS * 6 * 4 - 24; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c > 0x7E) c = '?';
        int idx = c - 0x20;
        float u0 = (float)(idx * 8) / ATLAS_W;
        float u1 = (float)(idx * 8 + 8) / ATLAS_W;
        float x0 = x, x1 = x + 8.0f * HUD_SCALE;
        float y0 = y, y1 = y + 8.0f * HUD_SCALE;
        float quad[6][4] = {
            { x0, y0, u0, 0.0f }, { x1, y0, u1, 0.0f }, { x0, y1, u0, 1.0f },
            { x1, y0, u1, 0.0f }, { x1, y1, u1, 1.0f }, { x0, y1, u0, 1.0f },
        };
        memcpy(v + vi, quad, sizeof quad);
        vi += 24;
        x += 8.0f * HUD_SCALE;
    }
    return vi;
}

bool hud_init(app *a)
{
    (void)a;
    if (s.failed) return false;
    if (s.inited) return true;
    s.inited = hud_lazy_init();
    if (!s.inited) s.failed = true;
    return s.inited;
}

void hud_draw(app *a)
{
    if (a->headless) return;    /* plain dump stays clean; MAP_DUMP is not headless */
    if (!s.inited) {
        if (s.failed || !hud_init(a)) return;
    }

    char line1[64], line2[64];
    snprintf(line1, sizeof line1, "paidless %s  fps %.0f",
             a->scaling_off ? "OFF" : "ON", (double)a->fps);
    snprintf(line2, sizeof line2, "%dx%d > %dx%d",
             a->cap_w, a->cap_h, a->cfg.out_w, a->cfg.out_h);

    float verts[HUD_MAX_CHARS * 6 * 4];
    int vi = emit_text(verts, 0, line1, HUD_MARGIN, HUD_MARGIN);
    vi = emit_text(verts, vi, line2, HUD_MARGIN, HUD_MARGIN + HUD_LINE_STEP);
    int nverts = vi / 4;
    if (nverts <= 0) return;

    /* save state we touch */
    GLboolean blend_on  = glIsEnabled(GL_BLEND);
    GLboolean depth_on  = glIsEnabled(GL_DEPTH_TEST);
    GLboolean scissor_on= glIsEnabled(GL_SCISSOR_TEST);
    GLint prev_prog, prev_act, prev_tex, prev_samp, prev_vao, prev_ab;
    GLint bsrc, bdst, bsrc_a, bdst_a;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_act);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
    glGetIntegerv(GL_SAMPLER_BINDING, &prev_samp);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_ab);
    glGetIntegerv(GL_BLEND_SRC_RGB, &bsrc);
    glGetIntegerv(GL_BLEND_DST_RGB, &bdst);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &bsrc_a);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &bdst_a);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);

    glUseProgram(s.prog);
    glUniform2f(s.loc_res, (float)a->cfg.out_w, (float)a->cfg.out_h);
    glUniform1i(s.loc_tex, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.tex);
    glBindSampler(0, 0);
    glBindVertexArray(s.vao);
    glBindBuffer(GL_ARRAY_BUFFER, s.vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)vi * sizeof(float), verts);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prev_ab);

    /* 1px down-right black shadow first, then white text */
    glUniform3f(s.loc_color, 0.0f, 0.0f, 0.0f);
    glUniform2f(s.loc_off, 1.0f, 1.0f);
    glDrawArrays(GL_TRIANGLES, 0, nverts);
    glUniform3f(s.loc_color, 1.0f, 1.0f, 1.0f);
    glUniform2f(s.loc_off, 0.0f, 0.0f);
    glDrawArrays(GL_TRIANGLES, 0, nverts);

    /* restore */
    glBindSampler(0, (GLuint)prev_samp);
    glActiveTexture((GLenum)prev_act);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prev_tex);
    glBindVertexArray((GLuint)prev_vao);
    glUseProgram((GLuint)prev_prog);
    glBlendFuncSeparate((GLenum)bsrc, (GLenum)bdst, (GLenum)bsrc_a, (GLenum)bdst_a);
    if (!blend_on) glDisable(GL_BLEND);
    if (depth_on) glEnable(GL_DEPTH_TEST);
    if (scissor_on) glEnable(GL_SCISSOR_TEST);
}

void hud_shutdown(app *a)
{
    (void)a;
    if (s.prog) glDeleteProgram(s.prog);
    if (s.tex) glDeleteTextures(1, &s.tex);
    if (s.vbo) glDeleteBuffers(1, &s.vbo);
    if (s.vao) glDeleteVertexArrays(1, &s.vao);
    memset(&s, 0, sizeof s);
}
