#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xcomposite.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc,char**argv){
    Display*d=XOpenDisplay(NULL); int s=DefaultScreen(d);
    Window w=strtoul(argv[1],0,16);
    XWindowAttributes wa; XGetWindowAttributes(d,w,&wa);
    printf("window %dx%d\n",wa.width,wa.height);
    XImage*im=XShmCreateImage(d,DefaultVisual(d,s),24,ZPixmap,NULL,&(XShmSegmentInfo){0},wa.width,wa.height);
    printf("shm create image: %p\n",(void*)im);
    /* simpler: just use XGetImage on the window (non-shm) to prove content */
    XImage*x=XGetImage(d,w,0,0,wa.width,wa.height,AllPlanes,ZPixmap);
    if(!x){printf("XGetImage nil\n");return 1;}
    int nz=0,tot=0; unsigned long samp[20]={0}; int ns=0;
    for(int y=0;y<wa.height;y+=11)for(int xx=0;xx<wa.width;xx+=11){unsigned long p=XGetPixel(x,xx,y);tot++;if(p&0xffffff)nz++; if(ns<20)samp[ns++]=p;}
    printf("XGetImage window non-zero %d/%d first pixels:",nz,tot);
    for(int i=0;i<8;i++)printf(" 0x%lx",samp[i]);
    printf("\n");
    return 0;
}
