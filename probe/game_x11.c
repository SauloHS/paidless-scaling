#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <math.h>
int main(int argc,char**argv){
    int W=argc>2?atoi(argv[2]):640,H=argc>3?atoi(argv[3]):360;
    Display*d=XOpenDisplay(NULL); int s=DefaultScreen(d);
    Window w=XCreateSimpleWindow(d,RootWindow(d,s),50,50,W,H,0,0,0);
    XStoreName(d,w,argc>1?argv[1]:"GameX11");
    XMapWindow(d,w); XSync(d,False);
    GC gc=XCreateGC(d,w,0,0);
    printf("%dx%d\n",W,H); fflush(stdout);
    for(int t=0;;t++){
        while(XPending(d)){XEvent e;XNextEvent(d,&e);if(e.type==KeyPress){KeySym k=XLookupKeysym(&e.xkey,0);if(k==XK_Escape||k==XK_q)return 0;}}
        XSetForeground(d,gc,0x141a29); XFillRectangle(d,w,gc,0,0,W,H);
        int cs=W/32;
        for(int y=0;y<H;y+=cs)for(int x=0;x<W;x+=cs){XSetForeground(d,gc,((x/cs)+(y/cs))&1?0xd9d9e6:0x1f1f2e);XFillRectangle(d,w,gc,x,y,cs,cs);}
        XSetForeground(d,gc,0xff3333); XFillRectangle(d,w,gc,W*55/100,H*10/100,W*40/100,H*70/100);
        XSetForeground(d,gc,0x3399ff); XFillRectangle(d,w,gc,W*55/100,H*10/100,W*40/100,H*40/100);
        int sx=(int)(W*0.5+cosf(t*0.05)*W*0.3), sy=(int)(H*0.5+sinf(t*0.05)*H*0.3);
        XSetForeground(d,gc,0xffff1a); XFillRectangle(d,w,gc,sx,sy,W/16,W/16);
        XFlush(d); usleep(16000);
    }
}
