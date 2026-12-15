#define _GNU_SOURCE
#include "paidless.h"
#include <wayland-server.h>
#include <pixman.h>
#include <xkbcommon/xkbcommon.h>
#include <pthread.h>
#include <spawn.h>
#include <signal.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <X11/extensions/Xcomposite.h>

#include "xdg-shell-server-protocol.h"
#include "viewporter-server-protocol.h"
#include "linux-dmabuf-v1-server-protocol.h"

extern char **environ;

/* Minimal nested Wayland compositor + private rootful Xwayland.
   Xwayland renders the whole low-res X screen into one wl_shm surface; we
   composite that surface into a frame and publish it to the app, which
   upscales it onto the real output. Because the game's pixels never touch
   the outer display, our fullscreen overlay cannot be captured. */

typedef struct nested_host nested_host;
typedef struct n_surface n_surface;

enum { NEV_MOTION = 1, NEV_BUTTON, NEV_KEY };
typedef struct { int type, a, b, c, d; } n_event;

#define N_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define N_DRM_ARGB8888 N_FOURCC('A', 'R', '2', '4')
#define N_DRM_XRGB8888 N_FOURCC('X', 'R', '2', '4')

#define N_BUF_MAGIC 0x504c4442u

typedef struct {
    struct wl_resource *res;
    int fd;
    uint32_t offset, stride;
    uint64_t modifier;
    uint32_t format;
    int width, height;
    bool used;
} n_params;

typedef struct {
    uint32_t magic;
    int fd;
    uint32_t offset, stride;
    uint64_t modifier;
    uint32_t format;
    int width, height;
} n_buffer;

#define N_MAX_MODS 16
typedef struct {
    uint32_t fmt;
    int nmods;
    uint64_t mods[N_MAX_MODS];
} n_fmt_mods;

typedef struct {
    EGLDisplay dpy;
    EGLContext ctx;
    EGLSurface surf;
    EGLConfig cfg;
    PFNEGLCREATEIMAGEKHRPROC create_image;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_target;
    GLuint prog, vao, fbo, tex;
    GLint u_tex;
    int fbo_w, fbo_h;
    bool ready;
    bool gl_ready;
} n_egl;

struct frame_cb {
    struct wl_resource *res;
    struct wl_list link;
};

struct n_surface {
    nested_host *host;
    struct wl_resource *res;
    struct wl_list link;
    struct wl_list callbacks;
    struct wl_resource *pending_buffer;
    int pending_x, pending_y;
    bool pending_attach;
    struct wl_resource *xdg_surface;
    struct wl_resource *viewport;
    struct wl_resource *role;      /* xdg_toplevel or xdg_popup */
    n_surface *parent;             /* subsurface parent */
    int sub_x, sub_y;
    unsigned char *pix;            /* retained copy of the client buffer */
    int w, h, stride;
    uint32_t format;
    bool has_buf, mapped, configure_sent;
    bool is_cursor;
    int hotspot_x, hotspot_y;
};

struct nested_host {
    app *a;
    int out_w, out_h;              /* low-res source == Wayland output mode */

    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wl_event_source *stop_src;
    struct wl_event_source *frame_src;
    int stop_pipe[2];
    pthread_t thread;
    bool thread_started;
    char socket[64];

    struct wl_list surfaces;
    struct wl_resource *keyboard_res;
    struct wl_resource *pointer_res;
    struct wl_resource *touch_res;
    uint32_t serial;
    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;

    n_surface *cursor_surf;

    pthread_mutex_t lock;
    unsigned char *front;          /* bottom-up RGBA, for GL upload */
    int fw, fh;
    int tex_w, tex_h;
    bool have;
    uint32_t produced;
    uint32_t seen;

    pid_t xw_pid;
    pid_t game_pid;
    char display_name[16];
    bool logged_dmabuf;

    pthread_t xwm_thread;
    bool xwm_started;

    n_egl egl;
    n_fmt_mods fmts[8];
    int nfmt;

    /* Input is produced on the main thread and delivered on the Wayland
       thread through a small queue, so Wayland objects are never touched
       from two threads. */
    pthread_mutex_t qlock;
    n_event q[256];
    int qh, qt;
    int input_pipe[2];
    struct wl_event_source *input_src;
    struct wl_resource *focus_res;
    bool ptr_entered, kbd_entered;
    int ptr_sx, ptr_sy;
};

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static pixman_format_code_t shm_to_pixman(uint32_t fmt)
{
    switch (fmt) {
    case WL_SHM_FORMAT_ARGB8888: return PIXMAN_a8r8g8b8;
    case WL_SHM_FORMAT_XRGB8888: return PIXMAN_x8r8g8b8;
    case WL_SHM_FORMAT_ABGR8888: return PIXMAN_a8b8g8r8;
    case WL_SHM_FORMAT_XBGR8888: return PIXMAN_x8b8g8r8;
    default: return 0;
    }
}

static void frame_cb_destroy(struct wl_resource *res)
{
    struct frame_cb *cb = wl_resource_get_user_data(res);
    if (!cb) return;
    wl_list_remove(&cb->link);
    free(cb);
}

static void send_frame_callbacks(n_surface *s)
{
    struct frame_cb *cb, *tmp;
    uint32_t ms = now_ms();
    wl_list_for_each_safe(cb, tmp, &s->callbacks, link) {
        wl_callback_send_done(cb->res, ms);
        wl_resource_destroy(cb->res);
    }
}

/* Frame callbacks are fired from a vblank-style tick instead of inside
   surface_commit: Xwayland registers its frame callback after committing,
   so a commit-driven reply would never fire and Xwayland would throttle
   itself to ~1 damage post per second. */
static int frame_timer_cb(void *data)
{
    nested_host *h = data;
    n_surface *s;
    wl_list_for_each(s, &h->surfaces, link)
        send_frame_callbacks(s);
    wl_event_source_timer_update(h->frame_src, 16);
    return 0;
}

static n_surface *find_primary(nested_host *h)
{
    n_surface *best = NULL;
    unsigned best_area = 0;
    n_surface *s;
    wl_list_for_each(s, &h->surfaces, link) {
        if (!s->mapped || !s->has_buf || s->is_cursor) continue;
        unsigned area = (unsigned)s->w * (unsigned)s->h;
        if (area > best_area) { best_area = area; best = s; }
    }
    return best;
}

static void surface_pos(n_surface *s, int *px, int *py)
{
    if (s->parent) {
        int bx, by;
        surface_pos(s->parent, &bx, &by);
        *px = bx + s->sub_x;
        *py = by + s->sub_y;
    } else {
        *px = 0;
        *py = 0;
    }
}

static void publish(nested_host *h)
{
    n_surface *prim = find_primary(h);
    if (!prim || prim->w <= 0 || prim->h <= 0) return;
    int W = prim->w, H = prim->h;
    if (W > 8192 || H > 8192) return;

    unsigned char *comp = calloc((size_t)W * H, 4);
    if (!comp) return;
    pixman_image_t *dst = pixman_image_create_bits(PIXMAN_x8r8g8b8, W, H,
                                                   (uint32_t *)comp, W * 4);
    if (!dst) { free(comp); return; }

    n_surface *s;
    wl_list_for_each(s, &h->surfaces, link) {
        if (!s->mapped || !s->has_buf || !s->pix || s->is_cursor) continue;
        if (s->w <= 0 || s->h <= 0) continue;
        pixman_format_code_t pf = shm_to_pixman(s->format);
        if (!pf) continue;
        int dx, dy;
        surface_pos(s, &dx, &dy);
        pixman_image_t *src = pixman_image_create_bits(pf, s->w, s->h,
                                                       (uint32_t *)s->pix, s->stride);
        if (!src) continue;
        pixman_image_composite32(PIXMAN_OP_OVER, src, NULL, dst,
                                 0, 0, 0, 0, dx, dy, s->w, s->h);
        pixman_image_unref(src);
    }

    pthread_mutex_lock(&h->lock);
    if (h->fw != W || h->fh != H) {
        free(h->front);
        h->front = malloc((size_t)W * H * 4);
        h->fw = W;
        h->fh = H;
        h->have = false;
    }
    if (h->front) {
        /* comp is native XRGB (BGRA bytes) top-down; publish RGBA bottom-up. */
        size_t row = (size_t)W * 4;
        for (int y = 0; y < H; y++) {
            const uint32_t *src = (const uint32_t *)(comp + (size_t)(H - 1 - y) * row);
            unsigned char *d = h->front + (size_t)y * row;
            for (int x = 0; x < W; x++) {
                uint32_t p = src[x];
                d[0] = (unsigned char)((p >> 16) & 255);
                d[1] = (unsigned char)((p >> 8) & 255);
                d[2] = (unsigned char)(p & 255);
                d[3] = 255;
                d += 4;
            }
        }
        h->have = true;
        h->produced++;
    }
    pthread_mutex_unlock(&h->lock);

    pixman_image_unref(dst);
    free(comp);
}

/* --- EGL dmabuf import + readback ------------------------------------- */

static const char *n_vs_src =
    "#version 330 core\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "  uv = p;\n"
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *n_fs_src =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "out vec4 o;\n"
    "uniform sampler2D tex;\n"
    "void main() { o = texture(tex, vec2(uv.x, 1.0 - uv.y)); }\n";

