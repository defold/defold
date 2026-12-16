#ifndef DEFOLD_PBR_LIGHTING
#define DEFOLD_PBR_LIGHTING

#include "/builtins/materials/gltf_brdf.glsl"
#include "/builtins/materials/lighting.glsl"
#include "/builtins/materials/gltf_ltc.glsl"

// Start with no light so callers can accumulate contributions.
PBRLightContribution pbr_create_light_contribution()
{
    PBRLightContribution result;
    result.diffuse = vec3(0.0);
    result.specular = vec3(0.0);
    return result;
}

PBRLighting pbr_create_lighting()
{
    PBRLighting result;
    result.direct = pbr_create_light_contribution();
    result.indirect = pbr_create_light_contribution();
    return result;
}

void pbr_add_light_contribution(inout PBRLightContribution total, PBRLightContribution value)
{
    total.diffuse += value.diffuse;
    total.specular += value.specular;
}

PBRLightContribution pbr_evaluate_light(MaterialInfo material, PBRSurface surface, PBRLightSample light)
{
    PBRLightContribution result;
    pbr_evaluate_brdf(material, surface.normal, surface.view, light.direction,
                      result.diffuse, result.specular);
    // Convert the material's BRDF to outgoing light exactly once. Radiance
    // already contains light color, intensity and distance/spot attenuation.
    vec3 incident_light = light.radiance * pbr_clamped_dot(surface.normal, light.direction);
    result.diffuse = incident_light * result.diffuse;
    result.specular = incident_light * result.specular;
    return result;
}

// Integrate a one-sided rectangle in view space for diffuse and in the
// transformed cosine frame for specular. Both integrals already include N.L.
PBRLightContribution pbr_evaluate_area_light(int index, MaterialInfo material, PBRSurface surface,
                                              mat4 view_matrix, PBRLtc ltc)
{
    PBRLightContribution result = pbr_create_light_contribution();
    vec3 corners[4];
    float attenuation = area_light_geometry(index, surface.position, view_matrix, corners);
    if (attenuation <= 0.0)
    {
        return result;
    }

    vec3 integral = area_light_integral(surface.normal, corners);
    float projected = dot(surface.normal, integral);
    if (projected <= 0.0)
    {
        return result;
    }

    vec3 emission = lights[index].color.rgb * lights[index].params.y * attenuation;
    vec3 half_direction = pbr_normalize(normalize(integral) + surface.view, surface.normal);
    float v_dot_h = pbr_clamped_dot(surface.view, half_direction);
    result.diffuse = emission * projected * pbr_evaluate_brdf_lambertian(material, v_dot_h);
    result.specular = emission * pbr_ltc_specular(ltc, corners);
    return result;
}

// Convenience path; extensions can write the same loop to inject per-light visibility.
PBRLightContribution pbr_evaluate_direct_lighting(MaterialInfo material, PBRSurface surface, mat4 view_matrix)
{
    PBRLightContribution total = pbr_create_light_contribution();
    int count = light_count();
    PBRLtc ltc;
    bool has_ltc = false;

    for (int i = 0; i < MAX_LIGHT_COUNT; ++i)
    {
        if (i >= count)
        {
            break;
        }

        if (int(lights[i].params.x) == LIGHT_AREA)
        {
            if (!has_ltc)
            {
                ltc = pbr_create_ltc(material, surface);
                has_ltc = true;
            }
            pbr_add_light_contribution(total, pbr_evaluate_area_light(i, material, surface, view_matrix, ltc));
            continue;
        }

        PBRLightSample light;
        sample_punctual_light(i, surface.position, view_matrix, light.direction, light.radiance);
        pbr_add_light_contribution(total, pbr_evaluate_light(material, surface, light));
    }

    return total;
}

// Simple ambient fallback rather than a sampled environment. Roughness reduces
// its approximate specular contribution; IBL/GI can replace this function's result.
PBRLightContribution pbr_evaluate_ambient_lighting(MaterialInfo material, vec3 ambient)
{
    PBRLightContribution result;
    result.diffuse = material.diffuseColor * ambient;
    result.specular = material.f0 * ambient * (1.0 - 0.5 * material.perceptualRoughness);
    return result;
}

// Material AO, SSAO and GI visibility attenuate indirect lighting only.
// Any per-light shadow visibility must already be applied to direct lighting.
vec3 pbr_compose_lighting(PBRMaterial material, PBRLighting lighting,
                          float diffuse_visibility, float specular_visibility)
{
    if (material.unlit)
    {
        return material.baseColor.rgb;
    }

    vec3 color = lighting.direct.diffuse + lighting.direct.specular;
    color += lighting.indirect.diffuse * diffuse_visibility;
    color += lighting.indirect.specular * specular_visibility;
    color += material.emissive;
    return color;
}

#endif
