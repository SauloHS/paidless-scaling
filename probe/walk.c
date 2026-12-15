#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static Window findclient(Display*d,Window w,int depth){
    XWindowAttributes wa; if(!XGetWindowAttributes(d,w,&wa))return 0;
    Window r,p,*k;unsigned n;
    if(XQueryTree(d,w,&r,&p,&k,&n)&&n){
        Window best=0;
        for(unsigned i=0;i<n;i++){XWindowAttributes cw; if(!XGetWindowAttributes(d,k[i],&cw))continue; if(cw.width>50&&cw.height>50) best=k[i]; }
        XFree(k);
        if(best) return best;
    }
    return w;
}
int main(int argc,char**argv){Display*d=XOpenDisplay(NULL); Window w=strtoul(argv[1],0,16);
    Window c=findclient(d,w,0); XWindowAttributes wa; XGetWindowAttributes(d,c,&wa);
    printf("client=0x%lx %dx%d\n",c,wa.width,wa.height);
    return 0;}