static GLuint n_compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    if (!s) return 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "nested: egl shader compile failed: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static bool egl_init(n_egl *e, nested_host *h)
{
    memset(e, 0, sizeof *e);
    e->dpy = EGL_NO_DISPLAY;
    e->ctx = EGL_NO_CONTEXT;
    e->surf = EGL_NO_SURFACE;

    PFNEGLGETPLATFORMDISPLAYEXTPROC getplat =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
#ifdef EGL_PLATFORM_SURFACELESS_MESA
    if (getplat)
        e->dpy = getplat(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
#endif
    if (e->dpy == EGL_NO_DISPLAY)
        e->dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (e->dpy == EGL_NO_DISPLAY) {
        fprintf(stderr, "nested: egl: no display\n");
        return false;
    }
    EGLint maj = 0, min = 0;
    if (!eglInitialize(e->dpy, &maj, &min)) {
        fprintf(stderr, "nested: egl: initialize failed (0x%x)\n", eglGetError());
        e->dpy = EGL_NO_DISPLAY;
        return false;
    }
    const char *ext = eglQueryString(e->dpy, EGL_EXTENSIONS);
    if (!ext || !strstr(ext, "EGL_EXT_image_dma_buf_import")) {
        fprintf(stderr, "nested: egl: dmabuf import not supported\n");
        return false;
    }
    e->create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    e->destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
    e->image_target = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)
        eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (!e->create_image || !e->destroy_image || !e->image_target) {
        fprintf(stderr, "nested: egl: missing image entry points\n");
        return false;
    }
    if (!eglBindAPI(EGL_OPENGL_API)) {
        fprintf(stderr, "nested: egl: cannot bind OpenGL API\n");
        return false;
    }
    EGLint cfgattr[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_NONE
    };
    EGLint ncfg = 0;
    if (!eglChooseConfig(e->dpy, cfgattr, &e->cfg, 1, &ncfg) || ncfg < 1) {
        fprintf(stderr, "nested: egl: no config\n");
        return false;
    }
    EGLint ctxattr[] = {
        EGL_CONTEXT_MAJOR_VERSION, 3,
        EGL_CONTEXT_MINOR_VERSION, 3,
        EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
        EGL_NONE
    };
    e->ctx = eglCreateContext(e->dpy, e->cfg, EGL_NO_CONTEXT, ctxattr);
    if (e->ctx == EGL_NO_CONTEXT) {
        fprintf(stderr, "nested: egl: no context (0x%x)\n", eglGetError());
        return false;
    }
    EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    e->surf = eglCreatePbufferSurface(e->dpy, e->cfg, pb);
    if (e->surf == EGL_NO_SURFACE) {
        fprintf(stderr, "nested: egl: no pbuffer (0x%x)\n", eglGetError());
        return false;
    }
    PFNEGLQUERYDMABUFFORMATSEXTPROC qf =
        (PFNEGLQUERYDMABUFFORMATSEXTPROC)eglGetProcAddress("eglQueryDmaBufFormatsEXT");
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC qm =
        (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
    EGLint nf = 0;
    if (qf) qf(e->dpy, 0, NULL, &nf);
    EGLint allf[128];
    if (nf > 128) nf = 128;
    if (qf && nf > 0) qf(e->dpy, nf, allf, &nf);
    for (int i = 0; i < nf; i++) {
        if (allf[i] != N_DRM_ARGB8888 && allf[i] != N_DRM_XRGB8888) continue;
        if (h->nfmt >= 8) break;
        n_fmt_mods *fm = &h->fmts[h->nfmt];
        fm->fmt = (uint32_t)allf[i];
        fm->nmods = 0;
        EGLint nm = 0;
        if (qm) qm(e->dpy, allf[i], 0, NULL, NULL, &nm);
        if (qm && nm > 0) {
            int cap = nm > N_MAX_MODS ? N_MAX_MODS : nm;
            EGLuint64KHR mods[N_MAX_MODS];
            EGLBoolean external[N_MAX_MODS];
            EGLint got = cap;
            if (qm(e->dpy, allf[i], cap, mods, external, &got)) {
                for (EGLint k = 0; k < got; k++) {
                    if (external[k]) continue;
                    /* Linear only for now: Intel CCS modifiers are
                       multi-plane, and we import a single plane. */
                    if ((uint64_t)mods[k] != 0) continue;
                    fm->mods[fm->nmods++] = (uint64_t)mods[k];
                }
            }
        }
        if (fm->nmods == 0)
            fm->mods[fm->nmods++] = 0;
        h->nfmt++;
    }
    if (h->nfmt == 0) {
        for (uint32_t f = 0; f < 2; f++) {
            h->fmts[h->nfmt].fmt = f ? N_DRM_XRGB8888 : N_DRM_ARGB8888;
            h->fmts[h->nfmt].nmods = 1;
            h->fmts[h->nfmt].mods[0] = 0;
            h->nfmt++;
        }
    }
    e->ready = true;
    return true;
}

/* GL objects must be created on the compositor thread: the main thread
   already has a GLX context current, and a thread can only have one
   current context across GL and EGL. */
static bool egl_gl_setup(n_egl *e)
{
    printf("nested: EGL renderer %s\n", (const char *)glGetString(GL_RENDERER));
    GLuint vs = n_compile(GL_VERTEX_SHADER, n_vs_src);
    GLuint fs = n_compile(GL_FRAGMENT_SHADER, n_fs_src);
    if (!vs || !fs) return false;
    e->prog = glCreateProgram();
    glAttachShader(e->prog, vs);
    glAttachShader(e->prog, fs);
    glLinkProgram(e->prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(e->prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(e->prog, sizeof log, NULL, log);
        fprintf(stderr, "nested: egl program link failed: %s\n", log);
        return false;
    }
    e->u_tex = glGetUniformLocation(e->prog, "tex");
    glGenVertexArrays(1, &e->vao);
    glGenFramebuffers(1, &e->fbo);
    glGenTextures(1, &e->tex);
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "nested: egl GL setup failed\n");
        return false;
    }
    return true;
}

static void egl_gl_teardown(n_egl *e)
{
    if (!e->gl_ready) return;
    if (e->tex) glDeleteTextures(1, &e->tex);
    if (e->fbo) glDeleteFramebuffers(1, &e->fbo);
    if (e->vao) glDeleteVertexArrays(1, &e->vao);
    if (e->prog) glDeleteProgram(e->prog);
    e->tex = e->fbo = e->vao = e->prog = 0;
    e->fbo_w = e->fbo_h = 0;
    e->gl_ready = false;
}

static bool egl_activate(n_egl *e)
{
    if (!e->ready) return false;
    if (!eglMakeCurrent(e->dpy, e->surf, e->surf, e->ctx)) {
        fprintf(stderr, "nested: egl: make current on compositor thread failed (0x%x)\n",
                eglGetError());
        return false;
    }
    if (!e->gl_ready) {
        if (!egl_gl_setup(e)) return false;
        e->gl_ready = true;
    }
    return true;
}

static void egl_cleanup(n_egl *e)
{
    if (e->dpy == EGL_NO_DISPLAY) return;
    if (e->surf != EGL_NO_SURFACE) eglDestroySurface(e->dpy, e->surf);
    if (e->ctx != EGL_NO_CONTEXT) eglDestroyContext(e->dpy, e->ctx);
    eglTerminate(e->dpy);
    e->dpy = EGL_NO_DISPLAY;
    e->ctx = EGL_NO_CONTEXT;
    e->surf = EGL_NO_SURFACE;
    e->tex = e->fbo = e->vao = e->prog = 0;
    e->ready = false;
    e->gl_ready = false;
}

