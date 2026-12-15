#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "keylog: no DISPLAY\n"); return 1; }
    int s = DefaultScreen(d);
    XSetWindowAttributes sa = { .override_redirect = True, .background_pixel = 0x101010 };
    Window w = XCreateWindow(d, RootWindow(d, s), 0, 0, 320, 180, 0,
                             DefaultDepth(d, s), InputOutput, DefaultVisual(d, s),
                             CWOverrideRedirect | CWBackPixel, &sa);
    XSelectInput(d, w, KeyPressMask | KeyReleaseMask | ButtonPressMask |
                       ButtonReleaseMask | PointerMotionMask | StructureNotifyMask);
    XMapRaised(d, w);
    XSetInputFocus(d, w, RevertToParent, CurrentTime);
    XSync(d, False);
    FILE *f = fopen("/tmp/nestedkeys.txt", "w");
    if (!f) return 1;
    int n = 0;
    for (int i = 0; i < 800; i++) {
        while (XPending(d)) {
            XEvent ev;
            XNextEvent(d, &ev);
            if (ev.type == KeyPress) {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                fprintf(f, "key %u %lu\n", ev.xkey.keycode, (unsigned long)ks);
                fflush(f);
                if (++n >= 8) { fclose(f); return 0; }
            } else if (ev.type == ButtonPress) {
                fprintf(f, "button %u at %d,%d\n", ev.xbutton.button,
                        ev.xbutton.x, ev.xbutton.y);
                fflush(f);
            } else if (ev.type == MotionNotify) {
                if (n == 0)
                    fprintf(f, "motion %d,%d\n", ev.xmotion.x, ev.xmotion.y);
                fflush(f);
            }
        }
        usleep(10000);
    }
    fclose(f);
    return 0;
}
