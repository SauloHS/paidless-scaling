#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static unsigned frame;

static void paint(Display *d, Window w, XImage *img, Visual *vis, int ww, int hh)
{
    unsigned char *row = (unsigned char *)img->data;
    for (int y = 0; y < hh; y++) {
        unsigned *px = (unsigned *)(row + (size_t)y * img->bytes_per_line);
        for (int x = 0; x < ww; x++) {
            int r = (x * 255 / (ww ? ww : 1) + frame * 3) & 255;
            int g = (y * 255 / (hh ? hh : 1) + frame * 5) & 255;
            int b = ((x + y) * 2 + frame * 7) & 255;
            unsigned long v = ((unsigned long)r << 16) | ((unsigned long)g << 8) | (unsigned long)b;
            px[x] = (unsigned)v;
        }
    }
    (void)vis;
    XPutImage(d, w, DefaultGC(d, DefaultScreen(d)), img, 0, 0, 0, 0, ww, hh);
}

int main(int argc, char **argv)
{
    int w = argc > 1 ? atoi(argv[1]) : 640;
    int h = argc > 2 ? atoi(argv[2]) : 360;
    Display *d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "x11_pattern: no DISPLAY\n"); return 1; }
    int s = DefaultScreen(d);
    Window root = RootWindow(d, s);
    XSetWindowAttributes sa = { .override_redirect = True, .background_pixel = 0x202020 };
    Window win = XCreateWindow(d, root, 0, 0, (unsigned)w, (unsigned)h, 0,
                               DefaultDepth(d, s), InputOutput, DefaultVisual(d, s),
                               CWOverrideRedirect | CWBackPixel, &sa);
    XStoreName(d, win, "NestedTest");
    XMapRaised(d, win);
    XSync(d, False);

    XImage *img = XCreateImage(d, DefaultVisual(d, s), DefaultDepth(d, s), ZPixmap, 0,
                               NULL, (unsigned)w, (unsigned)h, 32, 0);
    if (!img) return 1;
    img->data = malloc((size_t)img->bytes_per_line * h);
    if (!img->data) return 1;

    for (;;) {
        paint(d, win, img, DefaultVisual(d, s), w, h);
        XFlush(d);
        frame++;
        usleep(16000);
    }
    return 0;
}