static bool egl_dmabuf_to_pix(n_egl *e, const n_buffer *b,
                              unsigned char **out, int *ow, int *oh,
                              int *ostride, uint32_t *ofmt)
{
    if (!e->ready || !e->gl_ready || !b || b->fd < 0) return false;
    if (b->format != N_DRM_ARGB8888 && b->format != N_DRM_XRGB8888) return false;
    int w = b->width, hh = b->height;
    if (w <= 0 || hh <= 0 || w > 8192 || hh > 8192) return false;
    if (b->stride < (uint32_t)w * 4) return false;
    static int dbg_n;
    bool dbg = getenv("PAIDLESS_DEBUG_DMABUF") && dbg_n < 60;
    if (dbg) {
        fprintf(stderr, "nested: dmabuf#%d fmt=0x%x mod=0x%llx off=%u stride=%u %dx%d fd=%d\n",
                dbg_n, b->format, (unsigned long long)b->modifier, b->offset,
                b->stride, w, hh, b->fd);
        dbg_n++;
    }

    EGLint attrs[32];
    int ai = 0;
    attrs[ai++] = EGL_WIDTH;
    attrs[ai++] = w;
    attrs[ai++] = EGL_HEIGHT;
    attrs[ai++] = hh;
    attrs[ai++] = EGL_LINUX_DRM_FOURCC_EXT;
    attrs[ai++] = (EGLint)b->format;
    attrs[ai++] = EGL_DMA_BUF_PLANE0_FD_EXT;
    attrs[ai++] = b->fd;
    attrs[ai++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;
    attrs[ai++] = (EGLint)b->offset;
    attrs[ai++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;
    attrs[ai++] = (EGLint)b->stride;
#ifdef EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT
    attrs[ai++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT;
    attrs[ai++] = (EGLint)(b->modifier & 0xffffffffu);
    attrs[ai++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT;
    attrs[ai++] = (EGLint)(b->modifier >> 32);
#endif
    attrs[ai++] = EGL_NONE;

    EGLImageKHR img = e->create_image(e->dpy, EGL_NO_CONTEXT,
                                      EGL_LINUX_DMA_BUF_EXT,
                                      (EGLClientBuffer)NULL, attrs);
    if (img == EGL_NO_IMAGE_KHR) {
        fprintf(stderr, "nested: egl: dmabuf import failed (0x%x)\n", eglGetError());
        return false;
    }
    GLuint itex = 0;
    glGenTextures(1, &itex);
    glBindTexture(GL_TEXTURE_2D, itex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    e->image_target(GL_TEXTURE_2D, img);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "nested: egl: image target failed (0x%x)\n", err);
        glDeleteTextures(1, &itex);
        e->destroy_image(e->dpy, img);
        return false;
    }

    if (e->fbo_w != w || e->fbo_h != hh) {
        glBindTexture(GL_TEXTURE_2D, e->tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, hh, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, e->tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "nested: egl: incomplete framebuffer\n");
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glDeleteTextures(1, &itex);
            e->destroy_image(e->dpy, img);
            return false;
        }
        e->fbo_w = w;
        e->fbo_h = hh;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
    glViewport(0, 0, w, hh);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glUseProgram(e->prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, itex);
    glUniform1i(e->u_tex, 0);
    glBindVertexArray(e->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "nested: egl: draw failed (0x%x)\n", err);
        glBindVertexArray(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteTextures(1, &itex);
        e->destroy_image(e->dpy, img);
        return false;
    }

    unsigned int *tmp = malloc((size_t)w * hh * 4);
    unsigned int *pix = malloc((size_t)w * hh * 4);
    if (!tmp || !pix) {
        free(tmp);
        free(pix);
        glBindVertexArray(0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteTextures(1, &itex);
        e->destroy_image(e->dpy, img);
        return false;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, hh, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    err = glGetError();
    if (dbg) {
        size_t nz = 0;
        unsigned char *tp = (unsigned char *)tmp;
        for (size_t i = 0; i < (size_t)w * hh * 4; i += 4)
            if (tp[i] || tp[i + 1] || tp[i + 2]) nz++;
        fprintf(stderr, "nested: dmabuf#%d readback nonblack=%zu/%d\n",
                dbg_n - 1, nz, w * hh);
    }
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDeleteTextures(1, &itex);
    e->destroy_image(e->dpy, img);
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "nested: egl: readback failed (0x%x)\n", err);
        free(tmp);
        free(pix);
        return false;
    }
    for (int y = 0; y < hh; y++) {
        const unsigned int *src = tmp + (size_t)(hh - 1 - y) * w;
        unsigned int *dst = pix + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            unsigned int p = src[x];
            dst[x] = ((p & 0xffu) << 16) | (p & 0xff00u) | ((p >> 16) & 0xffu) | 0xff000000u;
        }
    }
    free(tmp);

    *out = (unsigned char *)pix;
    *ow = w;
    *oh = hh;
    *ostride = w * 4;
    *ofmt = WL_SHM_FORMAT_XRGB8888;
    return true;
}

/* --- input forwarding ------------------------------------------------- */

static void send_kbd_mods(nested_host *h)
{
    if (!h->keyboard_res || !h->xkb_state) return;
    uint32_t dep = xkb_state_serialize_mods(h->xkb_state, XKB_STATE_MODS_DEPRESSED);
    uint32_t lat = xkb_state_serialize_mods(h->xkb_state, XKB_STATE_MODS_LATCHED);
    uint32_t lock = xkb_state_serialize_mods(h->xkb_state, XKB_STATE_MODS_LOCKED);
    uint32_t grp = xkb_state_serialize_layout(h->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
    wl_keyboard_send_modifiers(h->keyboard_res, ++h->serial, dep, lat, lock, grp);
}

static void keyboard_enter(nested_host *h)
{
    if (!h->keyboard_res || !h->focus_res || h->kbd_entered) return;
    struct wl_array keys;
    wl_array_init(&keys);
    wl_keyboard_send_enter(h->keyboard_res, ++h->serial, h->focus_res, &keys);
    wl_array_release(&keys);
    h->kbd_entered = true;
    send_kbd_mods(h);
}

static void pointer_enter(nested_host *h)
{
    if (!h->pointer_res || !h->focus_res || h->ptr_entered) return;
    wl_pointer_send_enter(h->pointer_res, ++h->serial, h->focus_res,
                          wl_fixed_from_int(h->ptr_sx),
                          wl_fixed_from_int(h->ptr_sy));
    if (wl_resource_get_version(h->pointer_res) >= 5)
        wl_pointer_send_frame(h->pointer_res);
    h->ptr_entered = true;
}

static void dispatch_input(nested_host *h, const n_event *ev)
{
    n_surface *prim = find_primary(h);
    struct wl_resource *focus = prim ? prim->res : NULL;

    if (focus != h->focus_res) {
        if (h->focus_res) {
            if (h->kbd_entered && h->keyboard_res)
                wl_keyboard_send_leave(h->keyboard_res, ++h->serial, h->focus_res);
            if (h->ptr_entered && h->pointer_res)
                wl_pointer_send_leave(h->pointer_res, ++h->serial, h->focus_res);
        }
        h->kbd_entered = false;
        h->ptr_entered = false;
        h->focus_res = focus;
    }

    switch (ev->type) {
    case NEV_MOTION:
        h->ptr_sx = ev->a;
        h->ptr_sy = ev->b;
        pointer_enter(h);
        if (h->pointer_res && h->focus_res) {
            wl_pointer_send_motion(h->pointer_res, now_ms(),
                                   wl_fixed_from_int(h->ptr_sx),
                                   wl_fixed_from_int(h->ptr_sy));
            if (wl_resource_get_version(h->pointer_res) >= 5)
                wl_pointer_send_frame(h->pointer_res);
        }
        break;
    case NEV_BUTTON: {
        unsigned b = (unsigned)ev->a;
        bool pressed = ev->b != 0;
        if (b >= 4 && b <= 7) {
            pointer_enter(h);
            if (!h->pointer_res || !h->focus_res) break;
            int axis = (b <= 5) ? WL_POINTER_AXIS_VERTICAL_SCROLL
                                : WL_POINTER_AXIS_HORIZONTAL_SCROLL;
            double v = (b == 4 || b == 6) ? -15.0 : 15.0;
            if (wl_resource_get_version(h->pointer_res) >= 5)
                wl_pointer_send_axis_source(h->pointer_res, WL_POINTER_AXIS_SOURCE_WHEEL);
            wl_pointer_send_axis(h->pointer_res, now_ms(), (uint32_t)axis,
                                 wl_fixed_from_double(v));
            if (wl_resource_get_version(h->pointer_res) >= 5)
                wl_pointer_send_frame(h->pointer_res);
            break;
        }
        pointer_enter(h);
        if (!h->pointer_res || !h->focus_res) break;
        uint32_t code = 0x110; /* BTN_LEFT */
        if (b == 2) code = 0x112;
        else if (b == 3) code = 0x111;
        else if (b == 8) code = 0x113;
        else if (b == 9) code = 0x114;
        wl_pointer_send_button(h->pointer_res, ++h->serial, now_ms(), code,
                               pressed ? WL_POINTER_BUTTON_STATE_PRESSED
                                       : WL_POINTER_BUTTON_STATE_RELEASED);
        if (wl_resource_get_version(h->pointer_res) >= 5)
            wl_pointer_send_frame(h->pointer_res);
        break;
    }
    case NEV_KEY: {
        unsigned xcode = (unsigned)ev->a;
        bool pressed = ev->b != 0;
        if (!h->keyboard_res || !h->focus_res) break;
        keyboard_enter(h);
        int code = (int)xcode - 8;
        if (code < 0) break;
        if (h->xkb_state)
            xkb_state_update_key(h->xkb_state, (xkb_keycode_t)code,
                                 pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
        wl_keyboard_send_key(h->keyboard_res, ++h->serial, now_ms(), (uint32_t)code,
                             pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
                                     : WL_KEYBOARD_KEY_STATE_RELEASED);
        send_kbd_mods(h);
        break;
    }
    default: break;
    }
}

static int input_cb(int fd, uint32_t mask, void *data)
{
    (void)mask;
    nested_host *h = data;
    char buf[64];
    while (read(fd, buf, sizeof buf) > 0) { }
    for (;;) {
        n_event ev;
        pthread_mutex_lock(&h->qlock);
        if (h->qh == h->qt) { pthread_mutex_unlock(&h->qlock); break; }
        ev = h->q[h->qh];
        h->qh = (h->qh + 1) % 256;
        pthread_mutex_unlock(&h->qlock);
        dispatch_input(h, &ev);
    }
    return 0;
}

static void queue_input(nested_host *h, int type, int a, int b, int c, int d)
{
    if (!h || h->input_pipe[1] < 0) return;
    pthread_mutex_lock(&h->qlock);
    int next = (h->qt + 1) % 256;
    if (next != h->qh) {
        h->q[h->qt].type = type;
        h->q[h->qt].a = a;
        h->q[h->qt].b = b;
        h->q[h->qt].c = c;
        h->q[h->qt].d = d;
        h->qt = next;
    }
    pthread_mutex_unlock(&h->qlock);
    ssize_t r = write(h->input_pipe[1], "i", 1);
    (void)r;
}

void nested_input_motion(app *a, int sx, int sy)
{
    queue_input(a->nested, NEV_MOTION, sx, sy, 0, 0);
}

void nested_input_button(app *a, unsigned int button, bool pressed)
{
    queue_input(a->nested, NEV_BUTTON, (int)button, pressed ? 1 : 0, 0, 0);
}

void nested_input_key(app *a, unsigned int xkeycode, bool pressed)
{
    queue_input(a->nested, NEV_KEY, (int)xkeycode, pressed ? 1 : 0, 0, 0);
}

/* --- wl_surface ------------------------------------------------------- */

static void surface_destroy_cb(struct wl_resource *res)
{
    n_surface *s = wl_resource_get_user_data(res);
    if (!s) return;
    struct frame_cb *cb, *tmp;
    wl_list_for_each_safe(cb, tmp, &s->callbacks, link)
        wl_resource_destroy(cb->res);
    if (s->host->cursor_surf == s) s->host->cursor_surf = NULL;
    if (s->host->focus_res == res) {
        s->host->focus_res = NULL;
        s->host->ptr_entered = false;
        s->host->kbd_entered = false;
    }
    if (s->viewport) wl_resource_destroy(s->viewport);
    wl_list_remove(&s->link);
    free(s->pix);
    free(s);
}

static void surface_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}

static void surface_attach(struct wl_client *c, struct wl_resource *res,
                           struct wl_resource *buffer, int32_t x, int32_t y)
{
    (void)c;
    n_surface *s = wl_resource_get_user_data(res);
    s->pending_buffer = buffer;
    s->pending_x = x;
    s->pending_y = y;
    s->pending_attach = true;
}

static void surface_damage(struct wl_client *c, struct wl_resource *res,
                           int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)c; (void)res; (void)x; (void)y; (void)w; (void)h;
}

static void surface_frame(struct wl_client *c, struct wl_resource *res,
                          uint32_t id)
{
    n_surface *s = wl_resource_get_user_data(res);
    struct wl_resource *cb = wl_resource_create(c, &wl_callback_interface,
                                                wl_resource_get_version(res), id);
    if (!cb) return;
    struct frame_cb *f = calloc(1, sizeof *f);
    if (!f) { wl_resource_destroy(cb); return; }
    f->res = cb;
    wl_resource_set_implementation(cb, NULL, f, frame_cb_destroy);
    wl_list_insert(s->callbacks.prev, &f->link);
}

static void surface_region_noop(struct wl_client *c, struct wl_resource *res,
                                struct wl_resource *region)
{
    (void)c; (void)res; (void)region;
}

static void surface_commit(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    n_surface *s = wl_resource_get_user_data(res);
    nested_host *h = s->host;

    if (s->xdg_surface && !s->configure_sent) {
        if (s->role) {
            struct wl_array states;
            wl_array_init(&states);
            if (wl_resource_get_version(s->xdg_surface) >= 1) {
                uint32_t *st = wl_array_add(&states, sizeof(uint32_t));
                if (st) *st = XDG_TOPLEVEL_STATE_FULLSCREEN;
                xdg_toplevel_send_configure(s->role, h->out_w, h->out_h, &states);
            }
            wl_array_release(&states);
        }
        xdg_surface_send_configure(s->xdg_surface, ++h->serial);
        s->configure_sent = true;
    }

    if (s->pending_attach) {
        struct wl_resource *buf = s->pending_buffer;
        s->pending_attach = false;
        s->pending_buffer = NULL;
        if (!buf) {
            s->mapped = false;
            s->has_buf = false;
            free(s->pix);
            s->pix = NULL;
        } else {
            struct wl_shm_buffer *shm = wl_shm_buffer_get(buf);
            if (shm) {
                int w = wl_shm_buffer_get_width(shm);
                int hh = wl_shm_buffer_get_height(shm);
                int stride = wl_shm_buffer_get_stride(shm);
                uint32_t fmt = wl_shm_buffer_get_format(shm);
                if (w > 0 && hh > 0 && stride >= w * 4 && shm_to_pixman(fmt)) {
                    unsigned char *pix = malloc((size_t)stride * hh);
                    if (pix) {
                        wl_shm_buffer_begin_access(shm);
                        const unsigned char *data = wl_shm_buffer_get_data(shm);
                        for (int y = 0; y < hh; y++)
                            memcpy(pix + (size_t)y * stride,
                                   data + (size_t)y * stride, stride);
                        wl_shm_buffer_end_access(shm);
                        free(s->pix);
                        s->pix = pix;
                        s->w = w; s->h = hh; s->stride = stride;
                        s->format = fmt;
                        s->has_buf = true;
                        s->mapped = true;
                    }
                }
                wl_buffer_send_release(buf);
            } else {
                n_buffer *db = wl_resource_get_user_data(buf);
                if (db && db->magic == N_BUF_MAGIC) {
                    unsigned char *pix = NULL;
                    int w = 0, hh = 0, stride = 0;
                    uint32_t fmt = 0;
                    if (egl_dmabuf_to_pix(&h->egl, db, &pix, &w, &hh, &stride, &fmt)) {
                        free(s->pix);
                        s->pix = pix;
                        s->w = w;
                        s->h = hh;
                        s->stride = stride;
                        s->format = fmt;
                        s->has_buf = true;
                        s->mapped = true;
                    } else if (!h->logged_dmabuf) {
                        fprintf(stderr, "nested: dmabuf frame import failed\n");
                        h->logged_dmabuf = true;
                    }
                    wl_buffer_send_release(buf);
                } else if (!h->logged_dmabuf) {
                    fprintf(stderr, "nested: unknown wl_buffer ignored\n");
                    h->logged_dmabuf = true;
                }
            }
        }
    }

    if (s->has_buf) publish(h);
}

static void surface_set_buffer_transform(struct wl_client *c, struct wl_resource *res, int32_t t)
{
    (void)c; (void)res; (void)t;
}

static void surface_set_buffer_scale(struct wl_client *c, struct wl_resource *res, int32_t sc)
{
    (void)c; (void)res; (void)sc;
}

static void surface_damage_buffer(struct wl_client *c, struct wl_resource *res,
                                  int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)c; (void)res; (void)x; (void)y; (void)w; (void)h;
}

static void surface_offset(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y)
{
    (void)c; (void)res; (void)x; (void)y;
}

static const struct wl_surface_interface surface_impl = {
    .destroy = surface_destroy,
    .attach = surface_attach,
    .damage = surface_damage,
    .frame = surface_frame,
    .set_opaque_region = surface_region_noop,
    .set_input_region = surface_region_noop,
    .commit = surface_commit,
    .set_buffer_transform = surface_set_buffer_transform,
    .set_buffer_scale = surface_set_buffer_scale,
    .damage_buffer = surface_damage_buffer,
    .offset = surface_offset,
};

static void region_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void region_add(struct wl_client *c, struct wl_resource *res,
                       int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)c; (void)res; (void)x; (void)y; (void)w; (void)h;
}
static void region_subtract(struct wl_client *c, struct wl_resource *res,
                            int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)c; (void)res; (void)x; (void)y; (void)w; (void)h;
}
static const struct wl_region_interface region_impl = {
    .destroy = region_destroy,
    .add = region_add,
    .subtract = region_subtract,
};

