#version 140
in vec4 var_color;
in vec2 var_decoration;
out vec4 out_fragColor;
void main()
{
    float mask = var_decoration.y > 0.0 ? 1.0 - step(var_decoration.y, fract(var_decoration.x)) : 1.0;
    out_fragColor = var_color * mask;
}
