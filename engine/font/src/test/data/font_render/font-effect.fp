#version 140

#include "/builtins/fonts/font-effect.glsl"

// A custom varying name guards against the helper reading a global var_effect.
in highp vec4 test_coordinates;
in vec4 test_face_color;
in float test_mode;
out vec4 out_color;

void main()
{
    out_color = test_mode < 0.5 ? font_effect_color(test_coordinates)
                                : font_effect_face_color(test_coordinates, test_face_color, test_mode > 1.5);
}