static void comp_create_surface(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    nested_host *h = wl_resource_get_user_data(res);
    int ver = wl_resource_get_version(res);
    struct wl_resource *sr = wl_resource_create(c, &wl_surface_interface, ver, id);
    if (!sr) { wl_client_post_no_memory(c); return; }
    n_surface *s = calloc(1, sizeof *s);
    if (!s) { wl_resource_destroy(sr); wl_client_post_no_memory(c); return; }
    s->host = h;
    s->res = sr;
    wl_list_init(&s->callbacks);
    wl_list_insert(h->surfaces.prev, &s->link);
    wl_resource_set_implementation(sr, &surface_impl, s, surface_destroy_cb);
}

static void comp_create_region(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    struct wl_resource *rr = wl_resource_create(c, &wl_region_interface,
                                                wl_resource_get_version(res), id);
    if (!rr) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(rr, &region_impl, NULL, NULL);
}

static const struct wl_compositor_interface compositor_impl = {
    .create_surface = comp_create_surface,
    .create_region = comp_create_region,
};

static void compositor_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    if (version > 4) version = 4;
    struct wl_resource *res = wl_resource_create(c, &wl_compositor_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &compositor_impl, data, NULL);
}

/* --- wl_subcompositor ------------------------------------------------- */

static void subsurface_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void subsurface_set_position(struct wl_client *c, struct wl_resource *res,
                                    int32_t x, int32_t y)
{
    (void)c;
    n_surface *s = wl_resource_get_user_data(res);
    s->sub_x = x;
    s->sub_y = y;
}
static void subsurface_place(struct wl_client *c, struct wl_resource *res,
                             struct wl_resource *sibling)
{
    (void)c; (void)res; (void)sibling;
}
static void subsurface_sync(struct wl_client *c, struct wl_resource *res)
{
    (void)c; (void)res;
}
static const struct wl_subsurface_interface subsurface_impl = {
    .destroy = subsurface_destroy,
    .set_position = subsurface_set_position,
    .place_above = subsurface_place,
    .place_below = subsurface_place,
    .set_sync = subsurface_sync,
    .set_desync = subsurface_sync,
};

static void subsurface_destroy_cb(struct wl_resource *res)
{
    n_surface *s = wl_resource_get_user_data(res);
    if (s) s->parent = NULL;
}

static void subcomp_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void subcomp_get_subsurface(struct wl_client *c, struct wl_resource *res,
                                   uint32_t id, struct wl_resource *surface,
                                   struct wl_resource *parent)
{
    n_surface *child = wl_resource_get_user_data(surface);
    n_surface *par = wl_resource_get_user_data(parent);
    if (!child || !par || child == par) {
        wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE,
                               "invalid subsurface");
        return;
    }
    struct wl_resource *sr = wl_resource_create(c, &wl_subsurface_interface,
                                                wl_resource_get_version(res), id);
    if (!sr) { wl_client_post_no_memory(c); return; }
    child->parent = par;
    wl_resource_set_implementation(sr, &subsurface_impl, child, subsurface_destroy_cb);
}
static const struct wl_subcompositor_interface subcomp_impl = {
    .destroy = subcomp_destroy,
    .get_subsurface = subcomp_get_subsurface,
};
static void subcomp_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    if (version > 1) version = 1;
    struct wl_resource *res = wl_resource_create(c, &wl_subcompositor_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &subcomp_impl, data, NULL);
}

/* --- wl_output -------------------------------------------------------- */

