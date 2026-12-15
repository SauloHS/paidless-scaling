#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc,char**argv){ Display*d=XOpenDisplay(NULL);
    Window w=strtoul(argv[1],0,16);
    XCompositeRedirectWindow(d,w,CompositeRedirectAutomatic); XSync(d,False);
    Pixmap pm=XCompositeNameWindowPixmap(d,w); XSync(d,False);
    XImage*im=XGetImage(d,pm,0,0,200,150,AllPlanes,ZPixmap);
    if(!im){printf("nil image\n");return 1;}
    int nz=0,tot=0; unsigned long sums=0;
    for(int y=0;y<150;y+=5)for(int x=0;x<200;x+=5){ unsigned long px=XGetPixel(im,x,y); sums+=px; tot++; if(px) nz++; }
    printf("pixmap %ux%u sampled %d non-zero %d avg=0x%lx\n",im->width,im->height,tot,nz,sums/tot);
    XDestroyImage(im);
    /* also read the window drawable directly for comparison */
    XImage*i2=XGetImage(d,w,0,0,200,150,AllPlanes,ZPixmap);
    if(i2){ int nz2=0; for(int y=0;y<150;y+=5)for(int x=0;x<200;x+=5) if(XGetPixel(i2,x,y)) nz2++;
      printf("window direct non-zero %d\n",nz2); XDestroyImage(i2);} 
    return 0; }
