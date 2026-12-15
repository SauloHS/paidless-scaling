#include <X11/Xlib.h>
#include <xcb/xcb.h>
#include <stdio.h>
extern void *XGetXCBConnection(Display *);
typedef struct { unsigned int sequence; } ck_t;
typedef struct { uint8_t response_type; uint8_t pad0; uint16_t sequence; uint32_t length;
  uint32_t major_version, minor_version; } qv_reply_t;
extern ck_t xcb_dri3_query_version(xcb_connection_t*, uint32_t, uint32_t);
extern qv_reply_t* xcb_dri3_query_version_reply(xcb_connection_t*, ck_t, xcb_generic_error_t**);
int main(void){
    Display*d=XOpenDisplay(NULL); xcb_connection_t*c=XGetXCBConnection(d);
    ck_t ck=xcb_dri3_query_version(c,1,2); xcb_generic_error_t*e=0;
    qv_reply_t*r=xcb_dri3_query_version_reply(c,ck,&e);
    printf("DRI3 version: %s %u.%u err=%d\n", r&&!e?"ok":"fail", r?r->major_version:0, r?r->minor_version:0, e?e->error_code:0);
    /* also check Present and X-Shm extensions via xcb */
    return 0;
}
