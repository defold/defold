#version 140

in vec4 var_position;
uniform sampler2D tex0;
uniform sampler2D tex1;
uniform sampler2D tex2;
uniform sampler2D tex3;
uniform sampler2D tex4;
uniform sampler2D tex5;
uniform sampler2D tex6;
uniform sampler2D tex7;
uniform sampler2D tex8;
uniform sampler2D tex9;
uniform sampler2D tex10;
uniform sampler2D tex11;
uniform sampler2D tex12;
uniform sampler2D tex13;
uniform sampler2D tex14;
uniform sampler2DArray morph_targets;
out vec4 out_fragColor;

void main()
{
    switch (int(var_position.x))
    {
        case 1: out_fragColor = texture(tex1, vec2(0.0)); break;
        case 2: out_fragColor = texture(tex2, vec2(0.0)); break;
        case 3: out_fragColor = texture(tex3, vec2(0.0)); break;
        case 4: out_fragColor = texture(tex4, vec2(0.0)); break;
        case 5: out_fragColor = texture(tex5, vec2(0.0)); break;
        case 6: out_fragColor = texture(tex6, vec2(0.0)); break;
        case 7: out_fragColor = texture(tex7, vec2(0.0)); break;
        case 8: out_fragColor = texture(tex8, vec2(0.0)); break;
        case 9: out_fragColor = texture(tex9, vec2(0.0)); break;
        case 10: out_fragColor = texture(tex10, vec2(0.0)); break;
        case 11: out_fragColor = texture(tex11, vec2(0.0)); break;
        case 12: out_fragColor = texture(tex12, vec2(0.0)); break;
        case 13: out_fragColor = texture(tex13, vec2(0.0)); break;
        case 14: out_fragColor = texture(tex14, vec2(0.0)); break;
        case 15: out_fragColor = texture(morph_targets, vec3(0.0)); break;
        default: out_fragColor = texture(tex0, vec2(0.0)); break;
    }
}
