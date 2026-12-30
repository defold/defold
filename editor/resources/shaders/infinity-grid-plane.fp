#version 140

in highp vec2 var_plane_position;
in highp vec3 var_eye_space_position;

uniform fragment_uniforms {
    lowp vec4 grid_color;
    // xy: line spacing along each plane axis, z: opacity.
    highp vec4 grid_small;
    highp vec4 grid_large;
    lowp vec4 fog_color;
    highp vec4 fog_parameters;
};

out vec4 out_color;

// Coverage of one-pixel-wide lines at every integer of the given coordinate.
// Lines closer than a few pixels blend into their average coverage, so dense
// or distant regions render as an even tint instead of aliasing.
float grid_coverage(vec2 coord) {
    vec2 pixel_size = max(fwidth(coord), vec2(0.000001));
    vec2 pixel_distance = abs(fract(coord - 0.5) - 0.5) / pixel_size;
    vec2 line = 1.0 - min(pixel_distance, 1.0);
    vec2 average = min(pixel_size, 1.0);
    line = mix(line, average, smoothstep(0.25, 0.5, pixel_size));
    return max(line.x, line.y);
}

void main() {
    float small_alpha = grid_small.z * grid_coverage(var_plane_position / grid_small.xy);
    float large_alpha = grid_large.z * grid_coverage(var_plane_position / grid_large.xy);
    float alpha = grid_color.a * (small_alpha + large_alpha * (1.0 - small_alpha));

    float fog_start = fog_parameters.x;
    float fog_end = fog_parameters.y;
    float fog_enabled = fog_parameters.z;
    float fog_range = max(fog_end - fog_start, 0.000001);
    float fog_distance = length(var_eye_space_position);
    float fog_factor = clamp((fog_end - fog_distance) / fog_range, 0.0, 1.0);
    fog_factor = mix(1.0, fog_factor, fog_enabled);
    out_color = vec4(mix(fog_color.rgb, grid_color.rgb, fog_factor), alpha);
}
