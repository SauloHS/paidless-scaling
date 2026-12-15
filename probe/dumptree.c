#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
int main(void){ Display*d=XOpenDisplay(NULL); int s=DefaultScreen(d);
  Window root=RootWindow(d,s);
  Window r,p,*k; unsigned n; XQueryTree(d,root,&r,&p,&k,&n);
  for(unsigned i=0;i<n;i++){ XWindowAttributes wa; if(!XGetWindowAttributes(d,k[i],&wa))continue; if(wa.map_state!=IsViewable)continue;
    char*nm=NULL; if(XFetchName(d,k[i],&nm)&&nm&&strstr(nm,"Paidless")){ int rx,ry; Window c; XTranslateCoordinates(d,k[i],root,0,0,&rx,&ry,&c);
      printf("frame 0x%lx at screen %d,%d size %dx%d\n",k[i],rx,ry,wa.width,wa.height);
      Window rr,pp,*kk; unsigned nn; XQueryTree(d,k[i],&rr,&pp,&kk,&nn);
      for(unsigned j=0;j<nn;j++){XWindowAttributes cw;XGetWindowAttributes(d,kk[j],&cw);int cx,cy;Window cc;XTranslateCoordinates(d,kk[j],root,0,0,&cx,&cy,&cc); printf("  child 0x%lx at %d,%d %dx%d\n",kk[j],cx,cy,cw.width,cw.height);} }
    if(nm)XFree(nm);}
  return 0; }
