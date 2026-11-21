#version 450
#extension GL_GOOGLE_include_directive : require
#include "gltf_common.glsl"
layout(location = 0) in vec3 world_position;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0, std140) uniform Parameters { vec4 display; };
layout(set = 0, binding = 1) uniform textureCube environment;
layout(set = 0, binding = 2) uniform sampler environment_sampler;
void main()
{
    vec3 normal = normalize(world_position);
    vec3 view = normalize(vec3(0,0,3.5) - world_position);
    vec3 radiance = textureLod(samplerCube(environment, environment_sampler), reflect(-view, normal), 0.0).rgb;
    // Algebraically equivalent to exposure then Reinhard, without HDR overflow.
    color = vec4(pbr_linear_to_srgb(radiance / (vec3(exp2(-display.z)) + radiance)), 1.0);
}
