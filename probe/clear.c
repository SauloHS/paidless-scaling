#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <GL/glx.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <unistd.h>
int main(void){
    Display *d=XOpenDisplay(NULL); int scr=DefaultScreen(d);
    int count=0; int fba[]={GLX_X_RENDERABLE,True,GLX_DRAWABLE_TYPE,GLX_WINDOW_BIT,GLX_RENDER_TYPE,GLX_RGBA_BIT,GLX_RED_SIZE,8,GLX_GREEN_SIZE,8,GLX_BLUE_SIZE,8,None};
    GLXFBConfig *fb=glXChooseFBConfig(d,scr,fba,&count); printf("cfg=%d\n",count);
    XVisualInfo *vi=glXGetVisualFromFBConfig(d,fb[0]);
    Colormap cmap=XCreateColormap(d,RootWindow(d,scr),vi->visual,AllocNone);
    XSetWindowAttributes sa={.colormap=cmap,.background_pixel=0,.override_redirect=True,.border_pixel=0};
    Window w=XCreateWindow(d,RootWindow(d,scr),0,0,200,200,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWOverrideRedirect|CWBorderPixel,&sa);
    XMapWindow(d,w); XSync(d,False);
    GLXContext ctx=glXCreateNewContext(d,fb[0],GLX_RGBA_TYPE,NULL,True);
    GLXWindow gw=glXCreateWindow(d,fb[0],w,NULL);
    Bool ok=glXMakeCurrent(d,gw,ctx); printf("makecurrent=%d direct=%d\n",ok,glXIsDirect(d,ctx));
    GLint prof=0; glGetIntegerv(GL_CONTEXT_PROFILE_MASK,&prof); printf("profile=0x%x (1=core,2=compat)\n",prof);
    glViewport(0,0,200,200);
    glClearColor(1,0,0,1); glClear(GL_COLOR_BUFFER_BIT); glFinish();
    unsigned char q[4]; glReadPixels(100,100,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q);
    printf("read=%u %u %u %u err=0x%x\n",q[0],q[1],q[2],q[3],glGetError());
    glXSwapBuffers(d,gw); glFinish();
    unsigned char r[4]; glReadPixels(100,100,1,1,GL_RGBA,GL_UNSIGNED_BYTE,r);
    printf("after-swap read=%u %u %u %u err=0x%x\n",r[0],r[1],r[2],r[3],glGetError());
    return 0;
}
