#version 140

in mediump vec2 var_texcoord0;

out vec4 out_fragColor;

uniform mediump sampler2D tex0;

uniform fs_uniforms
{
    mediump vec4 late_color;
};

void main()
{
    out_fragColor = vec4(texture(tex0, var_texcoord0).bgr * late_color.rgb, 1.0);
}
