#include "paidless.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* CPU-side FSR constant generation (A_CPU build of AMD ffx headers). */
#define A_CPU 1
#include "ffx_a.h"
#include "ffx_fsr1.h"

static void ensure_rt(GLuint *fbo, GLuint *tex, int *cw, int *ch, int w, int h)
{
    if (*fbo && *cw == w && *ch == h) return;
    if (*fbo) glDeleteFramebuffers(1, fbo);
    if (*tex) glDeleteTextures(1, tex);
    glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    *cw = w; *ch = h;
}

/* Draw a fullscreen triangle pair sampling `tex`, flipped vertically
   (GL textures are bottom-up; X pixmaps are top-down). */
static void blit(app *a, GLuint prog, GLuint tex, int vertex_attr_ok)
{
    glUseProgram(prog);
    glBindVertexArray(a->vao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindSampler(0, a->sampler_linear);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindSampler(0, 0);
    glBindVertexArray(0);
    (void)vertex_attr_ok;
}

/* Copy the captured source into an RGBA8 texture. The glX pixmap texture is a
   live view of the X pixmap; sampling it directly is unreliable across drivers,
   so we blit it once into a normal texture we fully control. */
static void flip_source(app *a)
{
    ensure_rt(&a->fbo_a, &a->tex_a, &a->rt_a_w, &a->rt_a_h, a->cap_w, a->cap_h);
    glBindFramebuffer(GL_FRAMEBUFFER, a->fbo_a);
    glViewport(0, 0, a->cap_w, a->cap_h);
    glUseProgram(a->prog_quad);
    glUniform2f(a->loc_q_flip, 1.0f, 1.0f);
    glUniform1i(a->loc_q_mode, 0);
    glBindVertexArray(a->vao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    glBindSampler(0, a->sampler_nearest);
    glUniform1i(a->loc_q_src, 0);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindSampler(0, 0);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    /* The X pixmap is top-down; flip on the vertical axis for GL's bottom-up. */
    GLuint tmp_tex = a->tex_src;
    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    (void)tmp_tex;
}

/* Run the selected upscaler from a->tex_a (src size) into dst fbo. */
static void upscale(app *a, GLuint dst_fbo, int out_w, int out_h)
{
    glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
    glViewport(0, 0, out_w, out_h);
    glDisable(GL_BLEND);

    switch (a->cfg.screen) {
    case SC_FSR: {
        /* EASU into fbo_out, then optional RCAS */
        varAU4(c0); varAU4(c1); varAU4(c2); varAU4(c3);
        FsrEasuCon(c0, c1, c2, c3,
                   (float)a->cap_w, (float)a->cap_h,
                   (float)a->cap_w, (float)a->cap_h,
                   (float)out_w, (float)out_h);
        glUseProgram(a->prog_easu);
        glUniform1i(a->loc_e_src, 0);
        glUniform4ui(a->loc_e_con[0], c0[0], c0[1], c0[2], c0[3]);
        glUniform4ui(a->loc_e_con[1], c1[0], c1[1], c1[2], c1[3]);
        glUniform4ui(a->loc_e_con[2], c2[0], c2[1], c2[2], c2[3]);
        glUniform4ui(a->loc_e_con[3], c3[0], c3[1], c3[2], c3[3]);
        glBindVertexArray(a->vao);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, a->tex_a);
        glBindSampler(0, a->sampler_linear);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindSampler(0, 0);
        glBindVertexArray(0);

        if (a->cfg.sharpness > 0.0f) {
            ensure_rt(&a->fbo_b, &a->tex_b, &a->rt_out_w, &a->rt_out_h, out_w, out_h);
            varAU4(rcon);
            FsrRcasCon(rcon, 2.0f - a->cfg.sharpness * 2.0f);
            glBindFramebuffer(GL_FRAMEBUFFER, a->fbo_b);
            glViewport(0, 0, out_w, out_h);
            glUseProgram(a->prog_rcas);
            glUniform1i(a->loc_r_src, 0);
            glUniform4ui(a->loc_r_con, rcon[0], rcon[1], rcon[2], rcon[3]);
            glBindVertexArray(a->vao);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, a->tex_out);
            glBindSampler(0, a->sampler_nearest);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glBindSampler(0, 0);
            glBindVertexArray(0);
            /* present RCAS result into dst */
            glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
            glViewport(0, 0, out_w, out_h);
            glUseProgram(a->prog_quad);
            glUniform2f(a->loc_q_flip, 1.0f, 1.0f);
            glUniform1i(a->loc_q_mode, 0);
            glBindVertexArray(a->vao);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, a->tex_b);
            glBindSampler(0, a->sampler_nearest);
            glDrawArrays(GL_TRIANGLES, 0, 6);
            glBindSampler(0, 0);
            glBindVertexArray(0);
        }
        break;
    }
    case SC_BICUBIC:
        glUseProgram(a->prog_quad);
        glUniform2f(a->loc_q_flip, 1.0f, 1.0f);
        glUniform1i(a->loc_q_mode, 2);
        glUniform2f(a->loc_q_scale, 1.0f / a->cap_w, 1.0f / a->cap_h);
        blit(a, a->prog_quad, a->tex_a, 0);
        break;
    default: /* nearest / bilinear */
        glUseProgram(a->prog_quad);
        glUniform2f(a->loc_q_flip, 1.0f, 1.0f);
        glUniform1i(a->loc_q_mode, a->cfg.screen == SC_NEAREST ? 0 : 1);
        glBindVertexArray(a->vao);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, a->tex_a);
        glBindSampler(0, a->cfg.screen == SC_NEAREST ? a->sampler_nearest : a->sampler_linear);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindSampler(0, 0);
        glBindVertexArray(0);
        break;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/* Compute destination rect (letterboxed, aspect-preserved) inside the monitor. */
