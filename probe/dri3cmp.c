#include <X11/Xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <xcb/xcb.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
extern void *XGetXCBConnection(Display *);
typedef struct { unsigned int sequence; } ck_t;
typedef struct { uint8_t response_type; uint8_t nfd; uint16_t sequence; uint32_t length;
    uint32_t width,height,stride,depth,bpp; uint32_t pad[4]; } bfp_reply_t;
extern ck_t xcb_dri3_buffer_from_pixmap(xcb_connection_t*, uint32_t);
extern bfp_reply_t* xcb_dri3_buffer_from_pixmap_reply(xcb_connection_t*, ck_t, xcb_generic_error_t**);
extern int* xcb_dri3_buffer_from_pixmap_reply_fds(bfp_reply_t*);
int main(void){
    Display*d=XOpenDisplay(NULL); xcb_connection_t*c=XGetXCBConnection(d); int s=DefaultScreen(d);
    Window w=XCreateSimpleWindow(d,RootWindow(d,s),0,0,200,200,0,0,0); XMapWindow(d,w); XSync(d,False);
    XCompositeRedirectWindow(d,w,CompositeRedirectAutomatic); XSync(d,False);
    XSync(d,False);
    /* XCompositeNameWindowPixmap can error if window not redirected; try anyway */
    Pixmap pm=0;
    xcb_generic_error_t*e=0;
    ck_t ck; bfp_reply_t*r;
    XSync(d,False);
    /* plain pixmap first */
    Pixmap p2=XCreatePixmap(d,RootWindow(d,s),200,200,24); XSync(d,False);
    ck=xcb_dri3_buffer_from_pixmap(c,(uint32_t)p2); e=0;
    r=xcb_dri3_buffer_from_pixmap_reply(c,ck,&e);
    printf("plain pixmap BufferFromPixmap: %s err=%d\n", r&&!e?"ok":"fail", e?e->error_code:0);
    return 0;
}
