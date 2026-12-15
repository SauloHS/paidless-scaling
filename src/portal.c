#define _GNU_SOURCE
#include "paidless.h"
#include <gio/gio.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

/* XDG Desktop Portal ScreenCast backend.
   Portal -> PipeWire node -> gst-launch child (pipewiresrc) -> raw RGBA pipe.
   The portal session is tied to our D-Bus connection, so it stays open for
   the whole run; the child inherits the PipeWire remote fd. */

#define PORTAL_DEST "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define PORTAL_IFACE "org.freedesktop.portal.ScreenCast"

typedef struct {
    GDBusConnection *conn;
    GMainLoop *loop;
    int done, code;
    GVariant *results;
    char token[32];
    unsigned seq;
} wait_ctx;

typedef struct {
    GDBusConnection *conn;
    GMainLoop *loop;
    wait_ctx *wait;
    guint sub;
    char session[512];
    guint32 node;
    char restore_token[512];
    pid_t child;
    int read_fd;
    unsigned char *accum;
    unsigned char *latest;
    size_t fill, frame_bytes;
    int full_w, full_h;     /* stream size (gst caps) */
    int w, h;               /* cropped size fed to the upscaler */
    int crop_x, crop_y, crop_w, crop_h;
    bool crop;
    bool have, alloc, dead, logged;
} portal_state;

static void portal_compute_crop(portal_state *p, app *a)
{
    p->crop = false;
    p->w = p->full_w;
    p->h = p->full_h;
    if (!a->game || getenv("PAIDLESS_NO_CROP")) return;

    XWindowAttributes wa, ra;
    if (!XGetWindowAttributes(a->dpy, a->game, &wa)) return;
    if (!XGetWindowAttributes(a->dpy, a->root, &ra)) return;
    if (ra.width <= 0 || ra.height <= 0) return;

    Window child;
    int rx = 0, ry = 0;
    if (!XTranslateCoordinates(a->dpy, a->game, a->root, 0, 0, &rx, &ry, &child))
        return;

    double sx = (double)p->full_w / ra.width;
    double sy = (double)p->full_h / ra.height;
    int cx = (int)(rx * sx + 0.5);
    int cy = (int)(ry * sy + 0.5);
    int cw = (int)(wa.width * sx + 0.5);
    int ch = (int)(wa.height * sy + 0.5);
    if (cx < 0) { cw += cx; cx = 0; }
    if (cy < 0) { ch += cy; cy = 0; }
    if (cx + cw > p->full_w) cw = p->full_w - cx;
    if (cy + ch > p->full_h) ch = p->full_h - cy;
    if (cw <= 0 || ch <= 0) return;

    p->crop = true;
    p->crop_x = cx; p->crop_y = cy;
    p->crop_w = cw; p->crop_h = ch;
    p->w = cw;
    p->h = ch;
    fprintf(stderr, "portal: crop %d,%d %dx%d of %dx%d\n",
            cx, cy, cw, ch, p->full_w, p->full_h);
}

static unsigned current_types(void)
{
    const char *env = getenv("PAIDLESS_PORTAL_TYPES");
    /* MONITOR by default: GNOME window capture returns black for Xwayland GLX */
    return env && *env ? (unsigned)strtoul(env, NULL, 0) : 1;
}

static char *token_path(unsigned types)
{
    static char path[1024];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    char dir[512];
    if (xdg && *xdg) snprintf(dir, sizeof dir, "%s/paidless", xdg);
    else {
        const char *home = getenv("HOME");
        snprintf(dir, sizeof dir, "%s/.config/paidless", home ? home : ".");
    }
    mkdir(dir, 0700);
    snprintf(path, sizeof path, "%.500s/portal-%u.token", dir, types);
    return path;
}

