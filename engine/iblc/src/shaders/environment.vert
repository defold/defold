#version 450

layout(location = 0) in vec2 position;
layout(location = 1) in vec3 direction;
layout(location = 0) out vec3 cube_direction;

void main()
{
    gl_Position = vec4(position, 0.0, 1.0);
    cube_direction = direction;
}
