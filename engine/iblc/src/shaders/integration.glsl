const float PI = 3.14159265358979323846;
vec2 hammersley(uint i, uint count)
{
    return vec2(float(i) / float(count), float(bitfieldReverse(i)) * 2.3283064365386963e-10);
}
vec3 ggx_half_vector(vec2 xi, float alpha)
{
    float phi = 2.0 * PI * xi.x;
    float cos_theta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
    float sin_theta = sqrt(max(0.0, 1.0 - cos_theta * cos_theta));
    return vec3(cos(phi) * sin_theta, sin(phi) * sin_theta, cos_theta);
}
// Same height-correlated Smith visibility as builtins/materials/gltf_brdf.glsl.
float visibility_ggx(float nl, float nv, float alpha)
{
    float a2 = alpha * alpha;
    float gv = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    float gl = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    return gv + gl > 0.0 ? 0.5 / (gv + gl) : 0.0;
}
