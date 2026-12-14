#version 140
in vec2 var_texcoord0;
out vec4 out_fragColor;
uniform sampler2D texture_sampler;
void main()
{
    out_fragColor = texture(texture_sampler, var_texcoord0);
}
