#version 430

// Inputs:
//   Bounds (binding 0): eight 32-bit words per GPU slot. Word 0 is a uint type;
//   words 1-7 are floats. Unused words are zero.
//     NONE   (0): words 1-7 unused; the candidate is not drawn.
//     SPHERE (1): words 1-3 = world center.xyz; 4 = radius squared; 5-7 unused.
//     AABB   (2): words 1-3 = world center.xyz; 4-6 = half extents.xyz; 7 unused.
//     OBB    (3): words 1-3 = local center.xyz; 4-6 = half extents.xyz; 7 unused.
//   OBB tests transform the center and half-edge vectors using Worlds[slot].
//   Worlds (binding 1): one column-major mat4 transform per GPU slot.
//   Slots (binding 2): candidate GPU slots in the order they must be drawn.
//   Constants (binding 5): world-space frustum planes, candidate count, output
//   stride and matrix offsets, view matrix, output mode and compaction pass.
//
// Outputs:
//   Instances (binding 3): visible slot IDs for a visible-ID shader, or world
//   and optional view-space normal matrices at the requested instance offsets.
//   Both outputs preserve the candidate order in Slots.
//   Arguments (binding 4): indexed indirect words [index count, instance count,
//   first index, base vertex, base instance]. This shader writes word 1 (the
//   visible instance count); the renderer supplies the other four words.
//   Batches over 128 candidates use the following words for per-group counts,
//   visibility masks and scan offsets across test, scan and scatter dispatches.

// Must match dmRender::BoundingVolumeType.
const uint BOUNDING_VOLUME_NONE = 0u;
const uint BOUNDING_VOLUME_SPHERE = 1u;
const uint BOUNDING_VOLUME_AABB = 2u;
const uint BOUNDING_VOLUME_OBB = 3u;

// Must match dmRender::CullingPass.
const uint CULLING_PASS_TEST = 0u;
const uint CULLING_PASS_SCAN = 1u;
const uint CULLING_PASS_SCATTER = 2u;

layout(local_size_x = 128, local_size_y = 1, local_size_z = 1) in;

layout(std430, binding = 0) readonly buffer Bounds
{
    uint bounds_words[];
};

layout(std430, binding = 1) readonly buffer Worlds
{
    float world_words[];
};

layout(std430, binding = 2) readonly buffer Slots
{
    uint slots[];
};

layout(std430, binding = 3) writeonly buffer Instances
{
    uint instance_words[];
};

layout(std430, binding = 4) buffer Arguments
{
    uint arguments[];
};

layout(std140, binding = 5) uniform Constants
{
    vec4 frustum_planes[6];
    // Candidate count, plane count (zero disables culling), output word stride,
    // and world matrix word offset (negative when the layout omits it).
    vec4 culling_params;
    // Normal matrix word offset (negative when absent), visible-ID output flag,
    // normal matrix dimension (3 or 4), and compaction pass.
    vec4 instance_params;
    mat4 view;
};

vec3 read_vec3(uint offset)
{
    return vec3(
        uintBitsToFloat(bounds_words[offset]),
        uintBitsToFloat(bounds_words[offset + 1]),
        uintBitsToFloat(bounds_words[offset + 2])
    );
}

bool visible(uint offset, uint type, mat4 world)
{
    vec3 center = read_vec3(offset + 1);
    vec3 extents = read_vec3(offset + 4);
    vec3 edge0 = vec3(0.0);
    vec3 edge1 = vec3(0.0);
    vec3 edge2 = vec3(0.0);

    if (type == BOUNDING_VOLUME_OBB)
    {
        center = (world * vec4(center, 1.0)).xyz;
        // Half-edge vectors preserve negative/nonuniform scale and shear.
        edge0 = world[0].xyz * extents.x;
        edge1 = world[1].xyz * extents.y;
        edge2 = world[2].xyz * extents.z;
    }

    for (uint i = 0; i < uint(culling_params.y); ++i)
    {
        vec4 plane = frustum_planes[i];
        float distance = dot(plane.xyz, center) + plane.w;

        if (type == BOUNDING_VOLUME_SPHERE)
        {
            float radius_squared = uintBitsToFloat(bounds_words[offset + 4]);
            if (distance < 0.0 && distance * distance > radius_squared)
            {
                return false;
            }
        }
        else
        {
            float radius;
            if (type == BOUNDING_VOLUME_AABB)
            {
                radius = dot(abs(plane.xyz), extents);
            }
            else
            {
                radius = abs(dot(plane.xyz, edge0)) + abs(dot(plane.xyz, edge1)) + abs(dot(plane.xyz, edge2));
            }

            if (distance + radius < 0.0)
            {
                return false;
            }
        }
    }

    return true;
}

mat4 read_world(uint slot)
{
    mat4 world;
    for (uint column = 0; column < 4; ++column)
    {
        for (uint row = 0; row < 4; ++row)
        {
            world[column][row] = world_words[slot * 16 + column * 4 + row];
        }
    }
    return world;
}

