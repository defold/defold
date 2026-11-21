#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec3 cube_direction;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform texture2D environment;
layout(set = 0, binding = 1) uniform sampler environment_sampler;
#include "panorama.glsl"
void main()
{
    vec3 dx = dFdx(cube_direction), dy = dFdy(cube_direction);
    vec3 average = vec3(0);
    float total = 0;
    // Integrate each source cube texel's footprint; a single panorama lookup can
    // miss tiny lights during reprojection. Weight by the cube's angular Jacobian.
    for (int y = 0; y < 8; ++y)
    {
        for (int x = 0; x < 8; ++x)
        {
            vec3 d = cube_direction + dx * ((float(x) + 0.5) / 8.0 - 0.5) + dy * ((float(y) + 0.5) / 8.0 - 0.5);
            float weight = pow(dot(d,d), -1.5);
            total += weight;
            average = mix(average, sample_panorama(d), weight / total);
        }
    }
    color = vec4(average, 1);
}