static void output_release(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct wl_output_interface output_impl = {
    .release = output_release,
};
static void output_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    nested_host *h = data;
    if (version > 4) version = 4;
    struct wl_resource *res = wl_resource_create(c, &wl_output_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &output_impl, h, NULL);
    wl_output_send_geometry(res, 0, 0, 340, 190, WL_OUTPUT_SUBPIXEL_UNKNOWN,
                            "Paidless", "Nested", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(res, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                        h->out_w, h->out_h, 60000);
    if (version >= 2) {
        wl_output_send_scale(res, 1);
        wl_output_send_done(res);
    }
}

/* --- wl_seat / pointer / keyboard ------------------------------------- */

static void pointer_set_cursor(struct wl_client *c, struct wl_resource *res,
                               uint32_t serial, struct wl_resource *surface,
                               int32_t hx, int32_t hy)
{
    (void)c; (void)serial;
    nested_host *h = wl_resource_get_user_data(res);
    if (!surface) {
        if (h->cursor_surf) h->cursor_surf->is_cursor = false;
        h->cursor_surf = NULL;
        return;
    }
    n_surface *s = wl_resource_get_user_data(surface);
    if (!s) return;
    if (h->cursor_surf && h->cursor_surf != s) h->cursor_surf->is_cursor = false;
    h->cursor_surf = s;
    s->is_cursor = true;
    s->hotspot_x = hx;
    s->hotspot_y = hy;
}
static void pointer_release(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct wl_pointer_interface pointer_impl = {
    .set_cursor = pointer_set_cursor,
    .release = pointer_release,
};
static void pointer_destroy_cb(struct wl_resource *res)
{
    nested_host *h = wl_resource_get_user_data(res);
    if (h && h->pointer_res == res) {
        h->pointer_res = NULL;
        h->ptr_entered = false;
    }
}

static void keyboard_release(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct wl_keyboard_interface keyboard_impl = {
    .release = keyboard_release,
};
static void keyboard_destroy_cb(struct wl_resource *res)
{
    nested_host *h = wl_resource_get_user_data(res);
    if (h && h->keyboard_res == res) {
        h->keyboard_res = NULL;
        h->kbd_entered = false;
    }
}

static void touch_release(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct wl_touch_interface touch_impl = {
    .release = touch_release,
};
static void touch_destroy_cb(struct wl_resource *res)
{
    nested_host *h = wl_resource_get_user_data(res);
    if (h && h->touch_res == res) h->touch_res = NULL;
}

static void send_keymap(nested_host *h, struct wl_resource *kbd)
{
    if (!h->xkb_keymap) return;
    char *str = xkb_keymap_get_as_string(h->xkb_keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!str) return;
    size_t len = strlen(str) + 1;
    int fd = memfd_create("paidless-keymap", MFD_CLOEXEC);
    if (fd >= 0) {
        if (ftruncate(fd, (off_t)len) == 0 && write(fd, str, len) == (ssize_t)len) {
            wl_keyboard_send_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)len);
        }
        close(fd);
    }
    free(str);
    wl_keyboard_send_modifiers(kbd, ++h->serial, 0, 0, 0, 0);
    if (wl_resource_get_version(kbd) >= 4)
        wl_keyboard_send_repeat_info(kbd, 25, 600);
}

static void seat_get_pointer(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    nested_host *h = wl_resource_get_user_data(res);
    int ver = wl_resource_get_version(res);
    if (ver > 5) ver = 5;
    struct wl_resource *pr = wl_resource_create(c, &wl_pointer_interface, ver, id);
    if (!pr) { wl_client_post_no_memory(c); return; }
    h->pointer_res = pr;
    wl_resource_set_implementation(pr, &pointer_impl, h, pointer_destroy_cb);
}
static void seat_get_keyboard(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    nested_host *h = wl_resource_get_user_data(res);
    int ver = wl_resource_get_version(res);
    if (ver > 5) ver = 5;
    struct wl_resource *kr = wl_resource_create(c, &wl_keyboard_interface, ver, id);
    if (!kr) { wl_client_post_no_memory(c); return; }
    h->keyboard_res = kr;
    wl_resource_set_implementation(kr, &keyboard_impl, h, keyboard_destroy_cb);
    send_keymap(h, kr);
}
static void seat_get_touch(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    nested_host *h = wl_resource_get_user_data(res);
    int ver = wl_resource_get_version(res);
    if (ver > 5) ver = 5;
    struct wl_resource *tr = wl_resource_create(c, &wl_touch_interface, ver, id);
    if (!tr) { wl_client_post_no_memory(c); return; }
    h->touch_res = tr;
    wl_resource_set_implementation(tr, &touch_impl, h, touch_destroy_cb);
}
static void seat_release(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct wl_seat_interface seat_impl = {
    .get_pointer = seat_get_pointer,
    .get_keyboard = seat_get_keyboard,
    .get_touch = seat_get_touch,
    .release = seat_release,
};
static void seat_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    nested_host *h = data;
    if (version > 5) version = 5;
    struct wl_resource *res = wl_resource_create(c, &wl_seat_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &seat_impl, h, NULL);
    wl_seat_send_capabilities(res, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    if (version >= 2) wl_seat_send_name(res, "seat0");
}

/* --- xdg-shell (enough for Xwayland's single rootful toplevel) -------- */

static void positioner_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
#define POSITIONER_STUB(name) \
static void positioner_##name(struct wl_client *c, struct wl_resource *res) \
{ (void)c; (void)res; }
#define POSITIONER_STUB1(name, t1) \
static void positioner_##name(struct wl_client *c, struct wl_resource *res, t1 a) \
{ (void)c; (void)res; (void)a; }
#define POSITIONER_STUB2(name, t1, t2) \
static void positioner_##name(struct wl_client *c, struct wl_resource *res, t1 a, t2 b) \
{ (void)c; (void)res; (void)a; (void)b; }
#define POSITIONER_STUB4(name, t1, t2, t3, t4) \
static void positioner_##name(struct wl_client *c, struct wl_resource *res, \
                              t1 a, t2 b, t3 d, t4 e) \
{ (void)c; (void)res; (void)a; (void)b; (void)d; (void)e; }
POSITIONER_STUB2(set_size, int32_t, int32_t)
POSITIONER_STUB4(set_anchor_rect, int32_t, int32_t, int32_t, int32_t)
POSITIONER_STUB1(set_anchor, uint32_t)
POSITIONER_STUB1(set_gravity, uint32_t)
POSITIONER_STUB1(set_constraint_adjustment, uint32_t)
POSITIONER_STUB2(set_offset, int32_t, int32_t)
POSITIONER_STUB(set_reactive)
POSITIONER_STUB2(set_parent_size, int32_t, int32_t)
POSITIONER_STUB1(set_parent_configure, uint32_t)

static const struct xdg_positioner_interface positioner_impl = {
    .destroy = positioner_destroy,
    .set_size = positioner_set_size,
    .set_anchor_rect = positioner_set_anchor_rect,
    .set_anchor = positioner_set_anchor,
    .set_gravity = positioner_set_gravity,
    .set_constraint_adjustment = positioner_set_constraint_adjustment,
    .set_offset = positioner_set_offset,
    .set_reactive = positioner_set_reactive,
    .set_parent_size = positioner_set_parent_size,
    .set_parent_configure = positioner_set_parent_configure,
};

static void toplevel_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->role == res) s->role = NULL;
    wl_resource_destroy(res);
}
static void toplevel_set_parent(struct wl_client *c, struct wl_resource *res, struct wl_resource *parent)
{ (void)c; (void)res; (void)parent; }
static void toplevel_set_title(struct wl_client *c, struct wl_resource *res, const char *title)
{ (void)c; (void)res; (void)title; }
static void toplevel_set_app_id(struct wl_client *c, struct wl_resource *res, const char *app_id)
{ (void)c; (void)res; (void)app_id; }
static void toplevel_show_window_menu(struct wl_client *c, struct wl_resource *res,
                                      struct wl_resource *seat, uint32_t serial,
                                      int32_t x, int32_t y)
{ (void)c; (void)res; (void)seat; (void)serial; (void)x; (void)y; }
static void toplevel_move(struct wl_client *c, struct wl_resource *res,
                          struct wl_resource *seat, uint32_t serial)
{ (void)c; (void)res; (void)seat; (void)serial; }
static void toplevel_resize(struct wl_client *c, struct wl_resource *res,
                            struct wl_resource *seat, uint32_t serial, uint32_t edges)
{ (void)c; (void)res; (void)seat; (void)serial; (void)edges; }
static void toplevel_set_max_size(struct wl_client *c, struct wl_resource *res, int32_t w, int32_t h)
{ (void)c; (void)res; (void)w; (void)h; }
static void toplevel_set_min_size(struct wl_client *c, struct wl_resource *res, int32_t w, int32_t h)
{ (void)c; (void)res; (void)w; (void)h; }
static void toplevel_set_fullscreen(struct wl_client *c, struct wl_resource *res,
                                    struct wl_resource *output)
{ (void)c; (void)res; (void)output; }
static void toplevel_set_maximized(struct wl_client *c, struct wl_resource *res)
{ (void)c; (void)res; }
static void toplevel_unset_maximized(struct wl_client *c, struct wl_resource *res)
{ (void)c; (void)res; }
static void toplevel_unset_fullscreen(struct wl_client *c, struct wl_resource *res)
{ (void)c; (void)res; }
static void toplevel_set_minimized(struct wl_client *c, struct wl_resource *res)
{ (void)c; (void)res; }

static const struct xdg_toplevel_interface toplevel_impl = {
    .destroy = toplevel_destroy,
    .set_parent = toplevel_set_parent,
    .set_title = toplevel_set_title,
    .set_app_id = toplevel_set_app_id,
    .show_window_menu = toplevel_show_window_menu,
    .move = toplevel_move,
    .resize = toplevel_resize,
    .set_max_size = toplevel_set_max_size,
    .set_min_size = toplevel_set_min_size,
    .set_maximized = toplevel_set_maximized,
    .unset_maximized = toplevel_unset_maximized,
    .set_fullscreen = toplevel_set_fullscreen,
    .unset_fullscreen = toplevel_unset_fullscreen,
    .set_minimized = toplevel_set_minimized,
};
static void toplevel_destroy_cb(struct wl_resource *res)
{
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->role == res) s->role = NULL;
}

static void popup_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->role == res) s->role = NULL;
    wl_resource_destroy(res);
}
static void popup_grab(struct wl_client *c, struct wl_resource *res,
                       struct wl_resource *seat, uint32_t serial)
{ (void)c; (void)res; (void)seat; (void)serial; }
static void popup_reposition(struct wl_client *c, struct wl_resource *res,
                             struct wl_resource *positioner, uint32_t token)
{ (void)c; (void)res; (void)positioner; (void)token; }
static const struct xdg_popup_interface popup_impl = {
    .destroy = popup_destroy,
    .grab = popup_grab,
    .reposition = popup_reposition,
};
static void popup_destroy_cb(struct wl_resource *res)
{
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->role == res) s->role = NULL;
}

