#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc,char**argv){
    Display*d=XOpenDisplay(NULL);
    Window w=strtoul(argv[1],0,16);
    XWindowAttributes wa; XGetWindowAttributes(d,w,&wa);
    XImage*x=XGetImage(d,w,0,0,wa.width,wa.height,AllPlanes,ZPixmap);
    if(!x){printf("nil\n");return 1;}
    /* sample center vs corners */
    for(int i=0;i<5;i++){int px=wa.width*i/5, py=wa.height/2; printf("(%d,%d)=0x%lx ",px,py,XGetPixel(x,px,py));}
    printf("\n");
    /* dump to pam */
    FILE*f=fopen(argv[2],"wb"); fprintf(f,"P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",x->width,x->height);
    for(int y=0;y<x->height;y++)for(int xx=0;xx<x->width;xx++){unsigned long p=XGetPixel(x,xx,y);fputc((p>>16)&0xff,f);fputc((p>>8)&0xff,f);fputc(p&0xff,f);fputc(255,f);}
    fclose(f); printf("wrote %s\n",argv[2]);
    return 0;
}
