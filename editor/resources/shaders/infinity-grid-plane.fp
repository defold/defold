#version 140

in highp vec2 var_plane_position;
in highp vec3 var_eye_space_position;

uniform fragment_uniforms {
    lowp vec4 grid_color;
    // xy: line spacing along each plane axis, z: opacity.
    highp vec4 grid_tier;
    // xy: minimum corner, zw: maximum corner of the lines, in plane coordinates.
    highp vec4 grid_bounds;
    highp vec4 fog_parameters;
};

out vec4 out_color;

// Coverage of one-pixel-wide lines at every integer of the given coordinate
// between coord_min and coord_max, after Ben Golus's Pristine Grid:
// https://gist.github.com/bgolus/d49651f52b1dcf82f70421ba922ed064
// Screen-space derivatives set the line width on each axis. Lines closer than
// two pixels blend into their average coverage. Lines also fade over one pixel
// at their ends.
float grid_coverage(vec2 coord, vec2 coord_min, vec2 coord_max) {
    vec4 coord_ddxy = vec4(dFdx(coord), dFdy(coord));
    vec2 coord_deriv = max(vec2(length(coord_ddxy.xz), length(coord_ddxy.yw)), vec2(0.000001));
    vec2 line_width = min(coord_deriv, vec2(1.0));
    bvec2 invert_line = greaterThan(line_width, vec2(0.5));
    vec2 target_width = mix(line_width, 1.0 - line_width, invert_line);
    vec2 draw_width = min(max(target_width, coord_deriv), vec2(0.5));
    vec2 line_aa = coord_deriv;
    vec2 nearest_line = clamp(floor(coord + 0.5), coord_min, coord_max);
    vec2 line_distance = 2.0 * abs(coord - nearest_line);
    vec2 grid_coord = mix(line_distance, 1.0 - line_distance, invert_line);
    vec2 grid = 1.0 - smoothstep(draw_width - line_aa, draw_width + line_aa, grid_coord);
    grid *= clamp(target_width / draw_width, 0.0, 1.0);
    grid = mix(grid, target_width, clamp(coord_deriv * 2.0 - 1.0, 0.0, 1.0));
    grid = mix(grid, 1.0 - grid, invert_line);
    grid *= 1.0 - smoothstep(vec2(0.125), vec2(0.25), coord_deriv);
    vec2 outside = max(max(coord_min - coord, coord - coord_max), 0.0) / coord_deriv;
    vec2 inside = 1.0 - min(outside, 1.0);
    grid *= inside.yx;
    return mix(grid.x, 1.0, grid.y);
}

void main() {
    vec2 coord_min = floor(grid_bounds.xy / grid_tier.xy + 0.5);
    vec2 coord_max = floor(grid_bounds.zw / grid_tier.xy + 0.5);
    float coverage = grid_coverage(var_plane_position / grid_tier.xy, coord_min, coord_max);
    float alpha = grid_color.a * grid_tier.z * coverage;

    float fog_start = fog_parameters.x;
    float fog_end = fog_parameters.y;
    float fog_enabled = fog_parameters.z;
    float fog_range = max(fog_end - fog_start, 0.000001);
    float fog_distance = length(var_eye_space_position);
    float fog_factor = clamp((fog_end - fog_distance) / fog_range, 0.0, 1.0);
    fog_factor = mix(1.0, fog_factor, fog_enabled);
    out_color = vec4(grid_color.rgb, alpha * fog_factor);
}
