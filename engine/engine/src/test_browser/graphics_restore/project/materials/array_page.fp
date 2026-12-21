#version 140

in mediump vec2 var_texcoord0;

out vec4 out_fragColor;

uniform mediump sampler2DArray tex0;

uniform fs_uniforms
{
    mediump vec4 page;
};

void main()
{
    out_fragColor = texture(tex0, vec3(var_texcoord0, page.x));
}
