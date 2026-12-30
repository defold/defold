#version 140

in mediump vec4 var_shadow;

out vec4 out_fragColor;

void main()
{
    out_fragColor = var_shadow;
}
