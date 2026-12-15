#include <gio/gio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Minimal XDG Desktop Portal ScreenCast probe.
   CreateSession -> SelectSources(MONITOR) -> Start -> OpenPipeWireRemote.
   Prints the PipeWire node id and the remote fd. */

static GMainLoop *loop;
static GDBusConnection *conn;
static int state;
static char session[512];
static char token[32];

static void call_select_sources(void);
static void call_start(void);
static void call_open_remote(void);

static void next_token(void) {
    snprintf(token, sizeof token, "pd%u", (unsigned)(state + 2));
}

static void call_method(const char *method, GVariant *params) {
    g_dbus_connection_call(conn,
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.ScreenCast",
        method, params, NULL, G_DBUS_CALL_FLAGS_NONE, 30000, NULL, NULL, NULL);
}

static gboolean on_timeout(gpointer data) {
    (void)data;
    printf("TIMEOUT\n");
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static const char *session_handle_from(GVariant *results) {
    static char buf[512];
    const char *s = NULL;
    if (!g_variant_lookup(results, "session_handle", "&s", &s))
        return NULL;
    snprintf(buf, sizeof buf, "%s", s);
    return buf;
}

static void call_select_sources(void) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(token));
    g_variant_builder_add(&b, "{sv}", "types", g_variant_new_uint32(1));
    g_variant_builder_add(&b, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&b, "{sv}", "cursor_mode", g_variant_new_uint32(2));
    call_method("SelectSources",
        g_variant_new("(oa{sv})", session, &b));
}

static void call_start(void) {
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string(token));
    call_method("Start",
        g_variant_new("(osa{sv})", session, "", &b));
}

static void call_open_remote(void) {
    GVariantBuilder b;
    GVariant *ret;
    GError *err = NULL;
    GUnixFDList *fds = NULL;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    ret = g_dbus_connection_call_with_unix_fd_list_sync(conn,
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.ScreenCast",
        "OpenPipeWireRemote",
        g_variant_new("(oa{sv})", session, &b),
        NULL, G_DBUS_CALL_FLAGS_NONE, 30000, NULL, &fds, NULL, &err);
    if (!ret) {
        printf("OpenPipeWireRemote failed: %s\n", err ? err->message : "?");
        g_main_loop_quit(loop);
        return;
    }
    gint32 idx = -1;
    g_variant_get(ret, "(h)", &idx);
    int fd = fds ? g_unix_fd_list_get(fds, idx, NULL) : -1;
    printf("remote fd=%d\n", fd);
    if (fd >= 0) close(fd);
    g_main_loop_quit(loop);
}

static void on_response(GDBusConnection *c, const char *sender, const char *obj,
                        const char *iface, const char *sig, GVariant *params,
                        gpointer ud) {
    guint32 resp;
    GVariant *results;
    (void)c; (void)sender; (void)iface; (void)sig; (void)ud;
    g_variant_get(params, "(u@a{sv})", &resp, &results);
    printf("[%s] response code=%u\n", obj, resp);
    if (resp != 0) {
        printf("DENIED (code %u)\n", resp);
        g_main_loop_quit(loop);
        g_variant_unref(results);
        return;
    }
    if (state == 0) {
        const char *sh = session_handle_from(results);
        if (!sh) { printf("no session_handle\n"); g_main_loop_quit(loop); }
        else {
            snprintf(session, sizeof session, "%s", sh);
            printf("session=%s\n", session);
            state = 1;
            next_token();
            call_select_sources();
        }
    } else if (state == 1) {
        state = 2;
        next_token();
        call_start();
    } else if (state == 2) {
        GVariant *streams = NULL;
        g_variant_lookup(results, "streams", "@a(ua{sv})", &streams);
        if (streams) {
            gsize n = g_variant_n_children(streams);
            printf("streams=%zu\n", n);
            for (gsize i = 0; i < n; i++) {
                GVariant *e = g_variant_get_child_value(streams, i);
                guint32 node;
                GVariant *props;
                g_variant_get(e, "(u@a{sv})", &node, &props);
                printf("stream node=%u\n", node);
                g_variant_unref(props);
                g_variant_unref(e);
            }
            g_variant_unref(streams);
            state = 3;
            call_open_remote();
        } else {
            printf("no streams in Start response\n");
            g_main_loop_quit(loop);
        }
    }
    g_variant_unref(results);
}

int main(void) {
    GError *err = NULL;
    conn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!conn) {
        printf("bus: %s\n", err ? err->message : "?");
        return 1;
    }
    loop = g_main_loop_new(NULL, FALSE);
    g_dbus_connection_signal_subscribe(conn,
        "org.freedesktop.portal.Desktop",
        "org.freedesktop.portal.Request", "Response",
        NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_response, NULL, NULL);
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "handle_token", g_variant_new_string("pd0"));
    g_variant_builder_add(&b, "{sv}", "session_handle_token", g_variant_new_string("pdsess"));
    state = 0;
    call_method("CreateSession", g_variant_new("(a{sv})", &b));
    guint t = g_timeout_add_seconds(30, on_timeout, NULL);
    g_main_loop_run(loop);
    g_source_remove(t);
    return 0;
}
