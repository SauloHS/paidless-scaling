#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <string.h>
static void walk(Display*d, Window w, int depth){
    XWindowAttributes wa; if(!XGetWindowAttributes(d,w,&wa)) return;
    char *name=NULL; XFetchName(d,w,&name);
    XClassHint ch={0}; XGetClassHint(d,w,&ch);
    printf("%*s0x%08lx %dx%d %s %s\n",depth*2,"",w,wa.width,wa.height,
        name?name:"", ch.res_name?ch.res_name:"");
    if(name)XFree(name); if(ch.res_name)XFree(ch.res_name); if(ch.res_class)XFree(ch.res_class);
    if(depth>=8) return;
    Window r,p,*k; unsigned n;
    if(XQueryTree(d,w,&r,&p,&k,&n)){
        for(unsigned i=0;i<n;i++) walk(d,k[i],depth+1);
        if(k)XFree(k);
    }
}
int main(void){ Display*d=XOpenDisplay(NULL);
    Window root=DefaultRootWindow(d),r,p,*k; unsigned n;
    XQueryTree(d,root,&r,&p,&k,&n);
    for(unsigned i=0;i<n;i++){ XWindowAttributes wa; XGetWindowAttributes(d,k[i],&wa);
        if(wa.map_state!=IsViewable)continue; char*nm=NULL; if(XFetchName(d,k[i],&nm)&&nm&&strstr(nm,"Paidless")) walk(d,k[i],0); if(nm)XFree(nm);}
    return 0; }
