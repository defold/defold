
# The renderer frame

Production rendering runs inline. Sprites, labels and GUI scenes draw from
snapshots of their game data. Other components still submit items directly.

See [Consumer preparation validation](RENDER_CONSUMER_VALIDATION.md) for regression
coverage, CPU benchmark results and the limits of those measurements.

## Recording and consuming a frame

Game work and render work have different owners. In inline mode they run on the
same thread; the internal threaded tests run the same consumer on another thread.

1. **Reserve storage before simulation.** Gamesys acquires a reusable frame slot.
   Inline uses one slot; threaded execution uses two. The game may build N+1 while
   N is rendering, but must wait for N to finish before publishing N+1.
2. **Capture component inputs.** After final transforms and before destructive
   `PostUpdate`, opted-in components copy their render inputs into the packet.
   These are values and read-safe references, not pointers into mutable game worlds.
3. **Record passes.** Lua stays on the game owner. Render-script commands and their
   matrices, predicates, constants and per-draw camera values are copied into the
   same packet. Publication happens only when component capture and command
   recording both succeed. Failure cancels the whole unpublished packet.
4. **Prepare on the consumer.** With consumer preparation, the renderer applies
   the saved timing, resets lights and starts the render list. In the default
   build it keeps the list started by gamesys. In both cases, each component
   consumer updates its render items from the captured inputs and submits them.
5. **Execute every pass.** Finalize the list, then replay commands in order.
   Each draw selects, culls, sorts and batches the items for that pass.
6. **Finish CPU readers.** After all passes, each component's `EndFrame` clears its
   borrowed input bindings. The owner that started the render list also clears
   render objects, debug and text data once for the complete frame.
7. **Retire on the game owner.** Release packet references and reuse the CPU slot.
   GPU work can still be running: CPU retirement does not authorize deleting GPU
   resources or reusing upload bytes that the backend still needs.

Accepted packets are never dropped or replaced. Deleting a game world does not
delete its renderer state while an accepted packet still refers to it.

## Choosing a component path during migration

Both builds run inline. They use the same capture and draw code for migrated
components. The frame queue can also run the consumer on another thread in tests.

| Build | Who starts the render list | What happens with unmigrated renderers |
| --- | --- | --- |
| Default | Game owner | They submit directly. The consumer adds captured items before closing the same list. |
| `--with-threaded-rendering` | Render owner | Components load, update and reload normally. The renderer skips their direct draw callbacks. |

To migrate a component, pass a `ComponentRenderType` to `REGISTER_COMPONENT_TYPE`
and remove the old render callback. Gamesys uses the capture callback whenever
one is registered. Keep simulation and capture on the game owner. Create,
update and destroy renderer state on the render owner.

GUI uses `DM_DECLARE_COMPONENT_TYPE` so it can be left out of a build. It binds
its render callbacks when the engine creates the component type. Collection
proxies visit child collections so their inputs join the parent's frame.

Use one frame table per input array. If the initial reserve fills up, captured
frames can grow their table and reference arrays and allocate extra payload
blocks. Table indices and payload addresses stay valid. A failed allocation
cancels the frame. Later frames reuse the storage in that slot.

Use `RetainComponentRenderResource(params, resource)` to
[keep shared resources alive](RENDER_RESOURCE_LIFETIME.md) during capture.

## Sprite rendering

1. `CompSpriteUpdate` advances animation and sends messages. After the final
   transforms, `CaptureSprites` saves each sprite's world matrix, size and flips.
   Consecutive sprites with matching animation, bindings, constants and slice
   settings share a `SpriteRenderData` record, including matching material
   overrides. Dynamic vertex attributes still require individual records.
   A small cache local to the capture lets nonadjacent sprites reuse a constant
   buffer. A batch hash selects candidates. Names, types, lengths and values
   must match before reuse. Distinct buffers share a frame table while they fit
   next to each other in the same memory block. Starting a new table leaves the
   previous copies in place. The frame owns the copies and retains its resources.
2. `ConsumeSprites` in `comp_sprite_render.cpp` resolves geometry and material
   settings once per record. Each sprite still gets its own render item. The
   renderer reuses cached visibility while the frustum, transform and bounds
   stay the same. A change in size or atlas pivot updates bounds even if the
   sprite has stayed in place.
3. Each pass culls, sorts and batches those items. When two sprites in a batch
   have identical sort keys, they draw in creation order within their world.
   Deleting a sprite and reusing its slot leaves the other sprites in order.
   The sprite dispatch builds and uploads geometry for the visible batches.
   On devices limited to 16-bit indices, large draws are split between sprites
   and each draw indexes from its own starting point in the vertex buffer.
   `EndSpriteFrame` releases pointers into the packet after the last pass.

