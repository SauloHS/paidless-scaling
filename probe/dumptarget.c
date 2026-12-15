#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc,char**argv){Display*d=XOpenDisplay(NULL);Window w=strtoul(argv[1],0,16);
  XCompositeRedirectWindow(d,w,CompositeRedirectAutomatic);XSync(d,False);
  Pixmap pm=XCompositeNameWindowPixmap(d,w);XSync(d,False);
  XImage*im=XGetImage(d,pm,0,0,200,1,AllPlanes,ZPixmap);
  return 0;}
