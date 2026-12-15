#define EGL_EGLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *egl_err(void)
{
    EGLint e = eglGetError();
    switch (e) {
    case EGL_SUCCESS: return "ok";
    case EGL_NOT_INITIALIZED: return "not initialized";
    case EGL_BAD_ACCESS: return "bad access";
    case EGL_BAD_ALLOC: return "bad alloc";
    case EGL_BAD_ATTRIBUTE: return "bad attribute";
    case EGL_BAD_CONFIG: return "bad config";
    case EGL_BAD_CONTEXT: return "bad context";
    case EGL_BAD_CURRENT_SURFACE: return "bad current surface";
    case EGL_BAD_DISPLAY: return "bad display";
    case EGL_BAD_MATCH: return "bad match";
    case EGL_BAD_NATIVE_PIXMAP: return "bad native pixmap";
    case EGL_BAD_NATIVE_WINDOW: return "bad native window";
    case EGL_BAD_PARAMETER: return "bad parameter";
    case EGL_BAD_SURFACE: return "bad surface";
    case EGL_CONTEXT_LOST: return "context lost";
    default: return "other";
    }
}

static void try_platform(const char *name, EGLenum plat, void *native)
{
    printf("=== %s ===\n", name);
    PFNEGLGETPLATFORMDISPLAYEXTPROC getp =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay dpy;
    if (getp) dpy = getp(plat, native, NULL);
    else dpy = eglGetDisplay((EGLNativeDisplayType)native);
    if (dpy == EGL_NO_DISPLAY) { printf("no display (%s)\n", egl_err()); return; }
    EGLint maj, min;
    if (!eglInitialize(dpy, &maj, &min)) { printf("init failed (%s)\n", egl_err()); return; }
    printf("EGL %d.%d vendor=%s version=%s\n", maj, min,
           eglQueryString(dpy, EGL_VENDOR), eglQueryString(dpy, EGL_VERSION));
    const char *ext = eglQueryString(dpy, EGL_EXTENSIONS);
    printf("EXT dma_buf=%d modifiers=%d surfaceless=%d platform_device=%d\n",
           strstr(ext, "EGL_EXT_image_dma_buf_import") != NULL,
           strstr(ext, "EGL_EXT_image_dma_buf_import_modifiers") != NULL,
           strstr(ext, "EGL_KHR_surfaceless_context") != NULL,
           strstr(ext, "EGL_EXT_platform_device") != NULL);
    PFNEGLQUERYDMABUFFORMATSEXTPROC qf =
        (PFNEGLQUERYDMABUFFORMATSEXTPROC)eglGetProcAddress("eglQueryDmaBufFormatsEXT");
    PFNEGLQUERYDMABUFMODIFIERSEXTPROC qm =
        (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
    if (qf) {
        EGLint n = 0;
        qf(dpy, 0, NULL, &n);
        printf("formats=%d\n", n);
        EGLint fs[64];
        if (n > 64) n = 64;
        qf(dpy, n, fs, &n);
        for (EGLint i = 0; i < n && i < 12; i++) {
            char fcc[5] = { (char)(fs[i]), (char)(fs[i] >> 8),
                            (char)(fs[i] >> 16), (char)(fs[i] >> 24), 0 };
            EGLint nm = 0;
            if (qm) {
                qm(dpy, fs[i], 0, NULL, NULL, &nm);
                printf("  fmt 0x%08x '%s' mods=%d", fs[i], fcc, nm);
                if (nm > 0) {
                    EGLuint64KHR mods[8];
                    EGLBoolean ext[8];
                    EGLint k = nm > 8 ? 8 : nm;
                    qm(dpy, fs[i], k, mods, ext, &k);
                    printf(" first=0x%llx", (unsigned long long)mods[0]);
                }
                printf("\n");
            } else {
                printf("  fmt 0x%08x '%s'\n", fs[i], fcc);
            }
        }
    } else {
        printf("no eglQueryDmaBufFormatsEXT\n");
    }

    EGLint cfgattr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                         EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE };
    EGLConfig cfg;
    EGLint nc = 0;
    if (eglChooseConfig(dpy, cfgattr, &cfg, 1, &nc) && nc > 0) {
        EGLint ctxattr[] = { EGL_CONTEXT_MAJOR_VERSION, 3,
                             EGL_CONTEXT_MINOR_VERSION, 3,
                             EGL_CONTEXT_OPENGL_PROFILE_MASK,
                             EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE };
        eglBindAPI(EGL_OPENGL_API);
        EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxattr);
        if (ctx != EGL_NO_CONTEXT) {
            EGLint pb[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
            EGLSurface surf = eglCreatePbufferSurface(dpy, cfg, pb);
            if (eglMakeCurrent(dpy, surf, surf, ctx)) {
                printf("GL renderer=%s version=%s\n",
                       (const char *)glGetString(GL_RENDERER),
                       (const char *)glGetString(GL_VERSION));
                printf("glEGLImageTargetTexture2DOES=%p\n",
                       (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES"));
                eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            } else {
                printf("make current failed (%s)\n", egl_err());
            }
            if (surf != EGL_NO_SURFACE) eglDestroySurface(dpy, surf);
            eglDestroyContext(dpy, ctx);
        } else {
            printf("context failed (%s)\n", egl_err());
        }
    } else {
        printf("no pbuffer config\n");
    }
    eglTerminate(dpy);
}

int main(void)
{
    try_platform("device renderD128", EGL_PLATFORM_DEVICE_EXT, (void *)"/dev/dri/renderD128");
    try_platform("surfaceless mesa", EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY);
    return 0;
}
