// The game's picture to HDR10 (<data>/hdr), for hdr10.comp and hdr10_draw.frag. The picture is sRGB that goes on above 1.
// Rec. 709 to Rec. 2020 is ITU-R BT.2087-0, the PQ curve SMPTE ST 2084. Same as to_hdr10 in hdr.h, within a 10-bit step:
// the sRGB curve (to 10000 nits) is off by 0.03 % at most and the PQ curve by 0.01 steps, without a pow per channel each
vec3 srgb_light(vec3 srgb) {
    srgb = max(srgb, 0.0);
    vec3 u = (srgb + 0.055) / 1.055, r = sqrt(u);
    vec3 curve = u * u * (0.05007771 + r * (1.21809991 + r * (-0.43747259 + r * (0.22908899 + r * (-0.06828106 + r * 0.00827333)))));
    return mix(curve, srgb / 12.92, lessThanEqual(srgb, vec3(0.04045)));
}

vec3 light_to_hdr10(vec3 light, float white_nits) {
    light *= mat3(0.6274, 0.3293, 0.0433, 0.0691, 0.9195, 0.0114, 0.0164, 0.0880, 0.8956);
    vec3 s = sqrt(sqrt(clamp(light * white_nits / 10000.0, 0.0, 1.0)));
    return (6.71152322e-06 + s * (0.00157878395 + s * (5.9635952 + s * (1900.38777 + s * 1817.79066)))) /
           (1.0 + s * (45.3031008 + s * (665.253434 + s * (2000.3603 + s * 1012.24905))));
}

vec3 to_hdr10(vec3 srgb, float white_nits) { return light_to_hdr10(srgb_light(srgb), white_nits); }
