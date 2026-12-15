#include <X11/Xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <xcb/xcb.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/dma-buf.h>
#include <errno.h>
#include <string.h>
extern void *XGetXCBConnection(Display *);
typedef struct { unsigned int sequence; } ck_t;
typedef struct { uint8_t response_type; uint8_t nfd; uint16_t sequence; uint32_t length;
    uint32_t width,height,stride,depth,bpp; uint32_t pad[4]; } bfp_reply_t;
extern ck_t xcb_dri3_buffer_from_pixmap(xcb_connection_t*, uint32_t);
extern bfp_reply_t* xcb_dri3_buffer_from_pixmap_reply(xcb_connection_t*, ck_t, xcb_generic_error_t**);
extern int* xcb_dri3_buffer_from_pixmap_reply_fds(bfp_reply_t*);
int main(int argc,char**argv){
    Display*d=XOpenDisplay(NULL); xcb_connection_t*c=XGetXCBConnection(d);
    Window w=strtoul(argv[1],0,16);
    XCompositeRedirectWindow(d,w,CompositeRedirectAutomatic); XSync(d,False);
    Pixmap pm=XCompositeNameWindowPixmap(d,w); XSync(d,False);
    ck_t ck=xcb_dri3_buffer_from_pixmap(c,(uint32_t)pm); xcb_generic_error_t*e=0;
    bfp_reply_t*r=xcb_dri3_buffer_from_pixmap_reply(c,ck,&e);
    if(!r||e){printf("BufferFromPixmap fail err=%d (1.0 request on 1.2 server)\n", e?e->error_code:-1);return 1;}
    int*fds=xcb_dri3_buffer_from_pixmap_reply_fds(r);
    int fd=fds[0];
    printf("dmabuf fd=%d %ux%u stride=%u\n",fd,r->width,r->height,r->stride);
    struct dma_buf_sync sync={.flags=DMA_BUF_SYNC_START|DMA_BUF_SYNC_READ};
    ioctl(fd,DMA_BUF_IOCTL_SYNC,&sync);
    size_t sz=(size_t)r->stride*r->height;
    void*m=mmap(NULL,sz,PROT_READ,MAP_SHARED,fd,0);
    if(m==MAP_FAILED){printf("mmap fail: %s\n",strerror(errno));return 1;}
    unsigned char*p=m; int nz=0,tot=0; unsigned char samples[8]={0};
    for(unsigned y=0;y<r->height;y+=13)for(unsigned x=0;x<r->width;x+=13){tot++;unsigned o=y*r->stride+x*4; if(p[o]|p[o+1]|p[o+2])nz++;}
    printf("dmabuf non-zero %d/%d\n",nz,tot);
    /* print a few pixels */
    for(int i=0;i<6;i++){unsigned x=r->width*i/6,y=r->height/2;unsigned o=y*r->stride+x*4;printf("  (%u,%u) BGR=%u,%u,%u\n",x,y,p[o],p[o+1],p[o+2]);}
    sync.flags=DMA_BUF_SYNC_END|DMA_BUF_SYNC_READ; ioctl(fd,DMA_BUF_IOCTL_SYNC,&sync);
    return 0;
}