static void load_restore_token(unsigned types, char *out, size_t n)
{
    out[0] = 0;
    FILE *f = fopen(token_path(types), "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    size_t l = strlen(out);
    while (l && (out[l - 1] == '\n' || out[l - 1] == '\r')) out[--l] = 0;
    fclose(f);
}

static void save_restore_token(unsigned types, const char *tok)
{
    if (!tok || !*tok) return;
    FILE *f = fopen(token_path(types), "w");
    if (!f) return;
    fprintf(f, "%s\n", tok);
    fclose(f);
}

static void on_response(GDBusConnection *c, const char *sender, const char *obj,
                        const char *iface, const char *sig, GVariant *params,
                        gpointer ud)
{
    wait_ctx *w = ud;
    (void)c; (void)sender; (void)iface; (void)sig;
    const char *tok = strrchr(obj, '/');
    tok = tok ? tok + 1 : obj;
    if (strcmp(tok, w->token)) return;
    guint32 code;
    GVariant *results = NULL;
    g_variant_get(params, "(u@a{sv})", &code, &results);
    if (w->results) g_variant_unref(w->results);
    w->results = results;
    w->code = (int)code;
    w->done = 1;
    g_main_loop_quit(w->loop);
}

static gboolean on_wait_timeout(gpointer ud)
{
    wait_ctx *w = ud;
    w->done = 1;
    w->code = -1;
    g_main_loop_quit(w->loop);
    return G_SOURCE_REMOVE;
}

static GVariant *opts(const char *token, bool sources)
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token",
                          g_variant_new_string(token));
    if (sources) {
        guint32 types = current_types();
        char rtoken[512];
        g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(types));
        g_variant_builder_add(&b, "{sv}", "multiple", g_variant_new_boolean(FALSE));
        g_variant_builder_add(&b, "{sv}", "cursor_mode", g_variant_new_uint32(2));
        g_variant_builder_add(&b, "{sv}", "persist_mode", g_variant_new_uint32(2));
        load_restore_token(types, rtoken, sizeof rtoken);
        if (rtoken[0])
            g_variant_builder_add(&b, "{sv}", "restore_token",
                                  g_variant_new_string(rtoken));
    }
    return g_variant_builder_end(&b);
}

