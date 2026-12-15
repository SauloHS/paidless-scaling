#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <X11/extensions/Xcomposite.h>
#include <GL/glx.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(void){
    Display *d=XOpenDisplay(NULL); int scr=DefaultScreen(d), n=0;
    int fba[]={GLX_X_RENDERABLE,True,GLX_DRAWABLE_TYPE,GLX_WINDOW_BIT|GLX_PIXMAP_BIT,GLX_RENDER_TYPE,GLX_RGBA_BIT,
      GLX_BIND_TO_TEXTURE_RGBA_EXT,True,GLX_BIND_TO_TEXTURE_TARGETS_EXT,GLX_TEXTURE_2D_BIT_EXT,
      GLX_RED_SIZE,8,GLX_GREEN_SIZE,8,GLX_BLUE_SIZE,8,None};
    GLXFBConfig *fb=glXChooseFBConfig(d,scr,fba,&n); if(!n){puts("no cfg");return 1;}
    XVisualInfo *vi=glXGetVisualFromFBConfig(d,fb[0]);
    Colormap cm=XCreateColormap(d,RootWindow(d,scr),vi->visual,AllocNone);
    XSetWindowAttributes sa={.colormap=cm,.background_pixel=0,.override_redirect=True,.border_pixel=0};
    Window game=XCreateWindow(d,RootWindow(d,scr),10,10,320,180,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWOverrideRedirect|CWBorderPixel,&sa);
    XMapWindow(d,game); XSync(d,False); usleep(100000);
    { GC g=XCreateGC(d,game,0,NULL); XSetForeground(d,g,0x00ff0000); XFillRectangle(d,game,g,0,0,320,180);
      XSetForeground(d,g,0x0000ff00); XFillRectangle(d,game,g,100,50,100,60); XFreeGC(d,g);} XSync(d,False); usleep(150000);
    XCompositeRedirectWindow(d,game,CompositeRedirectAutomatic); XSync(d,False);
    Pixmap pm=XCompositeNameWindowPixmap(d,game);
    int ctxattr[]={GLX_CONTEXT_MAJOR_VERSION_ARB,3,GLX_CONTEXT_MINOR_VERSION_ARB,3,GLX_CONTEXT_PROFILE_MASK_ARB,GLX_CONTEXT_CORE_PROFILE_BIT_ARB,None};
    PFNGLXCREATECONTEXTATTRIBSARBPROC cc=(PFNGLXCREATECONTEXTATTRIBSARBPROC)glXGetProcAddressARB((const GLubyte*)"glXCreateContextAttribsARB");
    GLXContext ctx=cc(d,fb[0],NULL,True,ctxattr);
    XSetWindowAttributes oa={.colormap=cm,.background_pixel=0,.override_redirect=True,.border_pixel=0};
    Window ov=XCreateWindow(d,RootWindow(d,scr),0,0,640,360,0,vi->depth,InputOutput,vi->visual,CWColormap|CWBackPixel|CWOverrideRedirect|CWBorderPixel,&oa);
    XMapWindow(d,ov); XSync(d,False);
    GLXWindow gw=glXCreateWindow(d,fb[0],ov,NULL);
    glXMakeCurrent(d,gw,ctx);
    printf("core: %s\n", glGetString(GL_VERSION));
    int pattr[]={GLX_TEXTURE_TARGET_EXT,GLX_TEXTURE_2D_EXT,GLX_TEXTURE_FORMAT_EXT,GLX_TEXTURE_FORMAT_RGBA_EXT,None};
    GLXPixmap gp=glXCreatePixmap(d,fb[0],pm,pattr);
    PFNGLXBINDTEXIMAGEEXTPROC bind=(PFNGLXBINDTEXIMAGEEXTPROC)glXGetProcAddressARB((const GLubyte*)"glXBindTexImageEXT");
    GLuint tex; glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    bind(d,gp,GLX_FRONT_EXT,NULL);
    /* fbo */
    GLuint fbo,ft; glGenFramebuffers(1,&fbo); glBindFramebuffer(GL_FRAMEBUFFER,fbo);
    glGenTextures(1,&ft); glBindTexture(GL_TEXTURE_2D,ft);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,640,360,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,ft,0);
    printf("fbo=0x%x\n",glCheckFramebufferStatus(GL_FRAMEBUFFER));
    const char *vs="#version 330 core\nlayout(location=0) in vec2 p;layout(location=1) in vec2 uv;out vec2 v;void main(){v=uv;gl_Position=vec4(p,0,1);}";
    const char *fs="#version 330 core\nin vec2 v;out vec4 o;uniform sampler2D t;void main(){o=texture(t,v);}";
    GLuint v=glCreateShader(GL_VERTEX_SHADER); glShaderSource(v,1,&vs,NULL); glCompileShader(v);
    GLuint f=glCreateShader(GL_FRAGMENT_SHADER); glShaderSource(f,1,&fs,NULL); glCompileShader(f);
    GLuint pr=glCreateProgram(); glAttachShader(pr,v); glAttachShader(pr,f); glLinkProgram(pr);
    GLint ok; glGetProgramiv(pr,GL_LINK_STATUS,&ok); if(!ok){char l[512];glGetProgramInfoLog(pr,512,NULL,l);puts(l);return 1;}
    glUseProgram(pr);
    float verts[]={-1,-1,0,0, 1,-1,1,0, 1,1,1,1, -1,-1,0,0, 1,1,1,1, -1,1,0,1};
    GLuint vao,vbo; glGenVertexArrays(1,&vao); glBindVertexArray(vao);
    glGenBuffers(1,&vbo); glBindBuffer(GL_ARRAY_BUFFER,vbo); glBufferData(GL_ARRAY_BUFFER,sizeof(verts),verts,GL_STATIC_DRAW);
    glVertexAttribPointer(0,2,GL_FLOAT,GL_FALSE,4*sizeof(float),(void*)0); glEnableVertexAttribArray(0);
    glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,4*sizeof(float),(void*)(2*sizeof(float))); glEnableVertexAttribArray(1);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,tex); glUniform1i(glGetUniformLocation(pr,"t"),0);
    glViewport(0,0,640,360); glDrawArrays(GL_TRIANGLES,0,6);
    unsigned char q[4];
    glReadPixels(320,180,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q); printf("center=%u %u %u %u\n",q[0],q[1],q[2],q[3]);
    glReadPixels(160,110,1,1,GL_RGBA,GL_UNSIGNED_BYTE,q); printf("green-rect=%u %u %u %u\n",q[0],q[1],q[2],q[3]);
    printf("err=0x%x\n",glGetError());
    return 0;
}