## Labels and GUI

1. **Capture text.** The game resolves text layout and styles for labels and
   GUI text nodes. The frame retains the original layout for static text.
   Changing the text creates a new layout, so earlier frames can finish drawing.
   A change to a named style also replaces a shared layout. Layout objects,
   effects and decorations use a separate draw snapshot that can be reused
   until it changes. Hit testing uses the game layout.
2. **Capture the GUI scene.** The game walks the nodes in draw order and saves
   transforms, opacity, clipping and animation data. Even a stopped flipbook
   reads the current atlas when sizing or capturing a node. The frame copies
   UVs, box pivots and polygons so a later reload cannot change their shape.
   Adjacent nodes that share draw state form a batch. Custom node callbacks
   still need a live node, and GUI particles need the simulation. The game
   saves their vertices in the frame. The frame retains textures loaded by
   the resource factory. For textures supplied directly by a native extension,
   inline rendering copies the graphics handle. The extension must keep that
   handle alive through drawing.
3. **Draw the frame.** `comp_label_render.cpp` and `comp_gui_render.cpp` submit
   text to the shared font renderer. Labels draw in world order. GUI text stays
   between the surrounding shapes, with the same clipping. The GUI renderer builds
   box and pie vertices, transforms custom vertices and uploads the combined
   buffer. Each render pass reuses that data without visiting the scene again.

The game requests missing glyphs during capture. If a glyph job finishes while
the renderer is using the font atlas, the renderer applies the change after the
last pass. If a font map or a font file changes between capture and drawing,
the renderer skips the affected text for this frame. If the text was a clipping
mask, the renderer also skips its children and passes any pending stencil clear
to the next clipping draw with geometry. The next capture uses the new font.

Reloading a font file updates each collection that uses it and clears its cached
glyphs. Removing a fallback affects new layouts. A frame or glyph job that still
uses the removed fallback keeps that version of the font alive until it finishes.

In the inline engine, render-script text messages arrive before the renderer
submits labels and GUI text. The renderer sets those messages aside until
`RenderListEnd`. This keeps overlays in message order after component text.
If the entry buffer fills up, the last message gives way to component text.

## Inline frame boundaries

Unmigrated components still submit render data directly. During inline traversal,
sprite and GUI worlds reserve their place in the render list. Labels and GUI
text share one reservation for the font renderer. The consumer fills those
places later, preserving draw order relative to other components at the same
depth. When the consumer builds the entire list,
it visits the worlds in order and needs no reservations.

`BeginRender → PreRender → Render (list reset and components) → render messages →
SubmitRender → PostUpdate → EndRender → profiler/PostRender/presentation`

Here, `BeginRender` sets both recording/execution timing and resets lights;
`EndRender` clears render objects, debug and text after `PostUpdate`, including
failed or skipped drawing. Consumption preserves these inline submissions.

Contexts with consumer preparation use `BeginRender` only to set game-owned recording time,
and `EndRender` does nothing. Their consumer owns renderer setup and cleanup.
Legacy preparation requires inline execution.

## Render script

When the user calls `render.draw(pred, {frustum = frustum, constants = constants})`
in the render script, it records a draw pass that may later generate several draw
calls. Changing a camera or constant buffer after recording does not change an
already captured pass.

Also note that each frame, the render script will most often call `render.draw()` multiple times in order to produce multiple effects.

## Render items and list entries

An entry represents one renderable thing, such as a sprite. It holds bounds,
position, material tags, ordering/batch information and its dispatch association.

The existing persistent render-item API remains in use. A component renderer owns
its item handles and dispatch; these can survive many frames. During consumption
it refreshes them from the snapshot, disables unused items and submits its dispatch.
Item user data can identify a renderer slot, but must not point into a game pool.
Transient render-list entries remain supported as well.

These lifetimes are separate:

- **Captured inputs:** immutable packet data, borrowed through component `EndFrame`.
- **Persistent items and caches:** renderer-owned state reused between frames.
- **Draw scratch and visibility:** consumer-owned working data rebuilt or refreshed
  for the current frame/view, never written back into the captured inputs.

## Pruning

### Material tags

The predicate in `render.draw(pred)` selects material tags. Entries that do not
match are skipped.

### Frustum culling

When a pass supplies a frustum, central culling tests typed sphere, AABB or OBB
bounds stored in the renderer's arrays. Components must supply conservative bounds:
too-small bounds can hide visible geometry.

Items without typed bounds use their dispatch's custom visibility callback. If
that callback is null, they are always visible. Custom culling runs on the render
owner and follows the same input-lifetime rules as drawing. Different views can
produce different visible sets from the same snapshot; a pass without a frustum
resets visibility rather than inheriting the previous pass's result.