static bool portal_setup(portal_state *p, app *a, int want_w, int want_h)
{
    GError *err = NULL;
    p->conn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!p->conn) {
        fprintf(stderr, "portal: no session bus: %s\n", err ? err->message : "?");
        if (err) g_error_free(err);
        return false;
    }
    p->loop = g_main_loop_new(NULL, FALSE);
    p->wait = g_new0(wait_ctx, 1);
    p->wait->loop = p->loop;
    wait_ctx *w = p->wait;

    p->sub = g_dbus_connection_signal_subscribe(p->conn, PORTAL_DEST,
        "org.freedesktop.portal.Request", "Response", NULL, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_response, w, NULL);

    /* CreateSession */
    {
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
        char tok[32];
        snprintf(tok, sizeof tok, "plc%u", w->seq);
        g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(tok));
        g_variant_builder_add(&b, "{sv}", "session_handle_token",
                              g_variant_new_string("paidless"));
        GVariant *params = g_variant_new("(@a{sv})", g_variant_builder_end(&b));
        snprintf(w->token, sizeof w->token, "%s", tok);
        /* portal_step builds a different token; drive this one manually */
        w->done = 0; w->code = -2;
        if (w->results) { g_variant_unref(w->results); w->results = NULL; }
        GVariant *req = g_dbus_connection_call_sync(p->conn, PORTAL_DEST,
            PORTAL_PATH, PORTAL_IFACE, "CreateSession", params,
            G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 30000, NULL, &err);
        if (!req) {
            fprintf(stderr, "portal CreateSession: %s\n", err ? err->message : "?");
            if (err) g_error_free(err);
            return false;
        }
        g_variant_unref(req);
        if (!w->done) {
            guint t = g_timeout_add_seconds(90, on_wait_timeout, w);
            g_main_loop_run(p->loop);
            g_source_remove(t);
        }
        if (w->code != 0 || !w->results) return false;
        const char *sh = NULL;
        if (!g_variant_lookup(w->results, "session_handle", "&s", &sh)) return false;
        snprintf(p->session, sizeof p->session, "%s", sh);
        printf("portal: session %s\n", p->session);
    }

    /* SelectSources */
    {
        char tok[32];
        snprintf(tok, sizeof tok, "pls%u", w->seq++);
        GVariant *o = opts(tok, true);
        GVariant *params = g_variant_new("(o@a{sv})", p->session, o);
        snprintf(w->token, sizeof w->token, "%s", tok);
        w->done = 0; w->code = -2;
        if (w->results) { g_variant_unref(w->results); w->results = NULL; }
        GVariant *req = g_dbus_connection_call_sync(p->conn, PORTAL_DEST,
            PORTAL_PATH, PORTAL_IFACE, "SelectSources", params,
            G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 30000, NULL, &err);
        if (!req) {
            fprintf(stderr, "portal SelectSources: %s\n", err ? err->message : "?");
            if (err) g_error_free(err);
            return false;
        }
        g_variant_unref(req);
        if (!w->done) {
            guint t = g_timeout_add_seconds(120, on_wait_timeout, w);
            g_main_loop_run(p->loop);
            g_source_remove(t);
        }
        if (w->code != 0) {
            fprintf(stderr, "portal SelectSources rejected (%d)\n", w->code);
            return false;
        }
    }

    /* Start */
    {
        char tok[32];
        snprintf(tok, sizeof tok, "plt%u", w->seq++);
        GVariant *o = opts(tok, false);
        GVariant *params = g_variant_new("(os@a{sv})", p->session, "", o);
        snprintf(w->token, sizeof w->token, "%s", tok);
        w->done = 0; w->code = -2;
        if (w->results) { g_variant_unref(w->results); w->results = NULL; }
        GVariant *req = g_dbus_connection_call_sync(p->conn, PORTAL_DEST,
            PORTAL_PATH, PORTAL_IFACE, "Start", params,
            G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 30000, NULL, &err);
        if (!req) {
            fprintf(stderr, "portal Start: %s\n", err ? err->message : "?");
            if (err) g_error_free(err);
            return false;
        }
        g_variant_unref(req);
        if (!w->done) {
            guint t = g_timeout_add_seconds(120, on_wait_timeout, w);
            g_main_loop_run(p->loop);
            g_source_remove(t);
        }
        if (w->code != 0 || !w->results) {
            fprintf(stderr, "portal Start rejected (%d)\n", w->code);
            return false;
        }
        GVariant *streams = NULL;
        if (!g_variant_lookup(w->results, "streams", "@a(ua{sv})", &streams)
            || g_variant_n_children(streams) < 1) {
            fprintf(stderr, "portal: no streams\n");
            if (streams) g_variant_unref(streams);
            return false;
        }
        GVariant *e = g_variant_get_child_value(streams, 0);
        GVariant *props = NULL;
        g_variant_get(e, "(u@a{sv})", &p->node, &props);
        int sw = 0, sh = 0;
        guint32 stype = 0;
        g_variant_lookup(props, "size", "(ii)", &sw, &sh);
        g_variant_lookup(props, "source_type", "u", &stype);
        const char *rtok = NULL;
        if (g_variant_lookup(w->results, "restore_token", "&s", &rtok))
            save_restore_token(current_types(), rtok);
        printf("portal: node %u source_type %u size %dx%d\n",
               p->node, stype, sw, sh);
        if (props) g_variant_unref(props);
        g_variant_unref(e);
        g_variant_unref(streams);

        p->full_w = want_w > 0 ? want_w : sw;
        p->full_h = want_h > 0 ? want_h : sh;
        if (p->full_w <= 0 || p->full_h <= 0) {
            fprintf(stderr, "portal: unknown stream size\n");
            return false;
        }
        portal_compute_crop(p, a);
    }

    /* OpenPipeWireRemote */
    {
        GUnixFDList *fds = NULL;
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
        GVariant *params = g_variant_new("(o@a{sv})", p->session,
                                         g_variant_builder_end(&b));
        GVariant *ret = g_dbus_connection_call_with_unix_fd_list_sync(p->conn,
            PORTAL_DEST, PORTAL_PATH, PORTAL_IFACE, "OpenPipeWireRemote", params,
            NULL, G_DBUS_CALL_FLAGS_NONE, 30000, NULL, &fds, NULL, &err);
        if (!ret) {
            fprintf(stderr, "portal OpenPipeWireRemote: %s\n",
                    err ? err->message : "?");
            if (err) g_error_free(err);
            return false;
        }
        gint32 idx = -1;
        g_variant_get(ret, "(h)", &idx);
        int fd = fds ? g_unix_fd_list_get(fds, idx, NULL) : -1;
        g_variant_unref(ret);
        if (fds) g_object_unref(fds);
        if (fd < 0) {
            fprintf(stderr, "portal: no remote fd\n");
            return false;
        }

        char node_s[32];
        snprintf(node_s, sizeof node_s, "%u", p->node);
        char src[96], caps[96];
        snprintf(src, sizeof src, "fd=3");
        snprintf(caps, sizeof caps, "video/x-raw,format=RGBA,width=%d,height=%d",
                 p->full_w, p->full_h);
        char *node_arg = malloc(strlen("path=") + sizeof node_s);
        sprintf(node_arg, "path=%u", p->node);
        char *argv[] = {
            "gst-launch-1.0", "-q",
            "pipewiresrc", src, node_arg, "do-timestamp=true",
            "!", "queue",
            "!", "videoconvert",
            "!", "videoscale",
            "!", caps,
            "!", "fdsink", "fd=1", "sync=false",
            NULL
        };

        int rfd = fcntl(fd, F_DUPFD, 50);
        close(fd);
        if (rfd < 0) { free(node_arg); return false; }
        int pfd[2];
        if (pipe(pfd) != 0) { close(rfd); free(node_arg); return false; }
        int in = fcntl(pfd[0], F_DUPFD, 60);
        int out = fcntl(pfd[1], F_DUPFD, 70);
        close(pfd[0]); close(pfd[1]);
        if (in < 0 || out < 0) {
            if (in >= 0) close(in);
            if (out >= 0) close(out);
            close(rfd); free(node_arg); return false;
        }
        fcntl(in, F_SETFL, fcntl(in, F_GETFL, 0) | O_NONBLOCK);
        fcntl(out, F_SETPIPE_SZ, 1 << 20);

        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, rfd, 3);
        posix_spawn_file_actions_adddup2(&fa, out, 1);
        posix_spawn_file_actions_addclose(&fa, in);
        posix_spawn_file_actions_addclose(&fa, rfd);
        posix_spawn_file_actions_addclose(&fa, out);

        pid_t pid = -1;
        int rc = posix_spawnp(&pid, "gst-launch-1.0", &fa, NULL, argv, environ);
        posix_spawn_file_actions_destroy(&fa);
        close(rfd);
        close(out);
        free(node_arg);
        if (rc != 0) {
            fprintf(stderr, "portal: cannot spawn gst-launch-1.0 (%d)\n", rc);
            close(in);
            return false;
        }
        p->child = pid;
        p->read_fd = in;
        p->accum = calloc(1, (size_t)p->full_w * p->full_h * 4);
        p->latest = calloc(1, (size_t)p->full_w * p->full_h * 4);
        p->frame_bytes = (size_t)p->full_w * p->full_h * 4;
        if (!p->accum || !p->latest) {
            fprintf(stderr, "portal: out of memory\n");
            return false;
        }
        printf("portal: gst-launch pid %d, stream %dx%d crop %dx%d\n",
               (int)pid, p->full_w, p->full_h, p->w, p->h);
    }
    g_dbus_connection_signal_unsubscribe(p->conn, p->sub);
    p->sub = 0;
    return true;
}

