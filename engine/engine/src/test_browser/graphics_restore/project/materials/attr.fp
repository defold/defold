#version 140

in mediump vec2 var_texcoord0;
in mediump vec4 var_tint;
in mediump vec3 var_normal;

out vec4 out_fragColor;

uniform mediump sampler2D tex0;

void main()
{
    float l = 0.55 + 0.45 * abs(var_normal.z);
    out_fragColor = vec4(texture(tex0, var_texcoord0).rgb * var_tint.rgb * l, 1.0);
}
