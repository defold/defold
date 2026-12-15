#version 140
in vec2 var_texcoord0;
in vec4 var_color;
out vec4 out_fragColor;
uniform sampler2D texture_sampler;
void main()
{
    out_fragColor = var_color * texture(texture_sampler, var_texcoord0);
}
