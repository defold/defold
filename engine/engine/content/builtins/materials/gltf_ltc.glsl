#ifndef DEFOLD_GLTF_LTC
#define DEFOLD_GLTF_LTC

#include "/builtins/materials/gltf_common.glsl"
#include "/builtins/materials/area_lighting.glsl"

// Linearly Transformed Cosines (Heitz et al., SIGGRAPH 2016).
// The engine and editor bind the same linear, unmipped RGBA16F atlas.
// See engine/engine/scripts/fit_ggx_ltc.py for the GGX fit and packing.
uniform highp sampler2D defold_ggx_ltc;

struct PBRLtc
{
    mat3 viewToCosine;
    vec3 amplitude;
};

PBRLtc pbr_create_ltc(MaterialInfo material, PBRSurface surface)
{
    vec3 n = surface.normal;
    float nv = pbr_clamped_dot(n, surface.view);
    // At normal incidence the isotropic lobe has no preferred tangent.
    vec3 axis = abs(n.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = pbr_normalize(surface.view - n * dot(n, surface.view), normalize(cross(axis, n)));
    mat3 view_to_local = transpose(mat3(tangent, cross(n, tangent), n));

    // Address texel centers so filtering cannot mix the two 64x64 tables.
    vec2 uv = (vec2(material.perceptualRoughness, sqrt(1.0 - nv)) * 63.0 + 0.5) / vec2(64.0, 128.0);
    vec4 m = textureLod(defold_ggx_ltc, uv, 0.0);
    vec2 energy = textureLod(defold_ggx_ltc, uv + vec2(0.0, 0.5), 0.0).rg;
    mat3 inverse_ltc = mat3(m.x, 0.0, m.z, 0.0, 1.0, 0.0, m.y, 0.0, m.w);

    PBRLtc ltc;
    ltc.viewToCosine = inverse_ltc * view_to_local;
    ltc.amplitude = material.specularWeight * (material.f0 * energy.x + (material.f90 - material.f0) * energy.y);
    return ltc;
}

vec3 pbr_ltc_specular(PBRLtc ltc, vec3 corners[4])
{
    vec3 transformed[4];
    for (int i = 0; i < 4; ++i)
    {
        transformed[i] = ltc.viewToCosine * corners[i];
    }
    vec3 integral = area_light_integral(vec3(0.0, 0.0, 1.0), transformed);
    return ltc.amplitude * clamp(integral.z / PBR_PI, 0.0, 1.0);
}

#endif
