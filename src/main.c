#include "paidless.h"
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <getopt.h>
#include <time.h>

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s) { (void)s; g_stop = 1; }

/* List top-level windows with a title, for picking a capture target. */
static void list_windows(Display *dpy)
{
    Window root = DefaultRootWindow(dpy), r, parent, *kids;
    unsigned n;
    if (!XQueryTree(dpy, root, &r, &parent, &kids, &n)) return;
    for (unsigned i = 0; i < n; i++) {
        XWindowAttributes wa;
        if (!XGetWindowAttributes(dpy, kids[i], &wa)) continue;
        if (wa.map_state != IsViewable || wa.class == InputOnly) continue;
        char *name = NULL;
        if (XFetchName(dpy, kids[i], &name) && name) {
            if (name[0]) printf("0x%08lx  %dx%d  %s\n", kids[i], wa.width, wa.height, name);
            XFree(name);
        }
    }
    if (kids) XFree(kids);
}

/* Look up a window by exact/normalized title match, else name:id.
   WM frame windows carry the same title but are empty under compositors;
   prefer the largest descendant that has no children of its own (the client). */
static Window largest_client(Display *dpy, Window top)
{
    Window best = 0;
    unsigned best_area = 0;
    Window stack[64];
    int sp = 0;
    stack[sp++] = top;
    while (sp > 0) {
        Window w = stack[--sp];
        Window r, p, *kids = NULL;
        unsigned n = 0;
        XWindowAttributes wa;
        if (!XGetWindowAttributes(dpy, w, &wa)) continue;
        if (XQueryTree(dpy, w, &r, &p, &kids, &n)) {
            if (n == 0) {
                unsigned area = (unsigned)wa.width * (unsigned)wa.height;
                if (wa.map_state == IsViewable && area > best_area) { best_area = area; best = w; }
            } else {
                for (unsigned i = 0; i < n && sp < 64; i++) {
                    Window ck = kids[i];
                    XWindowAttributes cwa;
                    if (XGetWindowAttributes(dpy, ck, &cwa) && cwa.map_state == IsViewable)
                        stack[sp++] = ck;
                }
            }
            XFree(kids);
        } else if (wa.map_state == IsViewable) {
            unsigned area = (unsigned)wa.width * (unsigned)wa.height;
            if (area > best_area) { best_area = area; best = w; }
        }
    }
    return best ? best : top;
}

static Window find_window(Display *dpy, const char *want)
{
    Window root = DefaultRootWindow(dpy), r, parent, *kids;
    unsigned n;
    Window found = 0;
    if (strncmp(want, "0x", 2) == 0) return largest_client(dpy, (Window)strtoul(want, NULL, 16));
    if (!XQueryTree(dpy, root, &r, &parent, &kids, &n)) return 0;
    for (unsigned i = 0; i < n; i++) {
        XWindowAttributes wa;
        if (!XGetWindowAttributes(dpy, kids[i], &wa)) continue;
        if (wa.map_state != IsViewable) continue;
        char *name = NULL;
        if (XFetchName(dpy, kids[i], &name) && name) {
            if (strcmp(name, want) == 0) { found = kids[i]; XFree(name); break; }
            XFree(name);
        }
    }
    for (unsigned i = 0; i < n && !found; i++) {
        char *name = NULL;
        if (XFetchName(dpy, kids[i], &name) && name) {
            if (strstr(name, want)) { found = kids[i]; }
            XFree(name);
        }
    }
    if (kids) XFree(kids);
    return found ? largest_client(dpy, found) : 0;
}

static int monitor_size(Display *dpy, int screen, int *w, int *h)
{
    XWindowAttributes ra;
    if (XGetWindowAttributes(dpy, RootWindow(dpy, screen), &ra)) {
        *w = ra.width; *h = ra.height; return 0;
    }
    return -1;
}

