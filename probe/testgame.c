#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <GL/glx.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <math.h>
/* A small window whose content looks like a low-res game frame:
   sharp checkerboard, diagonal edges, text-like blocks, a moving sprite. */
int main(int argc,char**argv){
    int W = argc>2?atoi(argv[2]):640, H = argc>3?atoi(argv[3]):360;
    Display*d=XOpenDisplay(NULL); int scr=DefaultScreen(d);
    int n=0; int fba[]={GLX_X_RENDERABLE,True,GLX_DRAWABLE_TYPE,GLX_WINDOW_BIT,GLX_RENDER_TYPE,GLX_RGBA_BIT,GLX_RED_SIZE,8,GLX_GREEN_SIZE,8,GLX_BLUE_SIZE,8,None};
    GLXFBConfig*fb=glXChooseFBConfig(d,scr,fba,&n);
    XVisualInfo*vi=glXGetVisualFromFBConfig(d,fb[0]);
    Colormap cm=XCreateColormap(d,RootWindow(d,scr),vi->visual,AllocNone);
    XSetWindowAttributes sa={.colormap=cm,.background_pixel=0,.border_pixel=0,.event_mask=ExposureMask|KeyPressMask};
    Window w=XCreateWindow(d,RootWindow(d,scr),50,50,W,H,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWBorderPixel|CWEventMask,&sa);
    XStoreName(d,w, argc>1?argv[1]:"TestGame");
    XMapWindow(d,w); XSync(d,False);
    GLXContext ctx=glXCreateNewContext(d,fb[0],GLX_RGBA_TYPE,NULL,True);
    GLXWindow gw=glXCreateWindow(d,fb[0],w,NULL); glXMakeCurrent(d,gw,ctx);
    printf("testgame %dx%d\n",W,H); fflush(stdout);
    for(int t=0;;t++){
        while(XPending(d)){XEvent e;XNextEvent(d,&e); if(e.type==KeyPress){KeySym k=XLookupKeysym(&e.xkey,0); if(k==XK_Escape||k==XK_q) return 0;}}
        glViewport(0,0,W,H);
        glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0,W,0,H,-1,1);
        glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        glClearColor(0.08f,0.10f,0.16f,1); glClear(GL_COLOR_BUFFER_BIT);
        /* checkerboard (aliasing stress) */
        int cs=W/32;
        for(int y=0;y<H;y+=cs)for(int x=0;x<W;x+=cs){ if(((x/cs)+(y/cs))&1){glColor3f(0.85f,0.85f,0.9f);}else{glColor3f(0.12f,0.12f,0.18f);} glBegin(GL_QUADS);glVertex2i(x,y);glVertex2i(x+cs,y);glVertex2i(x+cs,y+cs);glVertex2i(x,y+cs);glEnd(); }
        /* diagonal edge */
        glColor3f(1,0.2f,0.2f); glBegin(GL_TRIANGLES); glVertex2f(W*0.55f,H*0.1f); glVertex2f(W*0.95f,H*0.1f); glVertex2f(W*0.55f,H*0.8f); glEnd();
        glColor3f(0.2f,0.6f,1.0f); glBegin(GL_TRIANGLES); glVertex2f(W*0.55f,H*0.1f); glVertex2f(W*0.95f,H*0.1f); glVertex2f(W*0.95f,H*0.55f); glEnd();
        /* moving sprite */
        float sx=W*0.5f+cosf(t*0.05f)*W*0.3f, sy=H*0.5f+sinf(t*0.05f)*H*0.3f;
        glColor3f(1,1,0.1f); glBegin(GL_QUADS); glVertex2f(sx,sy); glVertex2f(sx+W/16,sy); glVertex2f(sx+W/16,sy+W/16); glVertex2f(sx,sy+W/16); glEnd();
        glXSwapBuffers(d,gw);
        usleep(16000);
    }
    return 0;
}
