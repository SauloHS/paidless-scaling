#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
int main(int argc, char **argv) {
    Display *d = XOpenDisplay(argv[1] ? argv[1] : ":0");
    if (!d) { printf("no display\n"); return 1; }
    int s = DefaultScreen(d);
    Window root = RootWindow(d, s);
    /* launch game */
    pid_t pid = fork();
    if (pid == 0) {
        char *a2[] = { "./probe/game_glx", "T", "640", "360", NULL };
        execv("./probe/game_glx", a2);
        _exit(127);
    }
    usleep(700000); /* let it map */
    /* find the game window: root children with name T */
    Window r, p, *kids = NULL; unsigned n = 0;
    Window win = 0;
    if (XQueryTree(d, root, &r, &p, &kids, &n) && kids) {
        for (unsigned i = 0; i < n; i++) {
            char *nm = NULL;
            XFetchName(d, kids[i], &nm);
            if (nm && !strcmp(nm, "T")) { win = kids[i]; XFree(nm); break; }
            if (nm) XFree(nm);
        }
        XFree(kids);
    }
    if (!win) { printf("game window not found\n"); kill(pid, SIGTERM); return 1; }
    int x, y; unsigned w, h, bw, dep;
    XGetGeometry(d, win, &r, &x, &y, &w, &h, &bw, &dep);
    printf("window %lx at %d,%d %ux%u\n", (unsigned long)win, x, y, w, h);
    static unsigned char a[640*360*4], b[640*360*4];
    XImage *i1 = XGetImage(d, root, x, y, w < 640 ? w : 640, h < 360 ? h : 360, ~0u, ZPixmap);
    memcpy(a, i1->data, 640*360*4);
    XDestroyImage(i1);
    sleep(1);
    XImage *i2 = XGetImage(d, root, x, y, w < 640 ? w : 640, h < 360 ? h : 360, ~0u, ZPixmap);
    memcpy(b, i2->data, 640*360*4);
    XDestroyImage(i2);
    int diff = 0;
    for (int i = 0; i < 640*360*4; i++) if (a[i] != b[i]) diff++;
    printf("changed bytes over 1s: %d (animated if > 0)\n", diff);
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    return 0;
}
