#ifndef PAIDLESS_H
#define PAIDLESS_H

#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <GL/glx.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdint.h>
#include <stdbool.h>

enum { SC_NEAREST = 0, SC_BILINEAR, SC_BICUBIC, SC_FSR, SC_COUNT };
extern const char *SC_NAMES[];

enum { CAP_AUTO = 0, CAP_X11, CAP_PORTAL, CAP_NESTED };

typedef struct {
    int src_w, src_h;
    int out_w, out_h;
    int screen;
    int integer_scale;
    float sharpness;
} sc_settings;

typedef struct {
    Display *dpy;
    Window root;
    int screen;

    GLXFBConfig fbcfg;
    XVisualInfo *visual;
    Colormap cmap;
    GLXContext ctx;

    GLuint vao, vbo;
    GLuint sampler_nearest, sampler_linear;

    Window game;
    Window target;          /* user-selected window; resolve_window picks game */
    bool redirected;
    Pixmap game_pixmap;
    GLXPixmap glx_pixmap;
    bool tex_bound;
    int cap_w, cap_h;

    int cap_request;        /* CAP_AUTO/CAP_X11/CAP_PORTAL/CAP_NESTED */
    int cap_backend;        /* resolved backend */
    void *portal;           /* portal_state, owned by src/portal.c */
    void *nested;           /* nested_host, owned by src/nested.c */

    GLuint tex_src;

    GLuint fbo_a, tex_a;    /* flip-copied source, src size */
    GLuint fbo_out, tex_out;/* upscaled output, out size */
    GLuint fbo_b, tex_b;    /* RCAS target, out size */
    GLuint fbo_final, tex_final; /* letterboxed composition */
    int rt_a_w, rt_a_h, rt_out_w, rt_out_h, rt_final_w, rt_final_h;

    GLuint prog_quad, prog_easu, prog_rcas;
    GLint loc_q_src, loc_q_flip, loc_q_mode, loc_q_scale, loc_q_offset;
    GLint loc_e_src, loc_e_con[4];
    GLint loc_r_src, loc_r_con;

    Window overlay;
    GLXWindow glx_win;
    bool overlay_mapped;
    bool headless;          /* dump mode: keep the overlay unmapped */

    sc_settings cfg;
    int dest_x, dest_y, dest_w, dest_h; /* letterboxed output rect in monitor */
    char status[200];

    bool scaling_off;       /* Ctrl+Shift+P+S toggles FSR <-> 1:1 nearest */
    float fps;              /* smoothed frames per second, for the HUD */

    /* HUD overlay (src/hud.c): fps + render res -> upscaled res. */
    void *hud;
} app;

bool gl_init(app *a, const sc_settings *cfg, const char *shader_dir);
void gl_shutdown(app *a);
bool overlay_create(app *a);

bool capture_attach(app *a, Window game);
void capture_detach(app *a);
bool capture_update(app *a);
bool capture_bind_texture(app *a);
bool capture_source_black(app *a);
Window resolve_window(Window target);

/* Portal/PipeWire backend (src/portal.c). */
bool portal_attach(app *a, int want_w, int want_h);
bool portal_poll(app *a);
bool portal_upload(app *a);
void portal_stop(app *a);

/* Nested compositor backend (src/nested.c): hosts Xwayland + a game at a low
   resolution and hands us its frames, so the capture never includes our
   own fullscreen overlay. */
bool nested_attach(app *a, int src_w, int src_h, const char *cmd);
bool nested_poll(app *a);
bool nested_upload(app *a);
void nested_stop(app *a);
void nested_input_motion(app *a, int sx, int sy);
void nested_input_button(app *a, unsigned int button, bool pressed);
void nested_input_key(app *a, unsigned int xkeycode, bool pressed);

void render_frame(app *a);
bool render_dump(app *a, const char *path);

/* HUD overlay (src/hud.c). */
bool hud_init(app *a);
void hud_draw(app *a);
void hud_shutdown(app *a);

#endif
