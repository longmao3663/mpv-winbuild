#version 450
layout(set=0,binding=0) uniform sampler2D rgba16;
layout(push_constant) uniform Flags { uint attachment_srgb; uint bad_tag_control; } flags;
layout(location=0) out vec4 out_pixel;

vec3 srgb_oetf(vec3 v) {
    return mix(1.055 * pow(v,vec3(1.0/2.4)) - 0.055,
               12.92 * v, lessThanEqual(v,vec3(0.0031308)));
}
vec3 srgb_eotf(vec3 v) {
    return mix(pow((v+0.055)/1.055,vec3(2.4)),v/12.92,lessThanEqual(v,vec3(0.04045)));
}
void main() {
    vec3 stored = texelFetch(rgba16,ivec2(gl_FragCoord.xy),0).rgb;
    vec3 linear709 = pow(stored,vec3(2.4));
    // Negative control intentionally pretends the gamma-2.4 input is already sRGB.
    vec3 code = flags.bad_tag_control != 0 ? stored : srgb_oetf(linear709);
    vec3 linear = flags.bad_tag_control != 0 ? srgb_eotf(stored) : linear709;
    // Hardware applies the OETF for an _SRGB attachment. Apply it in this shader
    // only for a UNORM attachment; in both cases WSI is tagged SRGB_NONLINEAR.
    out_pixel = vec4(flags.attachment_srgb != 0 ? linear : code,1.0);
}