bool overlay_create(app *a)
{
    XSetWindowAttributes sa = {
        .colormap = a->cmap,
        .background_pixel = 0,
        .override_redirect = True,
        .border_pixel = 0,
        .event_mask = StructureNotifyMask | ExposureMask | KeyPressMask,
    };
    a->overlay = XCreateWindow(a->dpy, a->root,
                               a->dest_x, a->dest_y,
                               (unsigned)a->cfg.out_w, (unsigned)a->cfg.out_h, 0,
                               a->visual->depth, InputOutput, a->visual->visual,
                               CWColormap | CWBackPixel | CWOverrideRedirect |
                               CWBorderPixel | CWEventMask, &sa);
    if (!a->overlay) return false;

    XStoreName(a->dpy, a->overlay, "Paidless Scaling");
    Atom wm_state = XInternAtom(a->dpy, "_NET_WM_STATE", False);
    Atom fullscr  = XInternAtom(a->dpy, "_NET_WM_STATE_FULLSCREEN", False);
    Atom above    = XInternAtom(a->dpy, "_NET_WM_STATE_ABOVE", False);
    Atom state[2] = { fullscr, above };
    XChangeProperty(a->dpy, a->overlay, wm_state, XA_ATOM, 32,
                    PropModeReplace, (unsigned char *)state, 2);

    if (!a->headless) {
        XMapRaised(a->dpy, a->overlay);
        XSync(a->dpy, False);
    }

    a->glx_win = glXCreateWindow(a->dpy, a->fbcfg, a->overlay, NULL);
    if (!a->glx_win) return false;
    if (!glXMakeCurrent(a->dpy, a->glx_win, a->ctx)) return false;
    if (a->headless) return true;

    /* keep the pointer over the game so input keeps reaching it */
    if (a->game) {
        XSetInputFocus(a->dpy, a->game, RevertToParent, CurrentTime);
        XRaiseWindow(a->dpy, a->game);
        XSync(a->dpy, False);
    }
    a->overlay_mapped = true;
    return true;
}

static void overlay_destroy(app *a)
{
    if (a->glx_win) { glXMakeCurrent(a->dpy, None, NULL); glXDestroyWindow(a->dpy, a->glx_win); a->glx_win = 0; }
    if (a->overlay) { XDestroyWindow(a->dpy, a->overlay); a->overlay = 0; }
}

static void usage(const char *argv0)
{
    fprintf(stderr,
        "Paidless Scaling - capture a window low-res, upscale it live\n\n"
        "Usage: %s [options]\n"
        "  -w, --window <title|0xID>  window to capture (default: pick by -W substring)\n"
        "  -W, --match <substr>       match window title by substring\n"
        "  -s, --scale <algorithm>    nearest|bilinear|bicubic|fsr (default fsr)\n"
        "  -o, --scale-by <N>         force integer upscale factor (e.g. 3)\n"
        "  -p, --sharpness <0..1>     FSR RCAS sharpness (default 0.2, 0=off)\n"
        "  -O, --out <WxH>            output size (default: monitor size)\n"
        "  -S, --src <WxH>            nested-mode source resolution (default 1280x720)\n"
        "  -e, --exec <cmd>           command to run inside the nested Xwayland\n"
        "  -b, --capture <mode>       auto|x11|portal|nested (default auto; nested =\n"
        "                             private Xwayland + compositor, feedback-free)\n"
        "  -l, --list                 list capturable windows and exit\n"
        "  -d, --dump <file.pam>      render one frame to file and exit (no overlay)\n"
        "  -n, --frames <N>           render N frames then exit\n"
        "  -h, --help\n", argv0);
}

/* Ctrl+Shift+P+S hotkey state, tracked by keycode so it works with both the
   nested (forwarded) and non-nested (local) input paths. */
enum { KC_SHIFTL = 50, KC_SHIFTR = 62, KC_CTRLL = 37, KC_CTRLR = 105,
       KC_P = 33, KC_S = 39 };
static bool kc_down[256];
static bool kc_swallow[256];

static bool kc_is_mod(unsigned kc)
{
    return kc == KC_SHIFTL || kc == KC_SHIFTR || kc == KC_CTRLL || kc == KC_CTRLR;
}

static bool kc_is_ps(unsigned kc)
{
    return kc == KC_P || kc == KC_S;
}

static bool combo_mods(void)
{
    bool shift = kc_down[KC_SHIFTL] || kc_down[KC_SHIFTR];
    bool ctrl = kc_down[KC_CTRLL] || kc_down[KC_CTRLR];
    return shift && ctrl;
}

static bool combo_complete(void)
{
    return combo_mods() && kc_down[KC_P] && kc_down[KC_S];
}

