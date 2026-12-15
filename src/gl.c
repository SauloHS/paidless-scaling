#include "paidless.h"
#include "shaders_blob.h"
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

const char *SC_NAMES[] = { "nearest", "bilinear", "bicubic", "fsr" };

static GLuint compile(GLenum type, const char *src, const char *label)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "[%s] shader compile failed:\n%s\n", label, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint program_from(const char *vs, const char *fs, const char *label)
{
    GLuint v = compile(GL_VERTEX_SHADER, vs, label);
    GLuint f = compile(GL_FRAGMENT_SHADER, fs, label);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }

    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);

    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(p, sizeof log, NULL, log);
        fprintf(stderr, "[%s] link failed:\n%s\n", label, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static GLXFBConfig pick_fbconfig(Display *dpy, int screen, XVisualInfo **out_vi,
                                 bool need_pixmap, bool need_alpha)
{
    int n = 0;
    int attribs[32];
    int i = 0;
    attribs[i++] = GLX_X_RENDERABLE;            attribs[i++] = True;
    attribs[i++] = GLX_DRAWABLE_TYPE;
    attribs[i++] = need_pixmap ? (GLX_WINDOW_BIT | GLX_PIXMAP_BIT) : GLX_WINDOW_BIT;
    attribs[i++] = GLX_RENDER_TYPE;             attribs[i++] = GLX_RGBA_BIT;
    attribs[i++] = GLX_RED_SIZE;                attribs[i++] = 8;
    attribs[i++] = GLX_GREEN_SIZE;               attribs[i++] = 8;
    attribs[i++] = GLX_BLUE_SIZE;                attribs[i++] = 8;
    if (need_pixmap) {
        attribs[i++] = GLX_BIND_TO_TEXTURE_RGBA_EXT; attribs[i++] = True;
        attribs[i++] = GLX_BIND_TO_TEXTURE_TARGETS_EXT;
        attribs[i++] = GLX_TEXTURE_2D_BIT_EXT;
    }
    attribs[i++] = GLX_DOUBLEBUFFER;             attribs[i++] = True;
    attribs[i++] = None;

    GLXFBConfig *cfgs = glXChooseFBConfig(dpy, screen, attribs, &n);
    if (!cfgs || n == 0) {
        /* relax: no alpha, allow single buffer */
        attribs[0] = GLX_X_RENDERABLE;
        if (cfgs) XFree(cfgs);
        i = 0;
        attribs[i++] = GLX_X_RENDERABLE;            attribs[i++] = True;
        attribs[i++] = GLX_DRAWABLE_TYPE;
        attribs[i++] = need_pixmap ? (GLX_WINDOW_BIT | GLX_PIXMAP_BIT) : GLX_WINDOW_BIT;
        attribs[i++] = GLX_RENDER_TYPE;             attribs[i++] = GLX_RGBA_BIT;
        if (need_pixmap) {
            attribs[i++] = GLX_BIND_TO_TEXTURE_RGBA_EXT; attribs[i++] = True;
            attribs[i++] = GLX_BIND_TO_TEXTURE_TARGETS_EXT;
            attribs[i++] = GLX_TEXTURE_2D_BIT_EXT;
        }
        attribs[i++] = None;
        cfgs = glXChooseFBConfig(dpy, screen, attribs, &n);
        if (!cfgs || n == 0) return None;
    }

    /* choose one with alpha if requested, else first */
    GLXFBConfig chosen = cfgs[0];
    if (need_alpha) {
        for (int k = 0; k < n; k++) {
            int av = 0;
            glXGetFBConfigAttrib(dpy, cfgs[k], GLX_ALPHA_SIZE, &av);
            if (av >= 8) { chosen = cfgs[k]; break; }
        }
    }
    *out_vi = glXGetVisualFromFBConfig(dpy, chosen);
    XFree(cfgs);
    return chosen;
}

static bool create_context(app *a)
{
    int attr[] = {
        GLX_CONTEXT_MAJOR_VERSION_ARB, 3,
        GLX_CONTEXT_MINOR_VERSION_ARB, 3,
        GLX_CONTEXT_PROFILE_MASK_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
        None
    };
    PFNGLXCREATECONTEXTATTRIBSARBPROC cc =
        (PFNGLXCREATECONTEXTATTRIBSARBPROC)glXGetProcAddressARB((const GLubyte *)"glXCreateContextAttribsARB");
    if (cc) a->ctx = cc(a->dpy, a->fbcfg, NULL, True, attr);
    if (!a->ctx) a->ctx = glXCreateNewContext(a->dpy, a->fbcfg, GLX_RGBA_TYPE, NULL, True);
    return a->ctx != NULL;
}

static bool check_ext(Display *dpy, int screen, const char *ext)
{
    const char *s = glXQueryExtensionsString(dpy, screen);
    return s && strstr(s, ext) != NULL;
}

bool gl_init(app *a, const sc_settings *cfg, const char *shader_dir)
{
    (void)shader_dir;
    memset(a, 0, sizeof *a);
    a->cfg = *cfg;
    a->dpy = XOpenDisplay(NULL);
    if (!a->dpy) { snprintf(a->status, sizeof a->status, "cannot open X display"); return false; }
    a->screen = DefaultScreen(a->dpy);
    a->root = RootWindow(a->dpy, a->screen);

    if (!check_ext(a->dpy, a->screen, "GLX_EXT_texture_from_pixmap")) {
        snprintf(a->status, sizeof a->status, "GLX_EXT_texture_from_pixmap unavailable");
        return false;
    }

    bool need_alpha = false;
    a->fbcfg = pick_fbconfig(a->dpy, a->screen, &a->visual, true, need_alpha);
    if (a->fbcfg == None || !a->visual) {
        snprintf(a->status, sizeof a->status, "no suitable GLX fbconfig");
        return false;
    }
    a->cmap = XCreateColormap(a->dpy, a->root, a->visual->visual, AllocNone);
    if (!create_context(a)) {
        snprintf(a->status, sizeof a->status, "cannot create GL context");
        return false;
    }

    /* temporary drawable so we can compile shaders */
    XSetWindowAttributes sa = { .colormap = a->cmap, .background_pixel = 0,
                                .override_redirect = True, .border_pixel = 0 };
    Window tmp = XCreateWindow(a->dpy, a->root, -10, -10, 16, 16, 0, a->visual->depth,
                               InputOutput, a->visual->visual,
                               CWColormap | CWBackPixel | CWOverrideRedirect | CWBorderPixel, &sa);
    GLXWindow glx_tmp = glXCreateWindow(a->dpy, a->fbcfg, tmp, NULL);
    if (!glXMakeCurrent(a->dpy, glx_tmp, a->ctx)) {
        snprintf(a->status, sizeof a->status, "glXMakeCurrent failed");
        return false;
    }
    glXDestroyWindow(a->dpy, glx_tmp);
    XDestroyWindow(a->dpy, tmp);

    printf("GL: %s | %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

    static const char *quad_vs =
        "#version 330 core\n"
        "layout(location=0) in vec2 aPos;\n"
        "out vec2 vUV;\n"
        "uniform vec2 uFlip;\n"
        "void main(){ vUV = (aPos*0.5+0.5)*uFlip; gl_Position = vec4(aPos,0,1); }\n";
    static const char *quad_fs =
        "#version 330 core\n"
        "in vec2 vUV;\n"
        "out vec4 o;\n"
        "uniform sampler2D uSrc;\n"
        "uniform int uMode;\n"
        "uniform vec2 uScale;   // source texels per output texel (relative)\n"
        "uniform vec2 uOffset;\n"
        "vec4 tap(sampler2D s, vec2 uv){ return texture(s, uv); }\n"
        "float cubicW(float x){\n"
        "  const float A=-0.75;\n"
        "  x=abs(x);\n"
        "  if(x<=1.0) return (A+2.0)*x*x*x-(A+3.0)*x*x+1.0;\n"
        "  if(x<2.0) return A*x*x*x-5.0*A*x*x+8.0*A*x-4.0*A;\n"
        "  return 0.0;\n"
        "}\n"
        "vec4 bicubic(sampler2D s, vec2 uv, vec2 texel){\n"
        "  vec2 p = uv/texel - 0.5;\n"
        "  vec2 f = fract(p);\n"
        "  vec2 base = (floor(p)+0.5)*texel;\n"
        "  vec4 c = vec4(0.0); float wsum=0.0;\n"
        "  for(int j=-1;j<=2;j++){\n"
        "    for(int i=-1;i<=2;i++){\n"
        "      float w = cubicW(float(i)-f.x)*cubicW(float(j)-f.y);\n"
        "      c += texture(s, base + vec2(float(i),float(j))*texel)*w;\n"
        "      wsum += w;\n"
        "    }\n"
        "  }\n"
        "  return c/wsum;\n"
        "}\n"
        "void main(){\n"
        "  vec2 uv = vUV;\n"
        "  if(uMode==0) o = texture(uSrc, uv);\n"
        "  else if(uMode==1) o = texture(uSrc, uv);\n"
        "  else o = bicubic(uSrc, uv, uScale);\n"
        "}\n";

    static const char *present_vs =
        "#version 330 core\n"
        "layout(location=0) in vec2 aPos;\n"
        "out vec2 vUV;\n"
        "void main(){ vUV = aPos*0.5+0.5; gl_Position = vec4(aPos,0,1); }\n";

    a->prog_quad = program_from(quad_vs, quad_fs, "quad");
    a->prog_easu = program_from(present_vs, easu_frag_src, "easu");
    a->prog_rcas = program_from(present_vs, rcas_frag_src, "rcas");

    if (!a->prog_quad || !a->prog_easu || !a->prog_rcas) {
        snprintf(a->status, sizeof a->status, "shader setup failed");
        return false;
    }

    a->loc_q_src   = glGetUniformLocation(a->prog_quad, "uSrc");
    a->loc_q_flip  = glGetUniformLocation(a->prog_quad, "uFlip");
    a->loc_q_mode  = glGetUniformLocation(a->prog_quad, "uMode");
    a->loc_q_scale = glGetUniformLocation(a->prog_quad, "uScale");
    a->loc_q_offset= glGetUniformLocation(a->prog_quad, "uOffset");
    a->loc_e_src   = glGetUniformLocation(a->prog_easu, "uSrc");
    a->loc_e_con[0] = glGetUniformLocation(a->prog_easu, "uCon0");
    a->loc_e_con[1] = glGetUniformLocation(a->prog_easu, "uCon1");
    a->loc_e_con[2] = glGetUniformLocation(a->prog_easu, "uCon2");
    a->loc_e_con[3] = glGetUniformLocation(a->prog_easu, "uCon3");
    a->loc_r_src   = glGetUniformLocation(a->prog_rcas, "uSrc");
    a->loc_r_con   = glGetUniformLocation(a->prog_rcas, "uCon");

    float verts[] = { -1,-1, 1,-1, -1,1,  1,-1, 1,1, -1,1 };
    glGenVertexArrays(1, &a->vao);
    glBindVertexArray(a->vao);
    glGenBuffers(1, &a->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, a->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
    glBindVertexArray(0);

    GLuint samp[2];
    glGenSamplers(2, samp);
    a->sampler_nearest = samp[0];
    a->sampler_linear = samp[1];
    glSamplerParameteri(a->sampler_nearest, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(a->sampler_nearest, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(a->sampler_linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(a->sampler_linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    for (int k = 0; k < 2; k++) {
        glSamplerParameteri(samp[k], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(samp[k], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    glGenTextures(1, &a->tex_src);
    glBindTexture(GL_TEXTURE_2D, a->tex_src);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    return true;
}

void gl_shutdown(app *a)
{
    if (!a->dpy) return;
    if (a->ctx) glXMakeCurrent(a->dpy, None, NULL);
    if (a->tex_src) glDeleteTextures(1, &a->tex_src);
    if (a->fbo_a) glDeleteFramebuffers(1, &a->fbo_a);
    if (a->fbo_out) glDeleteFramebuffers(1, &a->fbo_out);
    if (a->fbo_b) glDeleteFramebuffers(1, &a->fbo_b);
    if (a->fbo_final) glDeleteFramebuffers(1, &a->fbo_final);
    GLuint texs[4]; int nt=0; GLuint cand[4]={a->tex_a,a->tex_out,a->tex_b,a->tex_final};
    for (int i=0;i<4;i++) if (cand[i]) texs[nt++]=cand[i]; if (nt) glDeleteTextures(nt, texs);
    if (a->prog_quad) glDeleteProgram(a->prog_quad);
    if (a->prog_easu) glDeleteProgram(a->prog_easu);
    if (a->prog_rcas) glDeleteProgram(a->prog_rcas);
    if (a->vbo) glDeleteBuffers(1, &a->vbo);
    if (a->vao) glDeleteVertexArrays(1, &a->vao);
    if (a->ctx) glXDestroyContext(a->dpy, a->ctx);
    if (a->cmap) XFreeColormap(a->dpy, a->cmap);
    if (a->visual) XFree(a->visual);
    XCloseDisplay(a->dpy);
    memset(a, 0, sizeof *a);
}
