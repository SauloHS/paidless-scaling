#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#define FSR_EASU_F 1
#include "ffx_fsr1.h"


layout(location=0) out vec4 fragColor;
uniform sampler2D uSrc;
uniform uvec4 uCon0;
uniform uvec4 uCon1;
uniform uvec4 uCon2;
uniform uvec4 uCon3;

vec4 FsrEasuRF(vec2 p){ return textureGather(uSrc, p, 0); }
vec4 FsrEasuGF(vec2 p){ return textureGather(uSrc, p, 1); }
vec4 FsrEasuBF(vec2 p){ return textureGather(uSrc, p, 2); }

void main(){
    AF3 c;
    FsrEasuF(c, AU2(uvec2(gl_FragCoord.xy)), uCon0, uCon1, uCon2, uCon3);
    fragColor = vec4(c, 1.0);
}