int main(int argc, char **argv)
{
    sc_settings cfg = { 0 };
    cfg.screen = SC_FSR;
    cfg.sharpness = 0.2f;

    char *want = NULL, *dump = NULL, *exec_cmd = NULL;
    int frames = 0, list = 0;
    int cap_req = CAP_AUTO;
    int nested_w = 1280, nested_h = 720;
    bool out_explicit = false;

    static struct option opts[] = {
        {"window", required_argument, 0, 'w'},
        {"match", required_argument, 0, 'W'},
        {"scale", required_argument, 0, 's'},
        {"scale-by", required_argument, 0, 'o'},
        {"sharpness", required_argument, 0, 'p'},
        {"out", required_argument, 0, 'O'},
        {"src", required_argument, 0, 'S'},
        {"exec", required_argument, 0, 'e'},
        {"capture", required_argument, 0, 'b'},
        {"list", no_argument, 0, 'l'},
        {"dump", required_argument, 0, 'd'},
        {"frames", required_argument, 0, 'n'},
        {"help", no_argument, 0, 'h'},
        {0, 0, 0, 0}
    };
    int c;
    while ((c = getopt_long(argc, argv, "w:W:s:o:p:O:S:e:b:ld:n:h", opts, NULL)) != -1) {
        switch (c) {
        case 'w': want = optarg; break;
        case 'W': want = optarg; break;
        case 's':
            cfg.screen = -1;
            for (int i = 0; i < SC_COUNT; i++)
                if (!strcmp(optarg, SC_NAMES[i])) cfg.screen = i;
            if (cfg.screen < 0) { fprintf(stderr, "unknown scale '%s'\n", optarg); return 2; }
            break;
        case 'o': cfg.integer_scale = atoi(optarg); break;
        case 'p': cfg.sharpness = (float)atof(optarg); break;
        case 'O': {
            int w = 0, h = 0;
            if (sscanf(optarg, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) {
                fprintf(stderr, "bad --out '%s'\n", optarg); return 2;
            }
            cfg.out_w = w; cfg.out_h = h; out_explicit = true; break;
        }
        case 'S': {
            int w = 0, h = 0;
            if (sscanf(optarg, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0) {
                fprintf(stderr, "bad --src '%s'\n", optarg); return 2;
            }
            nested_w = w; nested_h = h; break;
        }
        case 'e': exec_cmd = optarg; break;
        case 'b':
            if (!strcmp(optarg, "auto")) cap_req = CAP_AUTO;
            else if (!strcmp(optarg, "x11")) cap_req = CAP_X11;
            else if (!strcmp(optarg, "portal")) cap_req = CAP_PORTAL;
            else if (!strcmp(optarg, "nested")) cap_req = CAP_NESTED;
            else { fprintf(stderr, "unknown capture mode '%s'\n", optarg); return 2; }
            break;
        case 'l': list = 1; break;
        case 'd': dump = optarg; break;
        case 'n': frames = atoi(optarg); break;
        case 'h': usage(argv[0]); return 0;
        default: usage(argv[0]); return 2;
        }
    }
    if (optind < argc && !want) want = argv[optind];

    Display *probe = XOpenDisplay(NULL);
    if (!probe) { fprintf(stderr, "cannot open X display (DISPLAY unset?)\n"); return 1; }

    if (list) { list_windows(probe); XCloseDisplay(probe); return 0; }

    bool use_nested = (cap_req == CAP_NESTED);
    Window client = 0;
    if (use_nested) {
        if (want) fprintf(stderr, "nested: ignoring --window (game runs inside)\n");
    } else if (want) {
        Window target = find_window(probe, want);
        if (target) client = resolve_window(target);
        else if (cap_req != CAP_PORTAL) {
            fprintf(stderr, "no window matching '%s' (use --list)\n", want);
            XCloseDisplay(probe);
            return 1;
        } else {
            fprintf(stderr, "no X window '%s'; portal will use its own picker\n", want);
        }
    } else if (cap_req != CAP_PORTAL) {
        fprintf(stderr, "no --window given; use --list to find one, or --capture portal\n"
                        "usage: %s -w <title|0xID> -s fsr\n", argv[0]);
        XCloseDisplay(probe);
        return 1;
    }

    int mw = 0, mh = 0;
    monitor_size(probe, DefaultScreen(probe), &mw, &mh);
    if (!out_explicit) { cfg.out_w = mw; cfg.out_h = mh; }

    if (client) {
        XWindowAttributes ta;
        XGetWindowAttributes(probe, client, &ta);
        if (!cfg.src_w) { cfg.src_w = ta.width; cfg.src_h = ta.height; }
    }

    app a;
    if (!gl_init(&a, &cfg, "shaders")) {
        fprintf(stderr, "GL init failed: %s\n", a.status);
        XCloseDisplay(probe);
        return 1;
    }
    a.headless = (dump != NULL) && !getenv("PAIDLESS_MAP_DUMP");
    a.cap_request = cap_req;
    a.cap_backend = CAP_X11;

    if (use_nested) {
        a.cap_backend = CAP_NESTED;
        if (!nested_attach(&a, nested_w, nested_h, exec_cmd)) {
            fprintf(stderr, "nested capture failed\n");
            gl_shutdown(&a); XCloseDisplay(probe); return 1;
        }
        fprintf(stderr, "capture: nested compositor (%dx%d source)\n",
                a.cap_w, a.cap_h);
    } else {
        bool use_portal = (cap_req == CAP_PORTAL) || !client;
        if (!use_portal) {
            if (!capture_attach(&a, client)) {
                use_portal = true;
            } else if (cap_req == CAP_AUTO) {
                /* a GLX window under Xwayland reads back black: probe a few
                   times before falling back to the portal ScreenCast backend */
                for (int i = 0; i < 5 && capture_source_black(&a); i++) usleep(200000);
                if (capture_source_black(&a)) {
                    fprintf(stderr, "capture: X11 pixmap is black (GLX/Xwayland), "
                                    "trying portal\n");
                    use_portal = true;
                }
            }
        }
        if (use_portal) {
            if (a.redirected) capture_detach(&a);
            a.cap_backend = CAP_PORTAL;
            a.game = client;
            if (client) { XRaiseWindow(probe, client); XSync(probe, False); }
            if (!portal_attach(&a, 0, 0)) {
                fprintf(stderr, "portal capture failed\n");
                gl_shutdown(&a); XCloseDisplay(probe); return 1;
            }
            fprintf(stderr, "capture: portal PipeWire stream (%dx%d)\n",
                    a.cap_w, a.cap_h);
        }
    }
    a.visual->screen = a.screen;
    a.visual->screen = DefaultScreen(a.dpy);

    if (!overlay_create(&a)) {
        fprintf(stderr, "overlay create failed\n");
        capture_detach(&a); gl_shutdown(&a); XCloseDisplay(probe); return 1;
    }

    XSelectInput(a.dpy, a.overlay,
                 ExposureMask | StructureNotifyMask | KeyPressMask | KeyReleaseMask |
                 PointerMotionMask | ButtonPressMask | ButtonReleaseMask |
                 EnterWindowMask | LeaveWindowMask | FocusChangeMask);
    if (a.game) XSelectInput(a.dpy, a.game, StructureNotifyMask);
    if (a.cap_backend == CAP_NESTED && !a.headless) {
        XSetInputFocus(a.dpy, a.overlay, RevertToParent, CurrentTime);
        XSync(a.dpy, False);
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    if (dump) {
        if (a.cap_backend == CAP_PORTAL) {
            /* wait for the first frame, then let the stream settle so we don't
               dump a stale pre-mapping frame */
            for (int i = 0; i < 500 && !portal_poll(&a); i++) usleep(10000);
            for (int i = 0; i < 40; i++) { portal_poll(&a); usleep(10000); }
        } else if (a.cap_backend == CAP_NESTED) {
            for (int i = 0; i < 1500 && !nested_poll(&a); i++) usleep(10000);
            /* Let the game/Xwayland present a few frames: the first buffer
               is usually the blank root window. */
            for (int i = 0; i < 150; i++) { nested_poll(&a); usleep(10000); }
        }
        bool ok = render_dump(&a, dump);
        fprintf(stderr, "dump %s: %s (%dx%d, %s)\n", dump, ok ? "ok" : "failed",
                a.cfg.out_w, a.cfg.out_h, SC_NAMES[a.cfg.screen]);
        goto done;
    }

    fprintf(stderr, "Paidless Scaling: %s  %dx%d -> %dx%d  filter=%s sharp=%.2f\n",
            "running", a.cap_w, a.cap_h, a.cfg.out_w, a.cfg.out_h,
            SC_NAMES[a.cfg.screen], a.cfg.sharpness);
    fprintf(stderr, "Ctrl+C to quit\n");

    int drawn = 0;
    struct timespec t0, tp, tf;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    tp = t0;
    tf = t0;
    a.fps = 0.0f;
    bool vsync = !getenv("PAIDLESS_NOVSYNC");
    if (vsync && a.glx_win) {
        PFNGLXSWAPINTERVALEXTPROC si =
            (PFNGLXSWAPINTERVALEXTPROC)glXGetProcAddressARB((const GLubyte *)"glXSwapIntervalEXT");
        if (si) si(a.dpy, a.glx_win, 1);
    }
    while (!g_stop) {
        while (XPending(a.dpy)) {
            XEvent ev;
            XNextEvent(a.dpy, &ev);
            bool nested = (a.cap_backend == CAP_NESTED);
            if (ev.type == KeyPress) {
                unsigned kc = ev.xkey.keycode;
                if (kc_is_mod(kc)) {
                    kc_down[kc] = true;
                } else if (kc_is_ps(kc)) {
                    bool was_down = kc_down[kc];
                    kc_down[kc] = true;
                    if (kc_swallow[kc] && combo_mods()) {
                        /* autorepeat of a swallowed combo key */
                        continue;
                    }
                    if (!was_down && combo_complete()) {
                        a.scaling_off = !a.scaling_off;
                        fprintf(stderr, "paidless: scaling %s\n",
                                a.scaling_off ? "off" : "on");
                        kc_swallow[kc] = true;
                        continue;
                    }
                    kc_swallow[kc] = false;
                }
                if (nested) {
                    if (getenv("PAIDLESS_DEBUG_INPUT"))
                        fprintf(stderr, "input: KeyPress %u\n", ev.xkey.keycode);
                    nested_input_key(&a, ev.xkey.keycode, true);
                } else {
                    KeySym ks = XLookupKeysym(&ev.xkey, 0);
                    if (ks == XK_Escape) g_stop = 1;
                }
            } else if (ev.type == KeyRelease) {
                unsigned kc = ev.xkey.keycode;
                if (nested) {
                    /* X11 autorepeat arrives as release+press with the same
                       timestamp; drop that synthetic release. */
                    bool repeat = false;
                    if (XEventsQueued(a.dpy, QueuedAfterReading) > 0) {
                        XEvent nx;
                        XPeekEvent(a.dpy, &nx);
                        repeat = nx.type == KeyPress &&
                                 nx.xkey.keycode == kc &&
                                 nx.xkey.time == ev.xkey.time;
                    }
                    if (repeat) goto key_done;
                    if (kc_is_mod(kc)) {
                        kc_down[kc] = false;
                    } else if (kc_is_ps(kc)) {
                        kc_down[kc] = false;
                        if (kc_swallow[kc] && combo_mods()) {
                            kc_swallow[kc] = false;
                            goto key_done;
                        }
                        kc_swallow[kc] = false;
                    }
                    nested_input_key(&a, kc, false);
                } else {
                    if (kc_is_mod(kc)) kc_down[kc] = false;
                    else if (kc_is_ps(kc)) { kc_down[kc] = false; kc_swallow[kc] = false; }
                }
            key_done:;
            } else if (nested && (ev.type == MotionNotify ||
                                  ev.type == ButtonPress ||
                                  ev.type == ButtonRelease)) {
                int px = ev.type == MotionNotify ? ev.xmotion.x : ev.xbutton.x;
                int py = ev.type == MotionNotify ? ev.xmotion.y : ev.xbutton.y;
                int sx = a.cap_w / 2, sy = a.cap_h / 2;
                if (a.dest_w > 0 && a.dest_h > 0) {
                    sx = (int)((long)(px - a.dest_x) * a.cap_w / a.dest_w);
                    sy = (int)((long)(py - a.dest_y) * a.cap_h / a.dest_h);
                }
                if (sx < 0) sx = 0;
                if (sy < 0) sy = 0;
                if (sx >= a.cap_w) sx = a.cap_w - 1;
                if (sy >= a.cap_h) sy = a.cap_h - 1;
                nested_input_motion(&a, sx, sy);
                if (ev.type != MotionNotify)
                    nested_input_button(&a, ev.xbutton.button, ev.type == ButtonPress);
            }
            if (ev.type == DestroyNotify && ev.xdestroywindow.window == a.overlay) {
                g_stop = 1;
            }
        }
        if (a.game) {
            XWindowAttributes wa;
            if (!XGetWindowAttributes(a.dpy, a.game, &wa) || wa.map_state != IsViewable) break;
        }

        capture_update(&a);
        render_frame(&a);
        drawn++;

        {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            float dt = (float)((now.tv_sec - tf.tv_sec) +
                               (now.tv_nsec - tf.tv_nsec) / 1e9);
            tf = now;
            if (dt > 0.0f)
                a.fps = 0.9f * a.fps + 0.1f * (1.0f / dt);
        }

        if (frames > 0 && drawn >= frames) break;
        if (drawn % 60 == 0) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            double dt = (now.tv_sec - tp.tv_sec) + (now.tv_nsec - tp.tv_nsec) / 1e9;
            fprintf(stderr, "\r%d frames  %.1f fps   ", drawn, 60.0 / dt);
            fflush(stderr);
            tp = now;
        }
        if (!vsync) usleep(1000);
    }
    if (drawn > 0) {
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double total = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        fprintf(stderr, "\nrendered %d frames in %.2fs (%.1f fps)\n", drawn, total, drawn / total);
    }

done:
    overlay_destroy(&a);
    capture_detach(&a);
    gl_shutdown(&a);
    XCloseDisplay(probe);
    return 0;
}
