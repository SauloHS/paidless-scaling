#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#include <GL/glx.h>
#include <GL/glxext.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void){
    Display *d = XOpenDisplay(NULL);
    if(!d){ printf("FAIL no display\n"); return 1; }
    int ev,er; int maj,min;
    printf("composite: %d ver=%d.%d\n", XCompositeQueryExtension(d,&ev,&er), 0,0);
    XCompositeQueryVersion(d,&maj,&min); printf("composite version %d.%d\n", maj,min);

    /* glx */
    int ga[] = {GLX_RGBA, GLX_DOUBLEBUFFER, None};
    XVisualInfo *vi = glXChooseVisual(d, DefaultScreen(d), ga);
    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    Window root = RootWindow(d, vi->screen);
    XSetWindowAttributes a = {.colormap=XCreateColormap(d,root,vi->visual,AllocNone), .background_pixel=0, .override_redirect=True};
    Window w = XCreateWindow(d,root,0,0,320,240,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWOverrideRedirect,&a);
    XMapWindow(d, w); XSync(d, False);
    glXMakeCurrent(d, w, ctx);
    const char *gx = glXQueryExtensionsString(d, DefaultScreen(d));
    printf("GLX_EXT_texture_from_pixmap: %s\n", (gx&&strstr(gx,"GLX_EXT_texture_from_pixmap"))?"yes":"NO");
    printf("GLX_EXT_swap_control: %s\n", (gx&&strstr(gx,"GLX_EXT_swap_control"))?"yes":"NO");
    printf("GLX_MESA_swap_control: %s\n", (gx&&strstr(gx,"GLX_MESA_swap_control"))?"yes":"NO");

    /* composite capture of our own window */
    XCompositeRedirectWindow(d, w, CompositeRedirectAutomatic);
    Pixmap pm = XCompositeNameWindowPixmap(d, w);
    printf("name-window-pixmap=%lu\n", (unsigned long)pm);
    XImage *img = XGetImage(d, w, 0,0, 64,64, AllPlanes, ZPixmap);
    printf("xgetimage=%p bpp=%d\n", (void*)img, img?img->bits_per_pixel:0);
    if(img) XDestroyImage(img);

    /* XFixes cursor */
    int fev,fer; printf("xfixes=%d\n", XFixesQueryExtension(d,&fev,&fer));
    XFixesCursorImage *ci = XFixesGetCursorImage(d);
    printf("cursor img=%p %dx%d xhot=%d yhot=%d\n", (void*)ci, ci?ci->width:0, ci?ci->height:0, ci?ci->xhot:0, ci?ci->yhot:0);
    if(ci) XFree(ci);

    /* randr monitors */
    XRRScreenResources *res = XRRGetScreenResourcesCurrent(d, root);
    printf("monitors=%d\n", res?res->noutput:0);
    if(res){
        for(int i=0;i<res->nmode && i<3;i++){
            XRRModeInfo *m=&res->modes[i];
            printf("  mode %s %ux%u\n", m->name, m->width, m->height);
        }
    }

    /* OR fullscreen window accepted? */
    Window ov = XCreateWindow(d,root,0,0,1920,1080,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWOverrideRedirect,&a);
    XMapWindow(d,ov); XSync(d,False);
    XWindowAttributes wa; XGetWindowAttributes(d,ov,&wa);
    printf("overlay geom %dx%d mapped=%d\n", wa.width, wa.height, wa.map_state);
    XMoveResizeWindow(d,ov,0,0,1920,1080); XSync(d,False);
    XGetWindowAttributes(d,ov,&wa);
    printf("overlay-after-move %dx%d map=%d\n", wa.width, wa.height, wa.map_state);
    sleep(1);
    XDestroyWindow(d,ov); XDestroyWindow(d,w); XSync(d,False);
    XCloseDisplay(d);
    return 0;
}
