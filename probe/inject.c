#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "inject: no DISPLAY\n"); return 1; }
    int ev, er, maj, min;
    if (!XTestQueryExtension(d, &ev, &er, &maj, &min)) {
        fprintf(stderr, "inject: no XTEST\n");
        return 1;
    }
    int scr = DefaultScreen(d);
    if (argc > 1 && !strcmp(argv[1], "move")) {
        int x = atoi(argv[2]), y = atoi(argv[3]);
        XTestFakeMotionEvent(d, scr, x, y, CurrentTime);
        XFlush(d);
        usleep(100000);
        XTestFakeButtonEvent(d, 1, True, CurrentTime);
        XTestFakeButtonEvent(d, 1, False, CurrentTime);
        XFlush(d);
        return 0;
    }
    for (int i = 1; i < argc; i++) {
        KeySym ks = XStringToKeysym(argv[i]);
        if (ks == NoSymbol && strlen(argv[i]) == 1) ks = (KeySym)(unsigned char)argv[i][0];
        KeyCode kc = XKeysymToKeycode(d, ks);
        if (!kc) { fprintf(stderr, "inject: no keycode for %s\n", argv[i]); continue; }
        XTestFakeKeyEvent(d, kc, True, CurrentTime);
        XFlush(d);
        usleep(30000);
        XTestFakeKeyEvent(d, kc, False, CurrentTime);
        XFlush(d);
        usleep(30000);
    }
    return 0;
}
