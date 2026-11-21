#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec3 cube_direction;
layout(set = 0, binding = 0) uniform texture2D environment;
layout(set = 0, binding = 1) uniform sampler environment_sampler;
layout(location = 0) out vec4 color;
#include "panorama.glsl"
void main() { color = vec4(sample_panorama(cube_direction), 1.0); }
