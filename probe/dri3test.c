#include <X11/Xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <xcb/xcb.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
extern void *XGetXCBConnection(Display *);
/* xcb-dri3 external declarations (libxcb-dri3.so.0) */
typedef xcb_query_extension_reply_t xqe;
typedef struct { xcb_query_extension_reply_t major_version, minor_version; } dummy_t;
typedef struct { unsigned int sequence; } ck_t;
typedef struct {
    uint8_t response_type; uint8_t nfd; uint16_t sequence;
    uint32_t length; uint32_t width, height, stride, depth, bpp;
    uint32_t pad[4];
} bfp_reply_t;
extern ck_t xcb_dri3_buffer_from_pixmap(xcb_connection_t*, uint32_t pixmap);
extern bfp_reply_t* xcb_dri3_buffer_from_pixmap_reply(xcb_connection_t*, ck_t, xcb_generic_error_t**);
extern int* xcb_dri3_buffer_from_pixmap_reply_fds(bfp_reply_t*);

int main(int argc,char**argv){
    Display*d=XOpenDisplay(NULL); xcb_connection_t*c=XGetXCBConnection(d);
    Window w=strtoul(argv[1],0,16);
    XCompositeRedirectWindow(d,w,CompositeRedirectAutomatic); XSync(d,False);
    Pixmap pm=XCompositeNameWindowPixmap(d,w); XSync(d,False);
    printf("pixmap=0x%lx\n",pm);
    ck_t ck=xcb_dri3_buffer_from_pixmap(c,(uint32_t)pm);
    xcb_generic_error_t*err=0;
    bfp_reply_t*r=xcb_dri3_buffer_from_pixmap_reply(c,ck,&err);
    if(!r||err){printf("FAIL err=%d\n",err?err->error_code:-1);return 1;}
    int*fds=xcb_dri3_buffer_from_pixmap_reply_fds(r);
    printf("OK %ux%u stride=%u depth=%u bpp=%u nfd=%u fd=%d\n",r->width,r->height,r->stride,r->depth,r->bpp,r->nfd,fds?fds[0]:-1);
    return 0;
}