static void xdg_surface_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->xdg_surface == res) s->xdg_surface = NULL;
    wl_resource_destroy(res);
}
static void xdg_surface_get_toplevel(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    n_surface *s = wl_resource_get_user_data(res);
    struct wl_resource *tr = wl_resource_create(c, &xdg_toplevel_interface,
                                                wl_resource_get_version(res), id);
    if (!tr) { wl_client_post_no_memory(c); return; }
    s->role = tr;
    wl_resource_set_implementation(tr, &toplevel_impl, s, toplevel_destroy_cb);
}
static void xdg_surface_get_popup(struct wl_client *c, struct wl_resource *res, uint32_t id,
                                  struct wl_resource *parent, struct wl_resource *positioner)
{
    (void)parent; (void)positioner;
    n_surface *s = wl_resource_get_user_data(res);
    struct wl_resource *pr = wl_resource_create(c, &xdg_popup_interface,
                                                wl_resource_get_version(res), id);
    if (!pr) { wl_client_post_no_memory(c); return; }
    s->role = pr;
    wl_resource_set_implementation(pr, &popup_impl, s, popup_destroy_cb);
}
static void xdg_surface_set_window_geometry(struct wl_client *c, struct wl_resource *res,
                                            int32_t x, int32_t y, int32_t w, int32_t h)
{ (void)c; (void)res; (void)x; (void)y; (void)w; (void)h; }
static void xdg_surface_ack_configure(struct wl_client *c, struct wl_resource *res, uint32_t serial)
{ (void)c; (void)res; (void)serial; }
static const struct xdg_surface_interface xdg_surface_impl = {
    .destroy = xdg_surface_destroy,
    .get_toplevel = xdg_surface_get_toplevel,
    .get_popup = xdg_surface_get_popup,
    .set_window_geometry = xdg_surface_set_window_geometry,
    .ack_configure = xdg_surface_ack_configure,
};
static void xdg_surface_destroy_cb(struct wl_resource *res)
{
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->xdg_surface == res) s->xdg_surface = NULL;
}

static void wm_base_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void wm_base_create_positioner(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    struct wl_resource *pr = wl_resource_create(c, &xdg_positioner_interface,
                                                wl_resource_get_version(res), id);
    if (!pr) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(pr, &positioner_impl, NULL, NULL);
}
static void wm_base_get_xdg_surface(struct wl_client *c, struct wl_resource *res,
                                    uint32_t id, struct wl_resource *surface)
{
    n_surface *s = wl_resource_get_user_data(surface);
    struct wl_resource *xr = wl_resource_create(c, &xdg_surface_interface,
                                                wl_resource_get_version(res), id);
    if (!xr) { wl_client_post_no_memory(c); return; }
    if (!s) { wl_resource_destroy(xr); return; }
    s->xdg_surface = xr;
    s->configure_sent = false;
    wl_resource_set_implementation(xr, &xdg_surface_impl, s, xdg_surface_destroy_cb);
}
static void wm_base_pong(struct wl_client *c, struct wl_resource *res, uint32_t serial)
{ (void)c; (void)res; (void)serial; }
static const struct xdg_wm_base_interface wm_base_impl = {
    .destroy = wm_base_destroy,
    .create_positioner = wm_base_create_positioner,
    .get_xdg_surface = wm_base_get_xdg_surface,
    .pong = wm_base_pong,
};
static void wm_base_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    (void)data;
    if (version > 1) version = 1;
    struct wl_resource *res = wl_resource_create(c, &xdg_wm_base_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &wm_base_impl, NULL, NULL);
}

/* --- data device stubs (clipboard/dnd; Xwayland binds these) ---------- */

static void dsource_offer(struct wl_client *c, struct wl_resource *res, const char *mime)
{ (void)c; (void)res; (void)mime; }
static void dsource_destroy(struct wl_client *c, struct wl_resource *res)
{ (void)c; wl_resource_destroy(res); }
static void dsource_set_actions(struct wl_client *c, struct wl_resource *res, uint32_t actions)
{ (void)c; (void)res; (void)actions; }
static const struct wl_data_source_interface dsource_impl = {
    .offer = dsource_offer,
    .destroy = dsource_destroy,
    .set_actions = dsource_set_actions,
};
static void ddev_start_drag(struct wl_client *c, struct wl_resource *res,
                            struct wl_resource *source, struct wl_resource *origin,
                            struct wl_resource *icon, uint32_t serial)
{ (void)c; (void)res; (void)source; (void)origin; (void)icon; (void)serial; }
static void ddev_set_selection(struct wl_client *c, struct wl_resource *res,
                               struct wl_resource *source, uint32_t serial)
{ (void)c; (void)res; (void)source; (void)serial; }
static void ddev_release(struct wl_client *c, struct wl_resource *res)
{ (void)c; wl_resource_destroy(res); }
static const struct wl_data_device_interface ddev_impl = {
    .start_drag = ddev_start_drag,
    .set_selection = ddev_set_selection,
    .release = ddev_release,
};
static void ddm_create_source(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    struct wl_resource *sr = wl_resource_create(c, &wl_data_source_interface,
                                                wl_resource_get_version(res), id);
    if (!sr) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(sr, &dsource_impl, NULL, NULL);
}
static void ddm_get_device(struct wl_client *c, struct wl_resource *res, uint32_t id,
                           struct wl_resource *seat)
{
    (void)seat;
    struct wl_resource *dr = wl_resource_create(c, &wl_data_device_interface,
                                                wl_resource_get_version(res), id);
    if (!dr) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(dr, &ddev_impl, NULL, NULL);
}
static const struct wl_data_device_manager_interface ddm_impl = {
    .create_data_source = ddm_create_source,
    .get_data_device = ddm_get_device,
};
static void ddm_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    (void)data;
    if (version > 1) version = 1;
    struct wl_resource *res = wl_resource_create(c, &wl_data_device_manager_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &ddm_impl, NULL, NULL);
}

/* --- wp_viewporter ---------------------------------------------------- */

static void viewport_destroy_cb(struct wl_resource *res)
{
    n_surface *s = wl_resource_get_user_data(res);
    if (s && s->viewport == res) s->viewport = NULL;
}
static void viewport_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void viewport_set_source(struct wl_client *c, struct wl_resource *res,
                                wl_fixed_t x, wl_fixed_t y,
                                wl_fixed_t w, wl_fixed_t h)
{
    (void)c; (void)res; (void)x; (void)y; (void)w; (void)h;
}
static void viewport_set_destination(struct wl_client *c, struct wl_resource *res,
                                     int32_t w, int32_t h)
{
    (void)c; (void)res; (void)w; (void)h;
}
static const struct wp_viewport_interface viewport_impl = {
    .destroy = viewport_destroy,
    .set_source = viewport_set_source,
    .set_destination = viewport_set_destination,
};
static void viewporter_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void viewporter_get_viewport(struct wl_client *c, struct wl_resource *res,
                                    uint32_t id, struct wl_resource *surface)
{
    n_surface *s = wl_resource_get_user_data(surface);
    if (!s) {
        wl_resource_post_error(res, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS,
                               "invalid surface");
        return;
    }
    if (s->viewport) {
        wl_resource_post_error(res, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS,
                               "surface already has a viewport");
        return;
    }
    struct wl_resource *vr = wl_resource_create(c, &wp_viewport_interface,
                                                wl_resource_get_version(res), id);
    if (!vr) { wl_client_post_no_memory(c); return; }
    s->viewport = vr;
    wl_resource_set_implementation(vr, &viewport_impl, s, viewport_destroy_cb);
}
static const struct wp_viewporter_interface viewporter_impl = {
    .destroy = viewporter_destroy,
    .get_viewport = viewporter_get_viewport,
};
static void viewporter_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    (void)data;
    if (version > 1) version = 1;
    struct wl_resource *res = wl_resource_create(c, &wp_viewporter_interface, version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &viewporter_impl, NULL, NULL);
}

/* --- zwp_linux_dmabuf_v1 ---------------------------------------------- */

static void n_buffer_destroy_cb(struct wl_resource *res)
{
    n_buffer *b = wl_resource_get_user_data(res);
    if (!b) return;
    if (b->fd >= 0) close(b->fd);
    free(b);
}
static void n_buffer_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct wl_buffer_interface n_buffer_impl = {
    .destroy = n_buffer_destroy,
};

static void params_destroy_cb(struct wl_resource *res)
{
    n_params *p = wl_resource_get_user_data(res);
    if (!p) return;
    if (p->fd >= 0) close(p->fd);
    free(p);
}
static void params_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void params_add(struct wl_client *c, struct wl_resource *res,
                       int32_t fd, uint32_t plane, uint32_t offset,
                       uint32_t stride, uint32_t mod_hi, uint32_t mod_lo)
{
    (void)c;
    n_params *p = wl_resource_get_user_data(res);
    if (!p) { close(fd); return; }
    if (p->used) {
        close(fd);
        wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                               "params already used");
        return;
    }
    if (plane != 0) {
        close(fd);
        wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX,
                               "plane index %u not supported", plane);
        return;
    }
    if (p->fd >= 0) {
        close(fd);
        wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET,
                               "plane 0 already set");
        return;
    }
    p->fd = fd;
    p->offset = offset;
    p->stride = stride;
    p->modifier = ((uint64_t)mod_hi << 32) | mod_lo;
}

static n_buffer *params_take(n_params *p, int32_t width, int32_t height, uint32_t format)
{
    if (p->used) return NULL;
    p->used = true;
    if (p->fd < 0) return NULL;
    if (width <= 0 || height <= 0) return NULL;
    if (width > 8192 || height > 8192) return NULL;
    if (format != N_DRM_ARGB8888 && format != N_DRM_XRGB8888) return NULL;
    if (p->stride < (uint32_t)width * 4) return NULL;
    n_buffer *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->magic = N_BUF_MAGIC;
    b->fd = p->fd;
    p->fd = -1;
    b->offset = p->offset;
    b->stride = p->stride;
    b->modifier = p->modifier;
    b->format = format;
    b->width = width;
    b->height = height;
    return b;
}

static void params_create(struct wl_client *c, struct wl_resource *res,
                          int32_t width, int32_t height, uint32_t format, uint32_t flags)
{
    (void)flags;
    n_params *p = wl_resource_get_user_data(res);
    if (!p) return;
    if (p->used) {
        wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                               "params already used");
        return;
    }
    n_buffer *b = params_take(p, width, height, format);
    if (!b) {
        zwp_linux_buffer_params_v1_send_failed(res);
        return;
    }
    struct wl_resource *br = wl_resource_create(c, &wl_buffer_interface, 1, 0);
    if (!br) {
        if (b->fd >= 0) close(b->fd);
        free(b);
        wl_client_post_no_memory(c);
        zwp_linux_buffer_params_v1_send_failed(res);
        return;
    }
    wl_resource_set_implementation(br, &n_buffer_impl, b, n_buffer_destroy_cb);
    zwp_linux_buffer_params_v1_send_created(res, br);
}

