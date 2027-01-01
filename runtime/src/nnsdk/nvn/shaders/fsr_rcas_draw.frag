#version 450
#extension GL_GOOGLE_include_directive : enable
// fsr_rcas.comp as a draw into the swapchain's image, without a picture of its own that has to be copied (fsr.cpp)
layout(push_constant) uniform Const { uvec4 con0; ivec2 corner; };
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) out vec4 color;
#define A_GPU 1
#define A_GLSL 1
#include "ffx_a.h"
#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return texelFetch(source, p, 0); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#include "ffx_fsr1.h"

void main() {
    AF3 c;
    FsrRcasF(c.r, c.g, c.b, AU2(ivec2(gl_FragCoord.xy) - corner), con0);
    color = vec4(c, 1.0);
}
