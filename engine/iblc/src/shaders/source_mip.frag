#version 450
layout(location = 0) in vec3 cube_direction;
layout(location = 0) out vec4 color;
// x = previous source mip.
layout(set = 0, binding = 0, std140) uniform Parameters { vec4 bake_params; };
layout(set = 0, binding = 1) uniform textureCube environment;
layout(set = 0, binding = 2) uniform sampler environment_sampler;
float area_element(float u, float v)
{
    return atan(u * v, sqrt(u*u + v*v + 1.0));
}
void main()
{
    int mip = int(bake_params.x);
    float size = float(textureSize(samplerCube(environment, environment_sampler), mip).x);
    vec3 dx = dFdx(cube_direction), dy = dFdy(cube_direction);
    vec3 right = normalize(dx), down = normalize(dy);
    vec3 average = vec3(0);
    float total = 0;
    for (int y = 0; y < 2; ++y)
    {
        for (int x = 0; x < 2; ++x)
        {
            vec3 d = cube_direction + dx * (float(x) * 0.5 - 0.25) + dy * (float(y) * 0.5 - 0.25);
            float u = dot(d, right), v = dot(d, down), half_texel = 1.0 / size;
            float weight;
            // The Jacobian is accurate for small texels and avoids subtracting nearly
            // equal angles at high resolutions; use exact areas for the coarse mips.
            if (size > 32.0)
            {
                weight = pow(dot(d,d), -1.5);
            }
            else
            {
                weight = area_element(u+half_texel,v+half_texel) - area_element(u-half_texel,v+half_texel)
                       - area_element(u+half_texel,v-half_texel) + area_element(u-half_texel,v-half_texel);
            }
            total += weight;
            vec3 radiance = textureLod(samplerCube(environment,environment_sampler), d, float(mip)).rgb;
            average = mix(average, radiance, weight / total);
        }
    }
    color = vec4(average, 1);
}
