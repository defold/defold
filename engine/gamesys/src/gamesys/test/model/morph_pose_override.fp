#version 140

uniform sampler2DArray morph_targets;
out vec4 out_fragColor;

void main()
{
    out_fragColor = texture(morph_targets, vec3(0.0));
}