void write_instance(uint slot, mat4 world, uint index)
{
    uint destination = index * uint(culling_params.z);

    // Visible-ID shaders fetch persistent transforms, so only the slot is output.
    if (instance_params.y > 0.0)
    {
        instance_words[destination] = slot;
        return;
    }

    // A nonnegative word offset means the instance layout contains a world matrix.
    if (culling_params.w >= 0.0)
    {
        for (uint i = 0; i < 16; ++i)
        {
            instance_words[destination + uint(culling_params.w) + i] = floatBitsToUint(world[i / 4][i % 4]);
        }
    }

    // A nonnegative offset requests an inverse-transpose view-space normal matrix.
    if (instance_params.x >= 0.0)
    {
        // Adreno 530 rejects the optimized matrix multiply when the world
        // matrix comes from an OpPhi. Compute view * world one column at a time.
        mat4 view_world = mat4(view * world[0], view * world[1], view * world[2], view * world[3]);
        mat4 normal = transpose(inverse(view_world));
        uint dimension = uint(instance_params.z);
        for (uint i = 0; i < dimension * dimension; ++i)
        {
            instance_words[destination + uint(instance_params.x) + i] = floatBitsToUint(normal[i / dimension][i % dimension]);
        }
    }
}

// Each workgroup stores a count and a 128-bit visibility mask after the five
// indirect arguments. A single group needs no scratch storage or extra dispatch.
const uint GROUP_SIZE = 128u;
const uint GROUP_WORDS = 5u;
const uint ARGUMENT_WORDS = 5u;
shared uint visibility[4];
shared uint totals[128];

// One workgroup converts counts to exclusive offsets. Each lane owns a contiguous
// range of groups, so the scan costs linear work even for very large batches.
void scan_counts(uint groups, uint lane)
{
    uint length = (groups + GROUP_SIZE - 1u) / GROUP_SIZE;
    uint begin = lane * length;
    uint end = min(begin + length, groups);
    uint sum = 0u;
    for (uint i = begin; i < end; ++i)
    {
        sum += arguments[ARGUMENT_WORDS + i * GROUP_WORDS];
    }
    totals[lane] = sum;
    barrier();

    if (lane == 0u)
    {
        uint count = 0u;
        for (uint i = 0u; i < GROUP_SIZE; ++i)
        {
            uint value = totals[i];
            totals[i] = count;
            count += value;
        }
        arguments[1] = count;
    }
    barrier();

    uint offset = totals[lane];
    for (uint i = begin; i < end; ++i)
    {
        uint word = ARGUMENT_WORDS + i * GROUP_WORDS;
        uint value = arguments[word];
        arguments[word] = offset;
        offset += value;
    }
}

void main()
{
    uint count = uint(culling_params.x);
    uint lane = gl_LocalInvocationID.x;
    uint index = gl_GlobalInvocationID.x;
    uint group = ARGUMENT_WORDS + gl_WorkGroupID.x * GROUP_WORDS;
    uint word = lane / 32u;
    uint bit = 1u << (lane % 32u);
    uint pass = uint(instance_params.w);

    if (pass == CULLING_PASS_SCAN)
    {
        scan_counts((count + GROUP_SIZE - 1u) / GROUP_SIZE, lane);
        return;
    }

    uint slot = 0u;
    mat4 world;
    if (lane < 4u)
    {
        visibility[lane] = 0u;
        if (pass == CULLING_PASS_SCATTER)
        {
            visibility[lane] = arguments[group + 1u + lane];
        }
    }
    barrier();

    if (pass == CULLING_PASS_TEST)
    {
        if (index < count)
        {
            slot = slots[index];
            uint offset = slot * 8u;
            uint type = bounds_words[offset];
            world = read_world(slot);
            if (type != BOUNDING_VOLUME_NONE && visible(offset, type, world))
            {
                atomicOr(visibility[word], bit);
            }
        }
        barrier();

        if (lane == 0u)
        {
            uint total = 0u;
            for (uint i = 0u; i < 4u; ++i)
            {
                total += uint(bitCount(visibility[i]));
            }
            if (count > GROUP_SIZE)
            {
                arguments[group] = total;
            }
            else
            {
                arguments[1] = total;
            }
        }
        if (count > GROUP_SIZE)
        {
            if (lane < 4u)
            {
                arguments[group + 1u + lane] = visibility[lane];
            }
            return;
        }
    }

    if ((visibility[word] & bit) == 0u)
    {
        return;
    }

    // Count visible predecessors, preserving the CPU's gl_InstanceIndex order.
    uint destination = uint(bitCount(visibility[word] & (bit - 1u)));
    for (uint i = 0u; i < word; ++i)
    {
        destination += uint(bitCount(visibility[i]));
    }
    if (pass == CULLING_PASS_SCATTER)
    {
        destination += arguments[group];
        slot = slots[index];
        world = read_world(slot);
    }
    write_instance(slot, world, destination);
}
