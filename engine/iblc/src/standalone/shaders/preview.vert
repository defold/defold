#version 450
layout(location = 0) in vec3 position;
layout(location = 0) out vec3 world_position;
layout(set = 0, binding = 0, std140) uniform Parameters { vec4 display; vec4 material_params; vec4 diffuse_sh[9]; };
void main()
{
    world_position = position;
    float distance = 3.5 - position.z;
    // Perspective camera at (0,0,3.5), 45 degree vertical FOV, depth in [0,1].
    gl_Position = vec4(position.x * 2.41421356 / display.x,
                       position.y * 2.41421356 * display.y,
                       (10.0 * distance - 1.0) / 9.9, distance);
}
