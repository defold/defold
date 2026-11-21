#include "../../shaders/cubemap.glsl"
vec2 brdf_filtered(vec2 uv)
{
    vec2 size = vec2(textureSize(sampler2D(brdf_lut,brdf_sampler), 0));
    vec2 p = uv * size - 0.5, f = fract(p), a = (floor(p) + 0.5) / size, step_uv = 1.0 / size;
    vec2 c00 = textureLod(sampler2D(brdf_lut,brdf_sampler), a, 0.0).rg;
    vec2 c10 = textureLod(sampler2D(brdf_lut,brdf_sampler), a+vec2(step_uv.x,0), 0.0).rg;
    vec2 c01 = textureLod(sampler2D(brdf_lut,brdf_sampler), a+vec2(0,step_uv.y), 0.0).rg;
    vec2 c11 = textureLod(sampler2D(brdf_lut,brdf_sampler), a+step_uv, 0.0).rg;
    return mix(mix(c00,c10,f.x), mix(c01,c11,f.x), f.y);
}