### GPU model culling

GPU-driven instancing is enabled by default for eligible models. The GPU prepares instance data for indexed indirect draws and culls instances when the render pass supplies a frustum. Set `gpu_driven_instancing = 0` under `[render]` in `game.project` or pass `--config=render.gpu_driven_instancing=0` to use CPU culling and direct draws.

Metal, Vulkan, WebGPU, DirectX 12, OpenGL 4.3+ and OpenGL ES 3.1+ support this path on devices with compute shaders, storage buffers and indirect drawing. The renderer falls back to CPU culling if the compute stage cannot bind all five storage buffers. macOS OpenGL 4.1, WebGL 1 and WebGL 2 also use CPU culling.

The renderer embeds `engine/render/content/culling_instances.cp` and initializes it in `render_gpu_culling.cpp`. Eligible models use indexed geometry, local vertex space and instance attributes containing only world or normal matrices. Skinned models, morph targets, animation data and dynamic vertex attributes use CPU culling. Materials with per-draw world or normal constants also use CPU culling because those constants depend on the first visible model.

GPU culling preserves the existing batch and instance order, including for blending, stencil tests and draws with depth testing or depth writes disabled. It does not add depth sorting for transparent instances.

With `render.enable_material()`, the original material still determines the tags and batches. The override supplies the shader and instance layout. An eligible model can use GPU culling if the override uses local vertex space, mesh attributes and instanced world or normal matrices. Overrides that require extra per-model values or per-draw world constants use CPU culling. The renderer also falls back to CPU culling when GPU batches could exhaust the draw budget before visibility is known, or when storage buffers are unavailable.

The renderer retains bounds and world matrices between frames and uploads changed values. If all batches between two matching draws are hidden, the renderer uses CPU culling for that pass so it can merge the visible instances. Within each draw, compute preserves instance order so shaders see the same `gl_InstanceIndex` as conventional instancing. Up to 128 candidates fit in one workgroup. Larger batches first generate visibility masks, then scan group counts and write visible instances in order. The draw consumes the resulting count without CPU readback.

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

The variant reserves descriptor set 3 for transforms and visible IDs. If the original shader uses this set or the variant changes material bindings or uniform layouts, the renderer uses matrix compaction with the original shader. DirectX 12, OpenGL and OpenGL ES always use matrix compaction for GPU-driven draws.

The renderer retains optional asynchronous visibility statistics, with collection disabled by default and no project setting to enable it. Counts can describe an earlier completed frame. Rendering never waits for the readbacks. OpenGL and OpenGL ES do not support these optional readbacks.

## Batching

After selection and culling, the renderer calculates view-dependent sort values
and builds the pass's draw order. Stable sorting preserves the existing ordering
rules, including ordering between different component dispatches.

Adjacent entries with compatible dispatch, batch key and minor order form batches.
The renderer does not group all entries of one component together at the expense
of transparency or stencil ordering.

Each batch is sent to the corresponding component type's render dispatch function.
The batching call has 3 stages:

* `RENDER_LIST_OPERATION_BEGIN` - Called once per selected dispatch in this draw pass.
* `RENDER_LIST_OPERATION_BATCH` - Called once per batch.
* `RENDER_LIST_OPERATION_END` - Called once per selected dispatch in this draw pass.

These are **pass callbacks**, not complete-frame callbacks. A dispatch can run in
several passes, or never run if nothing is selected. Captured inputs remain valid
until the separate component `EndFrame`, which runs once per consumed capture after
all passes, even when nothing was drawn or component preparation reported an error.


## Render Object

For each render batch call, the component type takes the list of render list entries and converts them into a single `RenderObject`.
It holds info about render constants, material, vertex/index buffer etc.

The render object is then registered with the renderer. The render object represents an actual draw call.

## Render constants

Each `RenderObject` may have a set of render constants assigned to it.
Usually they come from the material that is used.

The render script has the ability to override the constants in the `render.draw(pred, {constants = constants })` call.

## Current limits

The snapshot tests prove the CPU ownership contract, not general thread safety of
the render context or graphics API. Production threading remains gated off.

- Recorded resource handles do not yet retain/version materials, textures,
  programs or render targets. Material tag tables and other shared resource data
  still require safe lifetime and mutation rules.
- Frame metadata and camera preparation still query window/display state on the
  producer. Owner-routed surface queries and context-loss handling remain later work.
- Other built-in components, lights, debug/text, profiler and extension submissions remain
  on the serialized production path until migrated.
- Culling and geometry preparation are serial on the render owner. Jobification,
  GPU culling and production native/web executors are separate steps.
