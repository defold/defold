#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0, std140) uniform Parameters { vec4 bake_params; };
#include "integration.glsl"
void main()
{
    // Columns: NdotV. Rows: perceptual roughness, low at the top.
    float nv = max(uv.x, 0.00001);
    float roughness = max(uv.y, 0.04);
    float alpha = roughness * roughness;
    vec3 v = vec3(sqrt(max(0.0, 1.0 - nv * nv)), 0, nv);
    vec2 integral = vec2(0);
    uint count = uint(bake_params.y);
    for (uint i = 0u; i < count; ++i)
    {
        vec3 h = ggx_half_vector(hammersley(i, count), alpha);
        float vh = max(dot(v, h), 0.0);
        vec3 l = 2.0 * vh * h - v;
        float nl = max(l.z, 0.0);
        if (nl > 0.0)
        {
            float weight = 4.0 * visibility_ggx(nl, nv, alpha) * nl * vh / max(h.z, 0.00001);
            float fc = pow(1.0 - vh, 5.0);
            integral += vec2(1.0 - fc, fc) * weight;
        }
    }
    color = vec4(integral / float(count), 0, 1);
}
