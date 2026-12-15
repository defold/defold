// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#ifndef DEFOLD_LIGHTING_GLSL
#define DEFOLD_LIGHTING_GLSL

#ifndef MAX_LIGHT_COUNT
#define MAX_LIGHT_COUNT 8
#endif

#define LIGHT_DIRECTIONAL 0
#define LIGHT_POINT       1
#define LIGHT_SPOT        2
#define LIGHT_AREA        4

#include "/builtins/materials/area_lighting.glsl"

#ifdef EDITOR
uniform Light
{
    vec4 position;
    vec4 color;
    vec4 direction_range;
    vec4 params;
} lights[MAX_LIGHT_COUNT];

uniform LightBuffer
{
    vec4 light_info;
};
#else
struct Light
{
    vec4 position;
    vec4 color;
    vec4 direction_range;
    vec4 params;
};

uniform LightBuffer
{
    // xyz: ambient light, w: number of active lights
    vec4  light_info;
    Light lights[MAX_LIGHT_COUNT];
};
#endif

// Shared bindings and light sampling; no material model or fragment inputs.
const float LIGHT_EPSILON = 0.00001;

vec3 light_normalize(vec3 direction)
{
    float length_squared = dot(direction, direction);
    return length_squared > LIGHT_EPSILON * LIGHT_EPSILON ? direction * inversesqrt(length_squared) : vec3(0.0);
}

vec3 world_to_view_point(vec3 p, mat4 view_matrix)
{
    return (view_matrix * vec4(p, 1.0)).xyz;
}

vec3 world_to_view_dir(vec3 d, mat4 view_matrix)
{
    return light_normalize(mat3(view_matrix) * d);
}

int light_count()
{
    // Older GLSL targets only support the floating-point clamp overload.
    return int(clamp(light_info.w, 0.0, float(MAX_LIGHT_COUNT)));
}

vec3 ambient_light()
{
    return light_info.xyz;
}

// Area-only layout: position.w + direction_range.xyz store the quaternion;
// params.zw store the full width/height. Intensity is emitted surface brightness.
float area_light_geometry(int index, vec3 view_position, mat4 view_matrix, out vec3 corners[4])
{
    float range = lights[index].direction_range.w;
    vec2 size = lights[index].params.zw;
    if (range <= 0.0 || size.x <= 0.0 || size.y <= 0.0)
    {
        return 0.0;
    }

    vec4 orientation = vec4(lights[index].direction_range.xyz, lights[index].position.w);
    vec3 right = world_to_view_dir(area_light_rotate(orientation, vec3(1.0, 0.0, 0.0)), view_matrix);
    vec3 up = world_to_view_dir(area_light_rotate(orientation, vec3(0.0, 1.0, 0.0)), view_matrix);
    vec3 to_center = world_to_view_point(lights[index].position.xyz, view_matrix) - view_position;
    // +Z faces away from the emitting side. Coplanar points have zero response.
    vec3 back = cross(right, up);
    if (dot(back, to_center) <= 0.0)
    {
        return 0.0;
    }

    vec2 half_size = 0.5 * size;
    vec2 closest = clamp(vec2(dot(-to_center, right), dot(-to_center, up)), -half_size, half_size);
    float distance_to_light = length(to_center + right * closest.x + up * closest.y);
    float attenuation = clamp(1.0 - distance_to_light / range, 0.0, 1.0);
    if (attenuation <= 0.0)
    {
        return 0.0;
    }

    area_light_corners(to_center, right * half_size.x, up * half_size.y, corners);
    return attenuation * attenuation;
}

// Produces a view-space surface-to-light direction and attenuated radiance.
// Keep the index available to callers for per-light shadow/probe metadata.
void sample_punctual_light(int index, vec3 view_position, mat4 view_matrix,
                           out vec3 direction, out vec3 radiance)
{
    direction = vec3(0.0);
    radiance = vec3(0.0);
    int type = int(lights[index].params.x);
    float attenuation = 1.0;
    if (type == LIGHT_DIRECTIONAL)
    {
        direction = -world_to_view_dir(lights[index].direction_range.xyz, view_matrix);
    }
    else if (type == LIGHT_POINT || type == LIGHT_SPOT)
    {
        vec3 to_light = world_to_view_point(lights[index].position.xyz, view_matrix) - view_position;
        float distance_to_light = length(to_light);
        direction = light_normalize(to_light);
        float range = max(lights[index].direction_range.w, LIGHT_EPSILON);
        attenuation = clamp(1.0 - distance_to_light / range, 0.0, 1.0);
        attenuation *= attenuation;
        if (type == LIGHT_SPOT)
        {
            vec3 spot_direction = world_to_view_dir(lights[index].direction_range.xyz, view_matrix);
            float outer_cos = cos(0.5 * lights[index].params.w);
            float inner_cos = max(cos(0.5 * lights[index].params.z), outer_cos + LIGHT_EPSILON);
            attenuation *= smoothstep(outer_cos, inner_cos, dot(-direction, spot_direction));
        }
    }
    else
    {
        return;
    }
    radiance = lights[index].color.rgb * lights[index].params.y * attenuation;
}

// A single direction preserves the diffuse integral. Specular materials
// that need the full rectangle can use area_light_geometry directly.
void sample_light(int index, vec3 view_position, vec3 normal, mat4 view_matrix,
                  out vec3 direction, out vec3 radiance)
{
    if (int(lights[index].params.x) != LIGHT_AREA)
    {
        sample_punctual_light(index, view_position, view_matrix, direction, radiance);
        return;
    }

    direction = vec3(0.0);
    radiance = vec3(0.0);
    vec3 corners[4];
    float attenuation = area_light_geometry(index, view_position, view_matrix, corners);
    if (attenuation > 0.0)
    {
        vec3 integral = area_light_integral(normal, corners);
        float magnitude = length(integral);
        if (magnitude > 0.0)
        {
            direction = integral / magnitude;
            radiance = lights[index].color.rgb * lights[index].params.y * attenuation * magnitude;
        }
    }
}

// Keep the original sampling API for shaders without a surface normal.
void sample_light(int index, vec3 view_position, mat4 view_matrix,
                  out vec3 direction, out vec3 radiance)
{
    sample_light(index, view_position, vec3(0.0), view_matrix, direction, radiance);
}

vec3 diffuse_lambert(int index, vec3 normal, vec3 view_position, mat4 view_matrix)
{
    vec3 direction;
    vec3 radiance;
    sample_light(index, view_position, normal, view_matrix, direction, radiance);
    if (int(lights[index].params.x) == LIGHT_AREA)
    {
        // Area intensity is emitted radiance. Apply the Lambertian 1/pi here.
        radiance *= 0.3183098861837907;
    }
    return radiance * max(dot(normal, direction), 0.0);
}

vec3 diffuse_lambert(vec3 view_normal, vec3 view_position, mat4 view_matrix)
{
    vec3 total_light = vec3(0.0);
    int count = light_count();

    for (int i = 0; i < MAX_LIGHT_COUNT; ++i)
    {
        if (i >= count)
        {
            break;
        }
        total_light += diffuse_lambert(i, view_normal, view_position, view_matrix);
    }

    return total_light;
}

#endif
