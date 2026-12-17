#version 450
#extension GL_GOOGLE_include_directive : require
#include "gltf_material.glsl"
#include "gltf_lighting.glsl"
layout(location = 0) in vec3 world_position;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0, std140) uniform Parameters { vec4 display; vec4 material_params; vec4 diffuse_sh[9]; };
layout(set = 0, binding = 1) uniform textureCube environment;
layout(set = 0, binding = 2) uniform sampler environment_sampler;
layout(set = 0, binding = 3) uniform textureCube irradiance;
layout(set = 0, binding = 4) uniform sampler irradiance_sampler;
layout(set = 0, binding = 5) uniform texture2D brdf_lut;
layout(set = 0, binding = 6) uniform sampler brdf_sampler;
#include "ibl_sampling.glsl"

// Coefficients already include the Lambertian convolution and division by pi.
vec3 evaluate_diffuse_sh(vec3 n)
{
    vec3 light = diffuse_sh[0].rgb + diffuse_sh[1].rgb * n.y + diffuse_sh[2].rgb * n.z + diffuse_sh[3].rgb * n.x
               + diffuse_sh[4].rgb * (n.x * n.y) + diffuse_sh[5].rgb * (n.y * n.z)
               + diffuse_sh[6].rgb * (3.0 * n.z * n.z - 1.0) + diffuse_sh[7].rgb * (n.x * n.z)
               + diffuse_sh[8].rgb * (n.x * n.x - n.y * n.y);
    return max(light, vec3(0));
}

PBRLightContribution pbr_evaluate_ibl(MaterialInfo material, PBRSurface surface)
{
    vec3 n = surface.worldNormal, v = surface.worldView;
    float nv = max(dot(n,v), PBR_EPSILON);
    float roughness = material.perceptualRoughness;
    vec3 diffuse_light = display.w > 0.5 ? evaluate_diffuse_sh(n) : cube_level(irradiance,irradiance_sampler,n,0);
    vec3 specular_light = cube_filtered(environment,environment_sampler,reflect(-v,n),roughness * (2.0 - roughness) * material_params.z);
    vec2 dfg = brdf_filtered(vec2(nv,roughness));
    // Split-sum specular uses the same correlated Smith GGX BRDF as the baker.
    // Diffuse uses the usual roughness-aware Schlick approximation for energy sharing.
    vec3 dielectric_fresnel = pbr_evaluate_fresnel_schlick(material.dielectricF0,
        max(vec3(1.0 - roughness), material.dielectricF0), nv);
    PBRLightContribution result;
    // Irradiance already contains E/pi; diffuseColor already contains (1-metallic).
    result.diffuse = diffuse_light * material.diffuseColor * (vec3(1) - material.specularWeight * dielectric_fresnel);
    result.specular = specular_light * material.specularWeight * (material.f0 * dfg.x + material.f90 * dfg.y);
    return result;
}

void main()
{
    vec3 normal = normalize(world_position);
    vec3 view = normalize(vec3(0,0,3.5) - world_position);
    vec3 radiance;
    if (material_params.w > 0.5)
    {
        // Retain the first increment's unfiltered reflection diagnostic.
        radiance = textureLod(samplerCube(environment,environment_sampler),reflect(-view,normal),0.0).rgb;
    }
    else
    {
        // Adapted from gltf.fp: explicit material and procedural sphere surface,
        // followed by the unchanged material derivation and lighting composition.
        PBRMaterial inputs;
        inputs.baseColor = vec4(0.8,0.8,0.8,1);
        inputs.emissive = vec3(0); inputs.metallic = material_params.x; inputs.roughness = material_params.y;
        inputs.occlusion = 1.0; inputs.alphaCutoff = 0.0; inputs.alphaMode = PBR_ALPHA_OPAQUE;
        inputs.doubleSided = false; inputs.unlit = false;
        mat4 view_matrix = mat4(1);
        view_matrix[3].z = -3.5;
        PBRSurface surface = pbr_create_surface(world_position - vec3(0,0,3.5), normal, normal, view, false, true, view_matrix);
        MaterialInfo material = pbr_create_material_info(inputs);
        PBRLighting lighting = pbr_create_lighting();
        lighting.indirect = pbr_evaluate_ibl(material,surface);
        radiance = pbr_compose_lighting(inputs,lighting,inputs.occlusion,inputs.occlusion);
    }
    color = vec4(pbr_linear_to_srgb(radiance / (vec3(exp2(-display.z)) + radiance)), 1.0);
}
