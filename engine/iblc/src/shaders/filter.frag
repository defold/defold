#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec3 cube_direction;
layout(location = 0) out vec4 color;
// x = perceptual roughness, y = sample count, z = diffuse(0)/specular(1).
layout(set = 0, binding = 0, std140) uniform Parameters { vec4 bake_params; };
layout(set = 0, binding = 1) uniform texture2D environment;
layout(set = 0, binding = 2) uniform sampler environment_sampler;
#include "panorama.glsl"
#include "integration.glsl"
void main()
{
    vec3 n = normalize(cube_direction);
    vec3 up = abs(n.z) < 0.999 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 tangent = normalize(cross(up, n));
    vec3 bitangent = cross(n, tangent);
    uint count = uint(bake_params.y);
    float alpha = bake_params.x * bake_params.x;
    vec3 average = vec3(0);
    float total_weight = 0.0;
    for (uint i = 0u; i < count; ++i)
    {
        vec2 xi = hammersley(i, count);
        vec3 local_direction;
        float weight;
        if (bake_params.z < 0.5)
        {
            // Cosine-weighted hemisphere: the mean is irradiance divided by pi.
            float radius = sqrt(xi.y);
            local_direction = vec3(radius * cos(2.0 * PI * xi.x), radius * sin(2.0 * PI * xi.x), sqrt(1.0 - xi.y));
            weight = 1.0;
        }
        else
        {
            // Split-sum environment prefilter uses V=N and a GGX-distributed H.
            vec3 h = ggx_half_vector(xi, alpha);
            local_direction = 2.0 * h.z * h - vec3(0,0,1);
            weight = max(local_direction.z, 0.0);
        }
        if (weight > 0.0)
        {
            vec3 direction = tangent * local_direction.x + bitangent * local_direction.y + n * local_direction.z;
            vec3 radiance = sample_panorama(direction);
            total_weight += weight;
            // A running mean avoids overflowing when summing bright HDR samples.
            average = mix(average, radiance, weight / total_weight);
        }
    }
    color = vec4(max(average, vec3(0)), 1.0);
}
