// Manual filtering keeps native RGBA32F precision and does not require float32
// hardware filtering. Cube taps can cross a face edge via the direction vector.
vec3 cube_level(textureCube env, sampler state, vec3 direction, int mip)
{
    vec3 d = normalize(direction), a = abs(d);
    vec3 forward, right, down;
    if (a.x >= a.y && a.x >= a.z)
    {
        forward = vec3(sign(d.x),0,0); right = vec3(0,0,-sign(d.x)); down = vec3(0,-1,0);
    }
    else if (a.y >= a.z)
    {
        forward = vec3(0,sign(d.y),0); right = vec3(1,0,0); down = vec3(0,0,sign(d.y));
    }
    else
    {
        forward = vec3(0,0,sign(d.z)); right = vec3(sign(d.z),0,0); down = vec3(0,-1,0);
    }
    vec2 uv = vec2(dot(d,right), dot(d,down)) / dot(d,forward) * 0.5 + 0.5;
    float size = float(textureSize(samplerCube(env,state), mip).x);
    vec2 p = uv * size - 0.5, f = fract(p);
    vec2 corner = (floor(p) + 0.5) / size * 2.0 - 1.0;
    float step_uv = 2.0 / size;
    vec3 c00 = textureLod(samplerCube(env,state), forward + corner.x*right + corner.y*down, float(mip)).rgb;
    vec3 c10 = textureLod(samplerCube(env,state), forward + (corner.x+step_uv)*right + corner.y*down, float(mip)).rgb;
    vec3 c01 = textureLod(samplerCube(env,state), forward + corner.x*right + (corner.y+step_uv)*down, float(mip)).rgb;
    vec3 c11 = textureLod(samplerCube(env,state), forward + (corner.x+step_uv)*right + (corner.y+step_uv)*down, float(mip)).rgb;
    return mix(mix(c00,c10,f.x), mix(c01,c11,f.x), f.y);
}
vec3 cube_filtered(textureCube env, sampler state, vec3 direction, float lod)
{
    int low = int(floor(lod)), high = int(ceil(lod));
    return mix(cube_level(env,state,direction,low), cube_level(env,state,direction,high), fract(lod));
}
vec2 brdf_filtered(vec2 uv)
{
    vec2 size = vec2(textureSize(sampler2D(brdf_lut,brdf_sampler), 0));
    vec2 p = uv * size - 0.5, f = fract(p), a = (floor(p) + 0.5) / size, step_uv = 1.0 / size;
    vec2 c00 = textureLod(sampler2D(brdf_lut,brdf_sampler), a, 0.0).rg;
    vec2 c10 = textureLod(sampler2D(brdf_lut,brdf_sampler), a+vec2(step_uv.x,0), 0.0).rg;
    vec2 c01 = textureLod(sampler2D(brdf_lut,brdf_sampler), a+vec2(0,step_uv.y), 0.0).rg;
    vec2 c11 = textureLod(sampler2D(brdf_lut,brdf_sampler), a+step_uv, 0.0).rg;
    return mix(mix(c00,c10,f.x), mix(c01,c11,f.x), f.y);
}
