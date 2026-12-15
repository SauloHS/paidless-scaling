#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <GL/glx.h>
#include <GL/glxext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Display *d; static int scr;

int main(void){
    d = XOpenDisplay(NULL); if(!d){puts("no dpy");return 1;} scr=DefaultScreen(d);
    int fbcount=0; int fba[]={GLX_X_RENDERABLE,True,GLX_DRAWABLE_TYPE,GLX_WINDOW_BIT|GLX_PIXMAP_BIT,GLX_RENDER_TYPE,GLX_RGBA_BIT,
        GLX_BIND_TO_TEXTURE_RGBA_EXT,True,GLX_BIND_TO_TEXTURE_TARGETS_EXT,GLX_TEXTURE_2D_BIT_EXT,
        GLX_RENDER_TYPE,GLX_RGBA_BIT,GLX_RED_SIZE,8,GLX_GREEN_SIZE,8,GLX_BLUE_SIZE,8,None};
    GLXFBConfig *fb = glXChooseFBConfig(d,scr,fba,&fbcount);
    if(!fb||!fbcount){puts("no fbconfig");return 1;}
    printf("fbconfigs=%d\n",fbcount);
    for(int i=0;i<fbcount && i<40;i++){
        int v=0; glXGetFBConfigAttrib(d,fb[i],GLX_BIND_TO_TEXTURE_RGBA_EXT,&v);
        if(v){ int dt=0,tt=0; glXGetFBConfigAttrib(d,fb[i],GLX_DRAWABLE_TYPE,&dt); glXGetFBConfigAttrib(d,fb[i],GLX_BIND_TO_TEXTURE_TARGETS_EXT,&tt);
               if((dt&GLX_PIXMAP_BIT)&&(dt&GLX_WINDOW_BIT)&&(tt&GLX_TEXTURE_2D_BIT_EXT)){ fb[0]=fb[i]; printf("picked cfg %d dt=0x%x tt=0x%x\n",i,dt,tt); break; } }
    }
    XVisualInfo *vi = glXGetVisualFromFBConfig(d, fb[0]);
    printf("visual depth=%d visualid=0x%lx\n", vi->depth, vi->visualid);

    /* pretend game window, red fill */
    Window root=RootWindow(d,scr);
    Colormap cmap=XCreateColormap(d,root,vi->visual,AllocNone);
    XSetWindowAttributes sa={.background_pixel=0xffff0000,.override_redirect=True,.colormap=cmap,.border_pixel=0};
    Window game=XCreateWindow(d,root,0,0,320,180,0,vi->depth,InputOutput,vi->visual,CWBackPixel|CWOverrideRedirect|CWColormap|CWBorderPixel,&sa);
    XMapWindow(d,game);
    { GC gc=XCreateGC(d,game,0,NULL); XSetForeground(d,gc,0x00ff0000); XFillRectangle(d,game,gc,0,0,320,180); XFreeGC(d,gc);} 
    XSync(d,False); usleep(200000);
    { GC gc=XCreateGC(d,game,0,NULL); XSetForeground(d,gc,0x0000ff00); XFillRectangle(d,game,gc,10,10,100,100); XFreeGC(d,gc);} 
    XSync(d,False); usleep(200000);

    XCompositeRedirectWindow(d, game, CompositeRedirectAutomatic);
    XSync(d,False);
    Pixmap pm = XCompositeNameWindowPixmap(d, game);
    printf("pixmap=%lu\n",(unsigned long)pm);

    GLXContext ctx = glXCreateNewContext(d, fb[0], GLX_RGBA_TYPE, NULL, True);
    printf("ctx-direct=%d\n", glXIsDirect(d, ctx));
    XSetWindowAttributes wa={.colormap=cmap,.background_pixel=0,.override_redirect=True,.border_pixel=0};
    Window ov=XCreateWindow(d,root,0,0,640,360,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWOverrideRedirect|CWBorderPixel,&wa);
    XMapWindow(d,ov); XSync(d,False);
    GLXWindow gw = glXCreateWindow(d, fb[0], ov, NULL);
    glXMakeCurrent(d, gw, ctx);
    printf("GL %s | %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    { XImage *pi=XGetImage(d,pm,0,0,64,64,AllPlanes,ZPixmap); if(pi){ printf("pixmap center raw pixel=0x%lx\n", XGetPixel(pi,32,32)); XDestroyImage(pi);} }
    int pattr[]={GLX_TEXTURE_TARGET_EXT,GLX_TEXTURE_2D_EXT,GLX_TEXTURE_FORMAT_EXT,GLX_TEXTURE_FORMAT_RGBA_EXT,None};
    GLXPixmap gpm = glXCreatePixmap(d, fb[0], pm, pattr);
    printf("glxpixmap=%lu\n",(unsigned long)gpm);
    PFNGLXBINDTEXIMAGEEXTPROC bind=(PFNGLXBINDTEXIMAGEEXTPROC)glXGetProcAddressARB((const GLubyte*)"glXBindTexImageEXT");
    PFNGLXRELEASETEXIMAGEEXTPROC rel=(PFNGLXRELEASETEXIMAGEEXTPROC)glXGetProcAddressARB((const GLubyte*)"glXReleaseTexImageEXT");
    printf("bind=%p rel=%p\n",(void*)bind,(void*)rel);
    bind(d, gpm, GLX_FRONT_EXT, NULL);
    printf("glGetError after bind=0x%x\n", glGetError());
    { GLint w=0,h=0; glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&w); glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&h);
      printf("tex level 0 = %dx%d\n",w,h);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
      glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
      unsigned char *buf=malloc(w*h*4); glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,buf);
      printf("texGetImage err=0x%x sample(160,90)=%u %u %u %u sample(30,30)=%u %u %u %u\n",glGetError(),
        buf[(90*w+160)*4],buf[(90*w+160)*4+1],buf[(90*w+160)*4+2],buf[(90*w+160)*4+3],
        buf[(30*w+30)*4],buf[(30*w+30)*4+1],buf[(30*w+30)*4+2],buf[(30*w+30)*4+3]);
      free(buf);
    }
    
    GLuint tex; glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_REPLACE);

    printf("err after makecurrent=0x%x\n", glGetError());
    { GLint fb=0; glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&fb); printf("draw fbo=%d\n",fb); }
    /* render into an FBO */
    GLuint fbo,fbt; glGenFramebuffers(1,&fbo); glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glGenTextures(1,&fbt); glBindTexture(GL_TEXTURE_2D,fbt);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,640,360,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,fbt,0);
    printf("fbo status=0x%x\n", glCheckFramebufferStatus(GL_FRAMEBUFFER));
    glViewport(0,0,640,360);
    glClearColor(0,1,0,1); glClear(GL_COLOR_BUFFER_BIT);
    { unsigned char q[4]; glReadPixels(320,180,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q); printf("AFTER-CLEAR=%u %u %u %u err=0x%x\n",q[0],q[1],q[2],q[3],glGetError()); }
    {
      const char *vs="#version 120\nvoid main(){gl_Position=gl_Vertex;}";
      const char *fs="#version 120\nuniform sampler2D t;\nvoid main(){gl_FragColor=texture2D(t,gl_TexCoord[0].xy);}";
      GLuint v=glCreateShader(GL_VERTEX_SHADER); glShaderSource(v,1,&vs,NULL); glCompileShader(v);
      GLint ok=0; glGetShaderiv(v,GL_COMPILE_STATUS,&ok); if(!ok){char log[512];glGetShaderInfoLog(v,512,NULL,log);puts(log);}
      GLuint f=glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(f,1,&fs,NULL); glCompileShader(f);
      glGetShaderiv(f,GL_COMPILE_STATUS,&ok); if(!ok){char log[512];glGetShaderInfoLog(f,512,NULL,log);puts(log);}
      GLuint pr=glCreateProgram(); glAttachShader(pr,v); glAttachShader(pr,f); glLinkProgram(pr);
      glGetProgramiv(pr,GL_LINK_STATUS,&ok); if(!ok){char log[512];glGetProgramInfoLog(pr,512,NULL,log);puts(log);}
      glUseProgram(pr); glUniform1i(glGetUniformLocation(pr,"t"),0);
      glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,tex);
      glEnable(GL_TEXTURE_2D);
      glBegin(GL_QUADS);
        glTexCoord2f(0,0); glVertex2f(-1,-1);
        glTexCoord2f(1,0); glVertex2f( 1,-1);
        glTexCoord2f(1,1); glVertex2f( 1, 1);
        glTexCoord2f(0,1); glVertex2f(-1, 1);
      glEnd();
      printf("shader err=0x%x\n", glGetError());
    }
    glFinish();
    { unsigned char q[4];
      glReadPixels(320,180,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q); printf("SHADER center=%u %u %u %u\n",q[0],q[1],q[2],q[3]);
      glReadPixels(60,60,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q); printf("SHADER near-corner=%u %u %u %u\n",q[0],q[1],q[2],q[3]); }
    printf("glGetError=0x%x\n", glGetError());
    rel(d, gpm, GLX_FRONT_EXT);
    glXDestroyPixmap(d, gpm);
    glXDestroyWindow(d, gw); glXDestroyContext(d,ctx);
    XFreePixmap(d,pm); XDestroyWindow(d,ov); XDestroyWindow(d,game); XSync(d,False);
    XCloseDisplay(d);
    return 0;
}
