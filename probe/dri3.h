#ifndef PD_DRI3_H
#define PD_DRI3_H
#include <xcb/xcb.h>
#include <stdint.h>

/* Minimal hand-written DRI3 client protocol (wire format is stable).
   Used by pixel grids that need dmabuf export of a pixmap. */

typedef struct {
    xcb_connection_t *conn;
    uint8_t opcode;   /* major opcode for DRI3 */
} pd_dri3_t;

typedef struct {
    uint8_t  nfd;
    uint8_t  pad0;
    uint16_t pad1;
    uint32_t width, height, stride, depth, bpp;
    uint32_t pad2[4];   /* offsets (DRI3 v1.2) */
} pd_dri3_buffer_from_pixmap_reply_t;

static inline int pd_dri3_init(pd_dri3_t *d, xcb_connection_t *c)
{
    xcb_generic_error_t *err = NULL;
    xcb_query_extension_cookie_t ck = xcb_query_extension(c, 4, "DRI3");
    xcb_query_extension_reply_t *rep = xcb_query_extension_reply(c, ck, &err);
    if (!rep || !rep->present || err) { if (rep) free(rep); return -1; }
    d->conn = c;
    d->opcode = rep->major_opcode;
    free(rep);
    return 0;
}
#endif