static void params_create_immed(struct wl_client *c, struct wl_resource *res,
                                uint32_t buffer_id, int32_t width, int32_t height,
                                uint32_t format, uint32_t flags)
{
    (void)flags;
    n_params *p = wl_resource_get_user_data(res);
    if (!p) return;
    if (p->used) {
        wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                               "params already used");
        return;
    }
    n_buffer *b = params_take(p, width, height, format);
    if (!b) {
        wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER,
                               "unsupported dmabuf parameters");
        return;
    }
    struct wl_resource *br = wl_resource_create(c, &wl_buffer_interface, 1, buffer_id);
    if (!br) {
        if (b->fd >= 0) close(b->fd);
        free(b);
        wl_client_post_no_memory(c);
        return;
    }
    wl_resource_set_implementation(br, &n_buffer_impl, b, n_buffer_destroy_cb);
}

static const struct zwp_linux_buffer_params_v1_interface params_impl = {
    .destroy = params_destroy,
    .add = params_add,
    .create = params_create,
    .create_immed = params_create_immed,
};

static void feedback_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static const struct zwp_linux_dmabuf_feedback_v1_interface feedback_impl = {
    .destroy = feedback_destroy,
};

static void send_feedback(struct wl_client *c, struct wl_resource *res, nested_host *h)
{
    (void)c;
    int npairs = 0;
    for (int i = 0; i < h->nfmt; i++)
        npairs += h->fmts[i].nmods;
    if (npairs <= 0) npairs = 1;
    struct n_fmt_entry { uint32_t fmt; uint32_t pad; uint64_t mod; } __attribute__((packed));
    size_t size = (size_t)npairs * sizeof(struct n_fmt_entry);
    int fd = memfd_create("paidless-dmabuf-table", MFD_CLOEXEC);
    if (fd < 0) return;
    if (ftruncate(fd, (off_t)size) != 0) { close(fd); return; }
    struct n_fmt_entry *tab = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (tab == MAP_FAILED) { close(fd); return; }
    int idx = 0;
    for (int i = 0; i < h->nfmt; i++) {
        for (int k = 0; k < h->fmts[i].nmods; k++) {
            tab[idx].fmt = h->fmts[i].fmt;
            tab[idx].pad = 0;
            tab[idx].mod = h->fmts[i].mods[k];
            idx++;
        }
    }
    if (idx == 0) {
        tab[0].fmt = N_DRM_ARGB8888;
        tab[0].pad = 0;
        tab[0].mod = 0;
        idx = 1;
    }
    munmap(tab, size);
    size = (size_t)idx * sizeof(struct n_fmt_entry);
    lseek(fd, 0, SEEK_SET);
    zwp_linux_dmabuf_feedback_v1_send_format_table(res, fd, (uint32_t)size);

    dev_t dev = 0;
    struct stat st;
    const char *nodes[] = { "/dev/dri/card1", "/dev/dri/card0", "/dev/dri/renderD128" };
    for (size_t i = 0; i < sizeof nodes / sizeof nodes[0]; i++) {
        if (stat(nodes[i], &st) == 0) { dev = st.st_rdev; break; }
    }
    struct wl_array devarr;
    wl_array_init(&devarr);
    void *dp = wl_array_add(&devarr, sizeof(dev));
    if (dp) memcpy(dp, &dev, sizeof dev);
    zwp_linux_dmabuf_feedback_v1_send_main_device(res, &devarr);
    zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(res, &devarr);
    struct wl_array indices;
    wl_array_init(&indices);
    for (int i = 0; i < idx; i++) {
        uint16_t *p = wl_array_add(&indices, sizeof(uint16_t));
        if (p) *p = (uint16_t)i;
    }
    zwp_linux_dmabuf_feedback_v1_send_tranche_formats(res, &indices);
    zwp_linux_dmabuf_feedback_v1_send_tranche_flags(res, 0);
    zwp_linux_dmabuf_feedback_v1_send_tranche_done(res);
    zwp_linux_dmabuf_feedback_v1_send_done(res);
    wl_array_release(&indices);
    wl_array_release(&devarr);
    close(fd);
}

static void dmabuf_get_default_feedback(struct wl_client *c, struct wl_resource *res,
                                        uint32_t id)
{
    nested_host *h = wl_resource_get_user_data(res);
    struct wl_resource *fr = wl_resource_create(c, &zwp_linux_dmabuf_feedback_v1_interface,
                                                wl_resource_get_version(res), id);
    if (!fr) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(fr, &feedback_impl, h, NULL);
    send_feedback(c, fr, h);
}
static void dmabuf_get_surface_feedback(struct wl_client *c, struct wl_resource *res,
                                        uint32_t id, struct wl_resource *surface)
{
    (void)surface;
    dmabuf_get_default_feedback(c, res, id);
}

static void dmabuf_destroy(struct wl_client *c, struct wl_resource *res)
{
    (void)c;
    wl_resource_destroy(res);
}
static void dmabuf_create_params(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
    nested_host *h = wl_resource_get_user_data(res);
    struct wl_resource *pr = wl_resource_create(c, &zwp_linux_buffer_params_v1_interface,
                                                wl_resource_get_version(res), id);
    if (!pr) { wl_client_post_no_memory(c); return; }
    n_params *p = calloc(1, sizeof *p);
    if (!p) {
        wl_resource_destroy(pr);
        wl_client_post_no_memory(c);
        return;
    }
    p->res = pr;
    p->fd = -1;
    (void)h;
    wl_resource_set_implementation(pr, &params_impl, p, params_destroy_cb);
}
static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl = {
    .destroy = dmabuf_destroy,
    .create_params = dmabuf_create_params,
    .get_default_feedback = dmabuf_get_default_feedback,
    .get_surface_feedback = dmabuf_get_surface_feedback,
};
static void dmabuf_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
    nested_host *h = data;
    if (version > 4) version = 4;
    struct wl_resource *res = wl_resource_create(c, &zwp_linux_dmabuf_v1_interface,
                                                 version, id);
    if (!res) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(res, &dmabuf_impl, h, NULL);
    for (int i = 0; i < h->nfmt; i++) {
        const n_fmt_mods *fm = &h->fmts[i];
        if (version < 4)
            zwp_linux_dmabuf_v1_send_format(res, fm->fmt);
        if (version >= 3) {
            for (int k = 0; k < fm->nmods; k++)
                zwp_linux_dmabuf_v1_send_modifier(res, fm->fmt,
                                                  (uint32_t)(fm->mods[k] >> 32),
                                                  (uint32_t)(fm->mods[k] & 0xffffffffu));
        }
    }
}

/* --- host lifecycle --------------------------------------------------- */

static int stop_cb(int fd, uint32_t mask, void *data)
{
    (void)mask;
    char b[16];
    if (read(fd, b, sizeof b) <= 0) { /* spurious */ }
    nested_host *h = data;
    wl_display_terminate(h->display);
    return 0;
}

