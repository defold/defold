#version 140

in mediump vec2 var_texcoord0;

out vec4 out_fragColor;

uniform mediump sampler2D tex0;

uniform fs_uniforms
{
    mediump vec4 cb_color;
};

void main()
{
    vec4 t = texture(tex0, var_texcoord0);
    out_fragColor = vec4(mix(cb_color.rgb, t.rgb, 0.25), 1.0);
}
