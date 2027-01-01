#version 450
#extension GL_GOOGLE_include_directive : require
#include "hdr10.glsl"
// MH Rise's last pass (hdr::kFinalShader) and hdr10_draw.frag in one. brightness: the game's gamma, scale and offset
layout(push_constant) uniform Const { vec2 step; float white_nits; float unused; vec2 corner; vec2 unused2; vec3 brightness; };
layout(set = 0, binding = 0) uniform sampler2D source;
layout(location = 0) out vec4 color;

void main() {
    vec3 light = textureLod(source, (gl_FragCoord.xy - corner) * step, 0.0).rgb;
    if (brightness != vec3(1.0, 1.0, 0.0)) {
        vec3 srgb = mix(1.055 * pow(light, vec3(1.0 / 2.4)) - 0.055, light * 12.92, lessThanEqual(light, vec3(0.0031308)));
        light = srgb_light(pow(srgb, vec3(brightness.x)) * brightness.y + brightness.z);
    }
    color = vec4(light_to_hdr10(light, white_nits), 1.0);
}
