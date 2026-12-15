#include "paidless.h"
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* XComposite-based zero-copy capture of an arbitrary X11 window.
   The window is redirected so it keeps rendering into an offscreen pixmap
   we bind as a GL texture. */

static PFNGLXBINDTEXIMAGEEXTPROC get_bind(void)
{
    return (PFNGLXBINDTEXIMAGEEXTPROC)glXGetProcAddressARB((const GLubyte *)"glXBindTexImageEXT");
}
static PFNGLXRELEASETEXIMAGEEXTPROC get_release(void)
{
    return (PFNGLXRELEASETEXIMAGEEXTPROC)glXGetProcAddressARB((const GLubyte *)"glXReleaseTexImageEXT");
}

/* If the selected window is a WM frame or container, drill down to the
   largest visible descendant — that's where the app actually paints. */
Window resolve_window(Window target)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return target;
    Window cur = target;
    for (int depth = 0; depth < 4; depth++) {
        Window r, p, *kids = NULL;
        unsigned n = 0;
        if (!XQueryTree(dpy, cur, &r, &p, &kids, &n) || n == 0) { if (kids) XFree(kids); break; }
        Window best = 0;
        unsigned best_area = 0;
        for (unsigned i = 0; i < n; i++) {
            XWindowAttributes wa;
            if (!XGetWindowAttributes(dpy, kids[i], &wa)) continue;
            if (wa.map_state != IsViewable || wa.class == InputOnly) continue;
            unsigned area = (unsigned)wa.width * (unsigned)wa.height;
            if (area > best_area) { best_area = area; best = kids[i]; }
        }
        XFree(kids);
        if (!best) break;
        XWindowAttributes bwa, cwa;
        XGetWindowAttributes(dpy, best, &bwa);
        XGetWindowAttributes(dpy, cur, &cwa);
        /* stop when the child no longer meaningfully fills the parent */
        if (best_area * 100 < (unsigned)cwa.width * (unsigned)cwa.height * 80) break;
        cur = best;
    }
    XCloseDisplay(dpy);
    return cur;
}

static void release_texture(app *a)
{
    if (!a->dpy) return;
    PFNGLXRELEASETEXIMAGEEXTPROC rel = get_release();
    if (a->tex_bound && rel && a->glx_pixmap) {
        glBindTexture(GL_TEXTURE_2D, a->tex_src);
        rel(a->dpy, a->glx_pixmap, GLX_FRONT_EXT);
        a->tex_bound = false;
    }
    if (a->glx_pixmap) { glXDestroyPixmap(a->dpy, a->glx_pixmap); a->glx_pixmap = 0; }
    if (a->game_pixmap) { XFreePixmap(a->dpy, a->game_pixmap); a->game_pixmap = 0; }
}

/* Build a fresh pixmap + GLXPixmap from the redirected window and bind it. */
static bool bind_pixmap(app *a)
{
    XWindowAttributes wa;
    if (!XGetWindowAttributes(a->dpy, a->game, &wa)) return false;
    int w = wa.width, h = wa.height;
    if (w <= 0 || h <= 0) return false;

    a->game_pixmap = XCompositeNameWindowPixmap(a->dpy, a->game);
    if (!a->game_pixmap) { fprintf(stderr, "NameWindowPixmap failed\n"); return false; }

    int pattr[] = {
        GLX_TEXTURE_TARGET_EXT, GLX_TEXTURE_2D_EXT,
        GLX_TEXTURE_FORMAT_EXT, GLX_TEXTURE_FORMAT_RGBA_EXT,
        None
    };
    a->glx_pixmap = glXCreatePixmap(a->dpy, a->fbcfg, a->game_pixmap, pattr);
    if (!a->glx_pixmap) { fprintf(stderr, "glXCreatePixmap failed\n"); return false; }

    PFNGLXBINDTEXIMAGEEXTPROC bind = get_bind();
    if (!bind) { fprintf(stderr, "glXBindTexImageEXT missing\n"); return false; }

    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    bind(a->dpy, a->glx_pixmap, GLX_FRONT_EXT, NULL);
    a->tex_bound = true;

    GLint tw = 0, th = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &tw);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &th);
    a->cap_w = tw > 0 ? tw : w;
    a->cap_h = th > 0 ? th : h;
    return true;
}

bool capture_attach(app *a, Window game)
{
    XWindowAttributes wa;
    if (!game || !XGetWindowAttributes(a->dpy, game, &wa)) return false;

    a->game = game;
    if (!a->redirected) {
        XCompositeRedirectWindow(a->dpy, game, CompositeRedirectAutomatic);
        a->redirected = true;
        XSync(a->dpy, False);
    }
    return bind_pixmap(a);
}

bool capture_update(app *a)
{
    if (a->cap_backend == CAP_PORTAL) return portal_poll(a);
    if (a->cap_backend == CAP_NESTED) return nested_poll(a);
    if (!a->game) return false;
    XWindowAttributes wa;
    if (!XGetWindowAttributes(a->dpy, a->game, &wa)) return false;

    /* (re)attach if the window changed size */
    if (wa.width != a->cap_w || wa.height != a->cap_h) {
        release_texture(a);
        return bind_pixmap(a);
    }
    /* same size: re-bind the front buffer so we always see current content */
    PFNGLXBINDTEXIMAGEEXTPROC bind = get_bind();
    if (bind && a->glx_pixmap) {
        glBindTexture(GL_TEXTURE_2D, a->tex_src);
        bind(a->dpy, a->glx_pixmap, GLX_FRONT_EXT, NULL);
    }
    return true;
}

bool capture_bind_texture(app *a)
{
    if (a->cap_backend == CAP_PORTAL) return portal_upload(a);
    if (a->cap_backend == CAP_NESTED) return nested_upload(a);
    PFNGLXBINDTEXIMAGEEXTPROC bind = get_bind();
    if (!bind || !a->glx_pixmap) return false;
    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    bind(a->dpy, a->glx_pixmap, GLX_FRONT_EXT, NULL);
    return true;
}

/* Under rootless Xwayland a GLX window's X pixmap reads back black, so we
   probe a sparse grid before committing to the XComposite backend. */
bool capture_source_black(app *a)
{
    if (!a->game_pixmap || a->cap_w <= 0 || a->cap_h <= 0) return true;
    XImage *img = XGetImage(a->dpy, a->game_pixmap, 0, 0,
                            (unsigned)a->cap_w, (unsigned)a->cap_h,
                            AllPlanes, ZPixmap);
    if (!img) return true;
    int sx = a->cap_w / 16, sy = a->cap_h / 9;
    if (sx < 1) sx = 1;
    if (sy < 1) sy = 1;
    long lit = 0, total = 0;
    for (int y = 0; y < a->cap_h; y += sy) {
        for (int x = 0; x < a->cap_w; x += sx) {
            if (XGetPixel(img, x, y) & 0x00ffffffUL) lit++;
            total++;
        }
    }
    XDestroyImage(img);
    return total > 0 && lit == 0;
}

void capture_detach(app *a)
{
    if (a->cap_backend == CAP_PORTAL) {
        portal_stop(a);
        a->game = 0;
        a->cap_w = a->cap_h = 0;
        return;
    }
    if (a->cap_backend == CAP_NESTED) {
        nested_stop(a);
        a->game = 0;
        a->cap_w = a->cap_h = 0;
        return;
    }
    release_texture(a);
    if (a->redirected && a->game) {
        XCompositeUnredirectWindow(a->dpy, a->game, CompositeRedirectAutomatic);
        a->redirected = false;
    }
    a->game = 0;
    a->cap_w = a->cap_h = 0;
}
