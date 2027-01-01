#version 450
#extension GL_GOOGLE_include_directive : require
#include "hdr10.glsl"
// hdr10.comp as a draw into the swapchain's image, without a picture of its own that has to be copied (fsr.cpp)
layout(push_constant) uniform Const { vec2 step; float white_nits; float unused; vec2 corner; };
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) out vec4 color;

void main() {
    color = vec4(to_hdr10(textureLod(source, (gl_FragCoord.xy - corner) * step, 0.0).rgb, white_nits), 1.0);
}