static void compute_dest(app *a)
{
    int sw = a->cap_w, sh = a->cap_h;
    int ow = a->cfg.out_w, oh = a->cfg.out_h;

    if (a->scaling_off && sw > 0 && sh > 0) {
        a->dest_w = sw;
        a->dest_h = sh;
    } else if (a->cfg.integer_scale > 0 && sw > 0 && sh > 0) {
        int k = a->cfg.integer_scale;
        int w = sw * k, h = sh * k;
        if (w > ow || h > oh) {
            k = ow / sw; int kh = oh / sh; if (kh < k) k = kh;
            if (k < 1) k = 1;
            w = sw * k; h = sh * k;
        }
        a->dest_w = w; a->dest_h = h;
    } else {
        double sa = (double)sw / sh;
        double da = (double)ow / oh;
        if (sa > da) { a->dest_w = ow; a->dest_h = (int)(ow / sa + 0.5); }
        else         { a->dest_h = oh; a->dest_w = (int)(oh * sa + 0.5); }
    }
    a->dest_x = (ow - a->dest_w) / 2;
    a->dest_y = (oh - a->dest_h) / 2;
}

static void render_internal(app *a, bool present)
{
    if ((!a->game && a->cap_backend != CAP_PORTAL && a->cap_backend != CAP_NESTED)
        || a->cap_w <= 0 || a->cap_h <= 0) return;

    capture_bind_texture(a);
    flip_source(a);
    compute_dest(a);

    GLuint comp_tex;
    if (a->scaling_off) {
        /* scaling off: 1:1 nearest centered, skip the upscaler */
        comp_tex = a->tex_a;
    } else {
        ensure_rt(&a->fbo_out, &a->tex_out, &a->rt_out_w, &a->rt_out_h, a->dest_w, a->dest_h);
        upscale(a, a->fbo_out, a->dest_w, a->dest_h);
        comp_tex = a->tex_out;
    }

    /* compose letterboxed output into either the display or a final FBO */
    ensure_rt(&a->fbo_final, &a->tex_final, &a->rt_final_w, &a->rt_final_h,
              a->cfg.out_w, a->cfg.out_h);
    GLuint target_fbo = present ? 0 : a->fbo_final;
    glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
    glViewport(0, 0, a->cfg.out_w, a->cfg.out_h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_SCISSOR_TEST);
    glScissor(a->dest_x, a->dest_y, a->dest_w, a->dest_h);
    glViewport(a->dest_x, a->dest_y, a->dest_w, a->dest_h);
    glUseProgram(a->prog_quad);
    glUniform2f(a->loc_q_flip, 1.0f, 1.0f);
    glUniform1i(a->loc_q_mode, 0);
    glBindVertexArray(a->vao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, comp_tex);
    glBindSampler(0, a->scaling_off ? a->sampler_nearest : a->sampler_linear);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindSampler(0, 0);
    glBindVertexArray(0);
    glDisable(GL_SCISSOR_TEST);

    /* HUD on top of the composed frame, still bound to target_fbo. */
    {
        GLint vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        glViewport(0, 0, a->cfg.out_w, a->cfg.out_h);
        hud_draw(a);
        glViewport(vp[0], vp[1], vp[2], vp[3]);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (present && a->glx_win) glXSwapBuffers(a->dpy, a->glx_win);
}

void render_frame(app *a)
{
    render_internal(a, true);
}

bool render_dump(app *a, const char *path)
{
    render_internal(a, false);
    glFinish();

    int w = a->cfg.out_w, h = a->cfg.out_h;
    unsigned char *buf = malloc((size_t)w * h * 4);
    if (!buf) return false;

    glBindFramebuffer(GL_FRAMEBUFFER, a->fbo_final);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    FILE *f = fopen(path, "wb");
    if (!f) { free(buf); return false; }
    fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
    for (int y = h - 1; y >= 0; y--)
        fwrite(buf + (size_t)y * w * 4, 1, (size_t)w * 4, f);
    fclose(f);
    free(buf);
    return true;
}