bool portal_attach(app *a, int want_w, int want_h)
{
    portal_state *p = calloc(1, sizeof *p);
    if (!p) return false;
    p->read_fd = -1;
    p->child = -1;
    a->portal = p;
    if (!portal_setup(p, a, want_w, want_h)) {
        portal_stop(a);
        return false;
    }
    a->cap_w = p->w;
    a->cap_h = p->h;
    return true;
}

bool portal_poll(app *a)
{
    portal_state *p = a->portal;
    if (!p || p->read_fd < 0 || p->dead) return false;
    bool got = false;
    for (;;) {
        size_t want = p->frame_bytes - p->fill;
        ssize_t n = read(p->read_fd, p->accum + p->fill, want);
        if (n > 0) {
            p->fill += (size_t)n;
            if (p->fill == p->frame_bytes) {
                /* PipeWire rows are top-down; GL wants bottom-up here. */
                size_t stride = (size_t)p->full_w * 4;
                for (int y = 0; y < p->full_h; y++)
                    memcpy(p->latest + (size_t)y * stride,
                           p->accum + (size_t)(p->full_h - 1 - y) * stride, stride);
                p->fill = 0;
                p->have = true;
                got = true;
            }
            continue;
        }
        if (n == 0) {
            if (!p->logged) {
                fprintf(stderr, "portal: capture stream ended\n");
                p->logged = true;
            }
            p->dead = true;
            break;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        if (errno == EINTR) continue;
        if (!p->logged) {
            fprintf(stderr, "portal: read: %s\n", strerror(errno));
            p->logged = true;
        }
        p->dead = true;
        break;
    }
    return got;
}

bool portal_upload(app *a)
{
    portal_state *p = a->portal;
    if (!p || !p->have) return false;
    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    if (!p->alloc) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, p->w, p->h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        p->alloc = true;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (p->crop) {
        /* latest is bottom-up: convert the top-down crop rect to a bottom-up
           row offset and stride the full frame. */
        int row0 = p->full_h - p->crop_y - p->crop_h;
        const unsigned char *base = p->latest
            + (size_t)row0 * p->full_w * 4 + (size_t)p->crop_x * 4;
        glPixelStorei(GL_UNPACK_ROW_LENGTH, p->full_w);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p->crop_w, p->crop_h,
                        GL_RGBA, GL_UNSIGNED_BYTE, base);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p->w, p->h,
                        GL_RGBA, GL_UNSIGNED_BYTE, p->latest);
    }
    return true;
}

void portal_stop(app *a)
{
    portal_state *p = a->portal;
    a->portal = NULL;
    if (!p) return;
    if (p->child > 0) {
        kill(p->child, SIGTERM);
        for (int i = 0; i < 50; i++) {
            int st;
            pid_t r = waitpid(p->child, &st, WNOHANG);
            if (r == p->child) { p->child = -1; break; }
            usleep(10000);
        }
        if (p->child > 0) { kill(p->child, SIGKILL); waitpid(p->child, NULL, 0); }
    }
    if (p->read_fd >= 0) close(p->read_fd);
    free(p->accum);
    free(p->latest);
    if (p->conn && p->sub) {
        g_dbus_connection_signal_unsubscribe(p->conn, p->sub);
        p->sub = 0;
    }
    free(p->wait);
    if (p->conn) {
        GError *err = NULL;
        if (p->session[0]) {
            GVariant *ret = g_dbus_connection_call_sync(p->conn, PORTAL_DEST,
                p->session, "org.freedesktop.portal.Session", "Close", NULL,
                NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &err);
            if (ret) g_variant_unref(ret);
            if (err) g_error_free(err);
        }
        g_object_unref(p->conn);
    }
    if (p->loop) g_main_loop_unref(p->loop);
    free(p);
}
