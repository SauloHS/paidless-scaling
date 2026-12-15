#define GL_GLEXT_PROTOTYPES 1
#include <X11/Xlib.h>
#include <GL/glx.h>
#include <GL/glxext.h>
typedef GLXFBConfig* (*PFNGLXGETFBC*(void);
