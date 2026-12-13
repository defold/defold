
# The renderer frame

This document describes the steps the renderer takes to produce a draw call.

## Render script

When the user calls `render.draw(pred, {frustum = frustum, constants = constants})` in the [render script](https://defold.com/manuals/render/?q=default.render_script#render) it may generate one or more draw calls.

Also note that each frame, the render script will most often call `render.draw()` multiple times in order to produce multiple effects.

## Render list entries

In the renderer, a render list entry represents a single renderable "thing" (E.g. a single sprite). It holds meta data about the thing and its owner (the component type).

Each frame, each component type (e.g. Sprite, TileMap, Mesh) registers all its enabled render list entries to the renderer.

## Pruning

### Material tags

The predicate in the `render.draw(pred)` call tells the renderer which material tags to select. If a render list entry doesn't has the specified material tags, the entry is skipped.

### Frustum culling

If a frustum is being passed to the draw function (`render.draw(pred, {frustum = frustum})`), each render list entry will be checked if it's intersecting the frustum.
Each component type will calculate this visibility based, allowing each type to choose bounding volume representations (sphere, OBB etc).

### GPU model culling

GPU frustum culling and indexed indirect drawing are enabled by default for eligible instanced models. Set `render.gpu_culling = 0` in `game.project` to disable them. Metal, Vulkan, WebGPU and DirectX 12 support this path on devices with compute shaders, storage buffers and indirect drawing.

The renderer embeds `engine/render/content/culling_instances.cp` and initializes it in `render_gpu_culling.cpp`. Eligible models use indexed geometry, local vertex space and instance attributes containing only world or normal matrices. Skinned models, morph targets, animation data and dynamic vertex attributes use CPU culling.

GPU culling is limited to opaque depth-writing passes with a less, less-equal, greater or greater-equal depth test. Material overrides, blending and stencil tests use the CPU path. The renderer also falls back to CPU culling when GPU batches could exhaust the draw budget before visibility is known, or when storage buffers are unavailable.

The renderer retains bounds and world matrices between frames and uploads changed values. Compute preserves instance order so shaders see the same `gl_InstanceIndex` as conventional instancing. Up to 128 candidates fit in one workgroup. Larger batches first generate visibility masks, then scan group counts and write visible instances in order. The draw consumes the resulting count without CPU readback.

Shaders opt in to fetching matrices through visible IDs with `#define DM_USE_INSTANCE_TRANSFORM_BUFFER`. The optional `/builtins/materials/instance_transforms.glsl` helper supplies the standard transform lookup.

```glsl
#version 430
#define DM_USE_INSTANCE_TRANSFORM_BUFFER
#include "/builtins/materials/instance_transforms.glsl"
in highp vec4 position;
uniform Constants { mat4 view_proj; };
void main()
{
    gl_Position = view_proj * dm_instance_world() * position;
}
```

The include declares an ordinary `mtx_world` instance attribute for conventional drawing. Both Bob and the editor compile the optional variant with `DM_GPU_SUPPORT_INSTANCE_TRANSFORM_BUFFER` for Metal, Vulkan and WebGPU. The material must mark `mtx_world` as an instanced world matrix. Define `DM_INSTANCE_WORLD_ATTRIBUTE` before the include to use a custom attribute name.

The variant reserves descriptor set 3 for transforms and visible IDs. If the original shader uses this set or the variant changes material bindings or uniform layouts, the renderer uses matrix compaction with the original shader. DirectX 12 also uses matrix compaction.

The renderer retains optional asynchronous visibility statistics, with collection disabled by default and no project setting to enable it. Counts can describe an earlier completed frame. Rendering never waits for the readbacks.

## Batching

Once any pruning is done based on material tags and/or frustum intersection, the remaining entries' are updated with a camera view Z value and is put into its batch key.

The [batch key](https://realtimecollisiondetection.net/blog/?p=86) holds info about which material is used, the component type, the Z value and so on.
When the batch key is updated, the list is sorted into one or more batches.

Each batch is sent to the corresponding component type's render dispatch function.
The batching call has 3 stages:

* `RENDER_LIST_OPERATION_BEGIN` - Called once per collection. Allows for resetting internal data
* `RENDER_LIST_OPERATION_BATCH` - Called once per batch.
* `RENDER_LIST_OPERATION_END` - Called once per collection.


## Render Object

For each render batch call, the component type takes the list of render list entries and converts them into a single `RenderObject`.
It holds info about render constants, material, vertex/index buffer etc.

The render object is then registered with the renderer. The render object represents an actual draw call.

## Render constants

Each `RenderObject` may have a set of render constants assigned to it.
Usually they come from the material that is used.

The render script has the ability to override the constants in the `render.draw(pred, {constants = constants })` call.