static void *wayland_thread(void *ud)
{
    nested_host *h = ud;
    if (h->egl.ready) egl_activate(&h->egl);
    wl_display_run(h->display);
    if (h->egl.ready) {
        egl_gl_teardown(&h->egl);
        eglMakeCurrent(h->egl.dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    return NULL;
}

static void kill_child(pid_t *pid)
{
    if (*pid <= 0) return;
    kill(*pid, SIGTERM);
    for (int i = 0; i < 100; i++) {
        int st;
        pid_t r = waitpid(*pid, &st, WNOHANG);
        if (r == *pid) { *pid = -1; return; }
        if (r < 0 && errno == ECHILD) { *pid = -1; return; }
        usleep(5000);
    }
    kill(*pid, SIGKILL);
    waitpid(*pid, NULL, 0);
    *pid = -1;
}

static pid_t spawn_sh(const char *cmd, int extra_fd_to_4, int *out_fd)
{
    int pfd[2] = { -1, -1 };
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (extra_fd_to_4) {
        if (pipe(pfd) != 0) {
            posix_spawn_file_actions_destroy(&fa);
            return -1;
        }
        fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
        fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_adddup2(&fa, pfd[1], 4);
        posix_spawn_file_actions_addclose(&fa, pfd[1]);
        if (out_fd) *out_fd = pfd[0]; else close(pfd[0]);
    }
    char *argv[] = { "sh", "-c", (char *)cmd, NULL };
    pid_t pid = -1;
    int rc = posix_spawnp(&pid, "sh", &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (extra_fd_to_4) {
        close(pfd[1]);
        if (out_fd && rc != 0) { close(pfd[0]); *out_fd = -1; }
    }
    return rc == 0 ? pid : -1;
}

/* --- minimal X window manager for rootless Xwayland --------------------
   Xwayland rootless only creates a Wayland surface (and thus a capturable
   window) for X toplevels that were manually composite-redirected, which
   is normally the window manager's job. We select SubstructureRedirect on
   the root and redirect+map every MapRequest; Xwayland then gives each
   client window its own wl_surface/xdg_toplevel that our compositor
   composites and captures. */

static __thread int tls_is_xwm;

static int xwm_io_error(Display *d)
{
    (void)d;
    if (tls_is_xwm) pthread_exit(NULL);
    return 0;
}

static int xwm_x_error(Display *d, XErrorEvent *e)
{
    (void)d;
    (void)e;
    return 0;
}

static void *xwm_thread(void *ud)
{
    nested_host *h = ud;
    tls_is_xwm = 1;
    XSetErrorHandler(xwm_x_error);
    XSetIOErrorHandler(xwm_io_error);
    Display *d = XOpenDisplay(h->display_name);
    if (!d) {
        fprintf(stderr, "nested: xwm: cannot open display %s\n", h->display_name);
        return NULL;
    }
    Window root = DefaultRootWindow(d);
    XSelectInput(d, root, SubstructureRedirectMask | SubstructureNotifyMask);
    XSync(d, False);
    for (;;) {
        XEvent ev;
        XNextEvent(d, &ev);
        switch (ev.type) {
        case MapRequest:
            XCompositeRedirectWindow(d, ev.xmaprequest.window, CompositeRedirectManual);
            XMapWindow(d, ev.xmaprequest.window);
            break;
        case ConfigureRequest: {
            XConfigureRequestEvent *r = &ev.xconfigurerequest;
            XWindowChanges wc;
            unsigned mask = 0;
            if (r->value_mask & CWX) { wc.x = r->x; mask |= CWX; }
            if (r->value_mask & CWY) { wc.y = r->y; mask |= CWY; }
            if (r->value_mask & CWWidth) { wc.width = r->width; mask |= CWWidth; }
            if (r->value_mask & CWHeight) { wc.height = r->height; mask |= CWHeight; }
            if (r->value_mask & CWBorderWidth) { wc.border_width = r->border_width; mask |= CWBorderWidth; }
            if (r->value_mask & CWSibling) { wc.sibling = r->above; mask |= CWSibling; }
            wc.stack_mode = r->detail;
            mask |= CWStackMode;
            XConfigureWindow(d, r->window, mask, &wc);
            break;
        }
        case CirculateRequest:
            XCirculateSubwindows(d, root, ev.xcirculaterequest.place);
            break;
        default:
            break;
        }
    }
    return NULL;
}

static bool start_xwayland(nested_host *h, const char *cmd)
{
    /* Rootless is required: Xwayland only initializes its Present
       integration (GLX flips for direct-rendered clients) when running
       rootless. Our xdg-shell implementation acts as the window manager. */
    const char *flags = getenv("PAIDLESS_XW_FLAGS");
    if (!flags || !*flags)
        flags = h->egl.ready ? "-rootless" : "-rootless -shm";
    char line[1536];
    snprintf(line, sizeof line,
             "exec env -u DISPLAY WAYLAND_DISPLAY=%s Xwayland -displayfd 4 "
             "-noreset -ac -nolisten tcp %s",
             h->socket, flags);
    int rfd = -1;
    h->xw_pid = spawn_sh(line, 1, &rfd);
    if (h->xw_pid <= 0 || rfd < 0) {
        fprintf(stderr, "nested: cannot spawn Xwayland\n");
        return false;
    }
    struct pollfd pf = { .fd = rfd, .events = POLLIN };
    int pr = poll(&pf, 1, 15000);
    char buf[32];
    ssize_t n = pr > 0 ? read(rfd, buf, sizeof buf - 1) : -1;
    close(rfd);
    if (n <= 0) {
        fprintf(stderr, "nested: Xwayland did not report a display\n");
        return false;
    }
    buf[n] = 0;
    int num = atoi(buf);
    if (num <= 0) {
        fprintf(stderr, "nested: bad Xwayland display '%s'\n", buf);
        return false;
    }
    snprintf(h->display_name, sizeof h->display_name, ":%d", num);
    const char *xrd = getenv("XDG_RUNTIME_DIR");
    if (xrd && *xrd) {
        char ppath[300];
        snprintf(ppath, sizeof ppath, "%s/paidless-display", xrd);
        FILE *pf = fopen(ppath, "w");
        if (pf) {
            fprintf(pf, "%s\n", h->display_name);
            fclose(pf);
        }
    }
    printf("nested: Wayland socket %s, Xwayland DISPLAY=%s, source %dx%d\n",
           h->socket, h->display_name, h->out_w, h->out_h);

    if (cmd && *cmd) {
        char gline[2048];
        snprintf(gline, sizeof gline,
                 "exec env -u WAYLAND_DISPLAY -u XDG_SESSION_TYPE DISPLAY=%s %s",
                 h->display_name, cmd);
        h->game_pid = spawn_sh(gline, 0, NULL);
        if (h->game_pid <= 0)
            fprintf(stderr, "nested: cannot spawn game command\n");
        else
            printf("nested: game pid %d: %s\n", (int)h->game_pid, cmd);
    } else {
        printf("nested: run your game with DISPLAY=%s (WAYLAND_DISPLAY unset)\n",
               h->display_name);
    }
    if (pthread_create(&h->xwm_thread, NULL, xwm_thread, h) != 0)
        fprintf(stderr, "nested: cannot start window manager thread\n");
    else
        h->xwm_started = true;
    return true;
}

bool nested_attach(app *a, int src_w, int src_h, const char *cmd)
{
    if (src_w <= 0 || src_h <= 0) { src_w = 1280; src_h = 720; }
    nested_host *h = calloc(1, sizeof *h);
    if (!h) return false;
    h->a = a;
    h->out_w = src_w;
    h->out_h = src_h;
    h->xw_pid = -1;
    h->game_pid = -1;
    pthread_mutex_init(&h->lock, NULL);
    pthread_mutex_init(&h->qlock, NULL);
    wl_list_init(&h->surfaces);
    h->stop_pipe[0] = h->stop_pipe[1] = -1;
    h->input_pipe[0] = h->input_pipe[1] = -1;

    const char *xrd = getenv("XDG_RUNTIME_DIR");
    if (!xrd || !*xrd) {
        fprintf(stderr, "nested: XDG_RUNTIME_DIR is not set\n");
        free(h);
        return false;
    }

    h->display = wl_display_create();
    if (!h->display) {
        fprintf(stderr, "nested: wl_display_create failed\n");
        free(h);
        return false;
    }
    wl_display_init_shm(h->display);
    h->serial = 1;
    wl_global_create(h->display, &wl_compositor_interface, 4, h, compositor_bind);
    wl_global_create(h->display, &wl_subcompositor_interface, 1, h, subcomp_bind);
    wl_global_create(h->display, &wl_output_interface, 4, h, output_bind);
    wl_global_create(h->display, &wl_seat_interface, 5, h, seat_bind);
    wl_global_create(h->display, &xdg_wm_base_interface, 1, h, wm_base_bind);
    wl_global_create(h->display, &wl_data_device_manager_interface, 1, h, ddm_bind);
    if (!egl_init(&h->egl, h))
        fprintf(stderr, "nested: EGL/dmabuf unavailable; using SHM only\n");
    wl_global_create(h->display, &wp_viewporter_interface, 1, h, viewporter_bind);
    if (h->egl.ready)
        wl_global_create(h->display, &zwp_linux_dmabuf_v1_interface, 4, h, dmabuf_bind);

    h->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (h->xkb_ctx) {
        h->xkb_keymap = xkb_keymap_new_from_names(h->xkb_ctx, NULL, 0);
        if (h->xkb_keymap)
            h->xkb_state = xkb_state_new(h->xkb_keymap);
    }

    const char *sock = wl_display_add_socket_auto(h->display);
    if (!sock) {
        fprintf(stderr, "nested: wl_display_add_socket_auto failed\n");
        wl_display_destroy(h->display);
        free(h);
        return false;
    }
    snprintf(h->socket, sizeof h->socket, "%s", sock);

    h->loop = wl_display_get_event_loop(h->display);
    if (pipe2(h->stop_pipe, O_NONBLOCK | O_CLOEXEC) == 0) {
        h->stop_src = wl_event_loop_add_fd(h->loop, h->stop_pipe[0],
                                           WL_EVENT_READABLE, stop_cb, h);
    }
    h->frame_src = wl_event_loop_add_timer(h->loop, frame_timer_cb, h);
    if (h->frame_src)
        wl_event_source_timer_update(h->frame_src, 16);
    if (pipe2(h->input_pipe, O_NONBLOCK | O_CLOEXEC) == 0) {
        h->input_src = wl_event_loop_add_fd(h->loop, h->input_pipe[0],
                                            WL_EVENT_READABLE, input_cb, h);
    }

    if (pthread_create(&h->thread, NULL, wayland_thread, h) != 0) {
        fprintf(stderr, "nested: cannot start Wayland thread\n");
        wl_display_destroy(h->display);
        free(h);
        return false;
    }
    h->thread_started = true;

    a->nested = h;
    a->cap_w = src_w;
    a->cap_h = src_h;
    if (!start_xwayland(h, cmd)) {
        nested_stop(a);
        return false;
    }
    return true;
}

bool nested_poll(app *a)
{
    nested_host *h = a->nested;
    if (!h) return false;
    pthread_mutex_lock(&h->lock);
    int w = h->fw, hh = h->fh;
    bool fresh = h->have && h->produced != h->seen;
    if (fresh) h->seen = h->produced;
    pthread_mutex_unlock(&h->lock);
    if (w > 0 && hh > 0) { a->cap_w = w; a->cap_h = hh; }
    return fresh;
}

bool nested_upload(app *a)
{
    nested_host *h = a->nested;
    if (!h) return false;
    pthread_mutex_lock(&h->lock);
    if (!h->front || h->fw <= 0 || h->fh <= 0) {
        pthread_mutex_unlock(&h->lock);
        return false;
    }
    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    if (h->tex_w != h->fw || h->tex_h != h->fh) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, h->fw, h->fh, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        h->tex_w = h->fw;
        h->tex_h = h->fh;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, h->fw, h->fh,
                    GL_RGBA, GL_UNSIGNED_BYTE, h->front);
    pthread_mutex_unlock(&h->lock);
    return true;
}

void nested_stop(app *a)
{
    nested_host *h = a->nested;
    a->nested = NULL;
    if (!h) return;
    kill_child(&h->game_pid);
    kill_child(&h->xw_pid);
    if (h->xwm_started) {
        pthread_join(h->xwm_thread, NULL);
        h->xwm_started = false;
    }
    if (h->thread_started) {
        if (h->stop_pipe[1] >= 0) {
            ssize_t r = write(h->stop_pipe[1], "x", 1);
            (void)r;
        }
        pthread_join(h->thread, NULL);
        h->thread_started = false;
    }
    if (h->display) {
        wl_display_destroy_clients(h->display);
        wl_display_destroy(h->display);
    }
    if (h->stop_pipe[0] >= 0) close(h->stop_pipe[0]);
    if (h->stop_pipe[1] >= 0) close(h->stop_pipe[1]);
    if (h->input_pipe[0] >= 0) close(h->input_pipe[0]);
    if (h->input_pipe[1] >= 0) close(h->input_pipe[1]);
    egl_cleanup(&h->egl);
    if (h->xkb_state) xkb_state_unref(h->xkb_state);
    if (h->xkb_keymap) xkb_keymap_unref(h->xkb_keymap);
    if (h->xkb_ctx) xkb_context_unref(h->xkb_ctx);
    free(h->front);
    pthread_mutex_destroy(&h->qlock);
    pthread_mutex_destroy(&h->lock);
    free(h);
}
