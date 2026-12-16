#version 450
#extension GL_EXT_samplerless_texture_functions : require
// Calibrated relative BT.2020/D65 display-linear FP16 -> absolute ST2084, once.
// No SDR re-tag, tone meter, dynamic peak, DTM, sRGB attachment or gamut convert.
layout(set=0,binding=0) uniform texture2D mapped;
layout(push_constant,std430) uniform Output {
    float reference_nits;
    uint width;
    uint height;
} target;
layout(location=0) out vec4 out_pq;
void main() {
    // Exact integer nearest sampling of pixel centers, preserving source aspect ratio.
    // Test preview only: future high-quality scaling must still happen before PQ.
    uvec2 dst=uvec2(gl_FragCoord.xy);
    uvec2 size_in=uvec2(textureSize(mapped,0));
    uvec2 src=((dst*2u+uvec2(1))*size_in)/(uvec2(target.width,target.height)*2u);
    vec3 relative=texelFetch(mapped,ivec2(src),0).rgb;
    bvec3 invalid=bvec3(isnan(relative.x)||isinf(relative.x),isnan(relative.y)||isinf(relative.y),
                        isnan(relative.z)||isinf(relative.z));
    relative=mix(clamp(relative,0.0,1.0),vec3(0.0),invalid);
    const float m1=2610.0/16384.0, m2=2523.0/32.0;
    const float c1=3424.0/4096.0, c2=2413.0/128.0, c3=2392.0/128.0;
    vec3 p=pow(relative*(target.reference_nits/10000.0),vec3(m1));
    vec3 pq=pow((c1+c2*p)/(1.0+c3*p),vec3(m2));
    out_pq=vec4(pq,1.0);
}
