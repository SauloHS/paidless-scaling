#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#define FSR_RCAS_F 1
#include "ffx_fsr1.h"

layout(location=0) out vec4 fragColor;
uniform sampler2D uSrc;
uniform uvec4 uCon;

vec4 FsrRcasLoadF(ivec2 p){ return texelFetch(uSrc, clamp(p, ivec2(0), textureSize(uSrc,0)-1), 0); }
void FsrRcasInputF(inout float r, inout float g, inout float b){}

void main(){
    float r,g,b;
    FsrRcasF(r,g,b, ivec2(gl_FragCoord.xy), uCon);
    fragColor = vec4(r,g,b, 1.0);
}
