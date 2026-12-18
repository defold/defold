#version 140

in mediump vec2 var_texcoord0;

out vec4 out_fragColor;

uniform mediump sampler2D tex0;
uniform mediump sampler2D pattern;

uniform fs_uniforms
{
    mediump vec4 tint;
    mediump vec4 pattern_scale;
};

void main()
{
    vec4 base = texture(tex0, var_texcoord0);
    vec4 pat = texture(pattern, var_texcoord0 * pattern_scale.xy);
    out_fragColor = vec4(mix(base.rgb, pat.rgb, 0.6) * tint.rgb, 1.0);
}
