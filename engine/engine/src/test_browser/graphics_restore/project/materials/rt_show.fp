#version 140

in mediump vec2 var_texcoord0;

out vec4 out_fragColor;

uniform mediump sampler2D rt_tex;

void main()
{
    out_fragColor = vec4(texture(rt_tex, var_texcoord0).rgb, 1.0);
}
