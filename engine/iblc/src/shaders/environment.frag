#version 450

layout(location = 0) in vec3 cube_direction;
layout(set = 0, binding = 0) uniform texture2D environment;
layout(set = 0, binding = 1) uniform sampler environment_sampler;
layout(location = 0) out vec4 color;

void main()
{
    vec3 d = normalize(cube_direction);
    const float pi = 3.14159265358979323846;
    // Input rows start at the north pole. +X is at u=0.5, +Z at u=0.75.
    // Longitude is arbitrary at an exact pole; avoid the undefined atan(0, 0).
    float longitude = d.x == 0.0 && d.z == 0.0 ? 0.0 : atan(d.z, d.x);
    vec2 uv = vec2(longitude / (2.0 * pi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / pi);
    vec2 size = vec2(textureSize(sampler2D(environment, environment_sampler), 0));
    vec2 p = uv * size - 0.5;
    vec2 f = fract(p);
    vec2 a = (floor(p) + 0.5) / size;
    vec2 step_uv = 1.0 / size;
    // Explicit bilinear filtering with a nearest sampler also works on GPUs
    // without hardware filtering of RGBA32F. U repeats; V clamps at the poles.
    vec3 c00 = textureLod(sampler2D(environment, environment_sampler), a, 0.0).rgb;
    vec3 c10 = textureLod(sampler2D(environment, environment_sampler), a + vec2(step_uv.x, 0.0), 0.0).rgb;
    vec3 c01 = textureLod(sampler2D(environment, environment_sampler), a + vec2(0.0, step_uv.y), 0.0).rgb;
    vec3 c11 = textureLod(sampler2D(environment, environment_sampler), a + step_uv, 0.0).rgb;
    color = vec4(mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y), 1.0);
}
