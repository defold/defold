# Box3D

The include and src directories and MIT license in Box3D come from
[Erin Catto’s Box3D at 47d7f7cc](https://github.com/erincatto/box3d/tree/47d7f7cc7e091142c08d11dc7d2e493c5d34f536).

In the project's app manifest, select **Box3D** under **Physics 3D**. Assign the
manifest to **Native Extension → App Manifest** in `game.project` and set
`physics.type = 3D`. This builds the engine with Box3D and its `b3d` Lua module.
The stock engine uses Bullet for 3D physics.

![Physics 3D set to Box3D in the app manifest](app-manifest.png)

The build applies [defold-prism.patch](defold-prism.patch) to a copy of the
upstream hull collision code. When two right prisms share an extrusion axis,
their face normals cover all separating axes, so Box3D can skip the edge-pair tests.

Set `box3d.sub_step_count` to the number of solver substeps per engine physics
update. The default is two. The engine owns the collection world and the bodies
created from collision components. For local engine development, configure CMake
with `-DDEFOLD_ENABLE_FEATURES=box3d` to link Box3D into the engine executable.

The backend supports boxes, spheres, capsules, convex hulls and static triangle meshes.
Triangle meshes use an identity pose within the collision object. The object itself can
be positioned and rotated. Boxes and convex hulls support nonuniform scale, including
rotated children of scaled parents. Spheres and capsules scale uniformly by the smallest
axis of the game object’s world scale. Debug drawing shows the shape bounds.

Collision objects report collisions and contact points each physics step while in
active contact. Triggers report one entry and exit per pair of objects, including
objects with multiple shapes. Native extensions can read the borrowed world ID
during the existing post-step broadcast.
`b3d.world.set_component_events(world, false)` disables component event delivery
for that collection while preserving its native event buffers.

Selecting Box3D in the app manifest links `box3d_nosimd` on `wasm-web` and
`wasm_pthread-web`. Selecting Box2D V3 alongside it also links `box2d_nosimd`,
in either selection order. To select the SIMD libraries, add `-msimd128` to
the web platform's `linkFlags` before selecting the backends. In an existing
manifest, set the flag and replace the desired `_nosimd` entries in `libs`
with `box3d` or `box2d`. For a local CMake build, enable both features with
`-DDEFOLD_ENABLE_FEATURES=box3d,simd`.

`box3d.worker_count` sets the number of background workers per physics world.
The default is zero. With one background worker the calling thread and its
helper run the solver together. For a threaded WebAssembly build, use the
`wasm_pthread-web` target and preallocate workers for the active worlds.
