#version 140
#extension GL_EXT_samplerless_texture_functions : require

#include "/builtins/fonts/font-vector-slug.glsl"

uniform test_uniforms { vec4 samples; };
out vec4 color;

void main()
{
    int i = int(gl_FragCoord.x);
    int code = CalcRootCode(samples[i % 4], samples[(i / 4) % 4], samples[i / 16]);
    color = vec4(float(code & 1), float((code >> 8) & 1), 0.0, 1.0);
}
