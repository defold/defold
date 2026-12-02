# Resource lifetime across render frames

A frame packet holds draw commands for the renderer to read later. If game
code reloads a material in the meantime, the recorded draw still needs the
material as it was when the draw was recorded.

1. **Keep the resource alive.** The frame holds a reference until the renderer
   finishes reading it.
2. **Wait before changing the resource.** Even while the frame holds a reference,
   a reload could change the material. The engine can pause new frames and let
   the renderer finish reading earlier frames before replacing it. This pause
   is called the *mutation barrier*.

Frames share a single version of each resource. In production, the *game owner*
(which runs simulation) and the *render owner* (which issues graphics commands)
run on the same thread. See [The renderer frame](RENDERER_FRAME.md).

## Keeping resources alive

When capturing a component, call
`RetainComponentRenderResource(factory, frame, resource)` with the loaded
resource that owns the data the frame will read. A handle or pointer into an
array cannot keep its owner alive. Each call uses one reference slot in the
frame, even for the same resource.

For example, if a draw samples a render-target attachment, retain the target
too. A material can hold a texture resource (the *wrapper*) that refers to the
attachment, but the target owns the native texture.

A resource-backed render script retains its render prototype once, before Lua
records any draws. The prototype owns the script, its declared materials,
compute programs and render targets. This keeps their dependencies alive even
when a draw uses a binding set in an earlier frame. A script using its own
temporary command storage skips this step to avoid holding a reference to itself.

After the renderer finishes reading a packet, the game owner releases its
references and can reuse the packet storage. This is *CPU retirement*. Failed
capture and cancellation also release the references on the game owner. The
resource factory must stay alive until all those references have been released.

## Waiting for frames before changing a resource

The barrier applies when the renderer prepares draw lists from captured data,
when rendering runs on a separate thread, or when even one component has a
capture callback. In legacy inline mode with no captured components, ordinary
Lua setters still take effect immediately in render scripts, extension render
hooks and `PostUpdate` callbacks.

- **Reserved but empty.** A frame slot reserved before simulation can stay
  reserved during the reload.
- **Partly recorded.** Once capture adds data or references, the engine rejects
  a conflicting reload and keeps the frame. The caller must retry the reload.
- **Accepted for rendering.** The engine pauses new frames and lets the renderer
  finish reading the accepted frames. It then releases their references and
  replaces the resource. A native game thread can wait for a signal while the
  render thread keeps processing frames.

Inline rendering can retire the CPU packet while draws are still waiting for
submission. From `PreRender` until `Flip` returns, the engine rejects changes
that require the barrier, including queued graphics changes in legacy inline mode.

Gamesys installs the resource factory's optional begin and end callbacks.
They run outside the factory and loader locks. Together they protect the whole
replacement, including reload notifications and deletion of the old resource.
A synchronous reload started inside another reload shares the same pause.
Capture resumes when the outer reload ends, even if it failed.

In legacy inline mode, a worker thread can reload a resource if its callbacks
support running on that thread. Until the worker finishes, the engine rejects
queued graphics changes and attempts to register a component that captures
render data. Once rendering uses captured data, the game owner must start
resource changes and release the frame references.

## Replacing resources and refreshing bindings

A render script can leave a material selected for the next frame. This
selection is a *binding*. Compute programs and attachment textures can also
stay bound across frames.

- **Reload a material or compute program.** Its handle stays the same, so the
  script can keep using it. A material prepares its new program state before
  releasing the old state. If preparation fails, the old material still works.
- **Replace a render prototype.** The engine loads the new dependencies before
  installing the new list of named resources. If loading fails, the old
  prototype still works.
- **Keep an existing binding.** When a prototype is replaced or released, the
  binding stays valid for as long as someone still owns the underlying resource.
  The engine clears the binding when it destroys that resource.

### Render-target attachments

A render prototype holds the resource for each named render target. When the
script uses the name, it gets the current target handle from that resource.

When a target reloads, the engine creates the replacement target and gets all
its attachment wrappers before changing any visible handles. A material that
already holds a wrapper sees the new texture through that same wrapper. If
preparation fails, the engine discards the replacement and keeps the old target.

The target also updates any texture bindings that still refer to its old
attachments. This works even if the factory has hot reload disabled or the
prototype that originally set up the binding has been released.

Removing an attachment or destroying the target clears the texture handle in
any surviving wrapper (`m_Texture = 0`). Adding the attachment back reuses that
wrapper. The target keeps its original path so it can rebuild attachment names
even when the caller supplies only a hash and debug reverse-hash data is unavailable.

## Queued resource changes

Use `EnqueueRenderResourceMutation` when a graphics task will replace a resource.

1. The engine pauses new capture and waits for earlier frame reads. The queue
   copies the request bytes. The caller keeps any handles in those bytes, the
   callback code and the callback data alive through completion.
2. The render owner runs the graphics task. The game owner's completion callback
   installs the replacement. On failure, the callback must keep the previous
   resource usable or provide a fallback.
3. New frames can use the result after the callback returns. Until then, the
   engine rejects other mutations, including ones requested by that callback.
   This also applies in legacy inline mode. If the queue rejects the request or
   shutdown cancels it, the engine releases the barrier.

Before starting simulation, the engine services any pending mutation. If a
later graphics task's callback queues another mutation during that service
call, the engine defers the simulation step. If a mutation is accepted *during*
update, the engine skips rendering for that step and completes the change when
the service runs.

An open mutation prevents finalization. After finalization the engine rejects
new asynchronous mutations. Standalone callers that borrow a graphics service
must drain it themselves. See the [graphics queue rules](GRAPHICS_OWNER_SERVICE.md)
and the [shutdown sequence](GRAPHICS_OWNER_SERVICE.md#engine-integration).

## Lua resource updates

### Buffers

Code that changes CPU data directly can bracket the change with
`dmResource::BeginResourceMutation` and `EndResourceMutation`.
`resource.set_buffer` uses these calls when it copies, transfers or replaces a
buffer. The same rules for captured and legacy inline rendering apply. If the
engine rejects the change, the old buffer stays usable. On failure the setter
leaves the protected period before raising a Lua error.

Lua can also write to buffer memory through `resource.get_buffer` and
`buffer.get_stream`. Those writes bypass the barrier. A frame that captures
mesh data from that memory needs a copy or a separate version of the bytes.

### Asynchronous textures

`resource.create_texture_async` copies the pixels it will upload and keeps the
placeholder texture alive until it can install the result.

1. When the upload callback runs, it marks the request ready.
2. On the next script-resource update, the factory tries to replace the texture.
   It checks the mutation barrier and sends the usual reload notifications on
   success. If a frame conflicts, a later update retries.
3. After installation, the Lua callback receives a result containing only
   `path`. On permanent failure, the engine keeps the old texture, logs the
   error and cancels the request. The Lua callback runs only on success.

At shutdown, the script module cancels requests still waiting for installation
and releases their Lua and factory state. An upload callback that arrives later
frees the remaining request and pixel storage. Uploads still run through the
graphics adapter's existing job path.

## When the GPU finishes with a resource

CPU retirement lets the engine reuse a frame packet. The GPU may still be
using its textures, buffers or upload bytes. The native test renderer submits
draws before marking the packet finished, so later uploads cannot get ahead of
those draws. The GPU can continue executing them after retirement.

Each backend tracks the lifetime of native objects differently. Vulkan uses
frames and fences. Metal tracks completion of submitted command buffers. DX12
keeps deferred resources and pending uploads per frame. OpenGL relies on driver
lifetime rules, and WebGPU uses native references and submission rules. A
graphics task can finish before the backend has even submitted an upload. Only
the backend can tell when it is safe to release that memory.

If resources change while drawing is paused, GPU memory may stay allocated
until the next submission or context destruction. This memory falls outside the
graphics queue's limits. To clean up while idle, the backend needs a way to
submit completion markers on the render owner and check them without presenting
a frame. Some backends require an active frame or drawable to call `Flip`.

When an OpenGL window closes or its context is destroyed, OpenGL finishes
accepted uploads and runs their callbacks before deleting textures that were
waiting for cleanup. Metal delivers outstanding upload callbacks and releases
deferred native objects at context shutdown. Other adapters still need to
guarantee callback delivery. If an adapter drops a callback, the pixel storage
for a cancelled Lua request stays allocated.

## What still needs to be done

- **Run graphics calls on the render owner.** Factory recreate callbacks run
  on the thread that starts the change. Before production can use threaded
  loading, their graphics calls, asynchronous texture operations and component
  uploads still need to reach the render owner.
- **Keep setters immediate during recording.** A frame being recorded can wait
  for older frames, but it cannot wait for itself. Before production components
  enable the barrier, the engine needs resource versions or ordered operations
  so Lua setters can take effect immediately without changing earlier draws.
- **Handle dynamic render targets.** A resize between two draws must take effect
  between those draws. Game code must also see the requested size immediately.
  If Lua deletes a target and the frame carrying the delete is cancelled, the
  engine still needs to delete the target.
- **Capture component resources and mutable data.** Atlases keep their textures
  alive, and materials keep their programs alive. Meshes, poses and other
  component captures must also retain their dependencies. Mutable component
  data and Lua buffer bytes need copies or versions.
- **Refresh bindings safely.** Wait for readers to finish before changing
  bindings in a render context they are using.
- **Finish platform support.** Graphics-context ownership on native platforms
  and the web, context loss, cleanup while idle and GPU shutdown still need
  backend work and tests on real platforms.

## Tests

The null-backend tests use explicit signals to coordinate the game and render
owners. They cover these cases.

- Frame pause and resume, reader completion, empty reservations and capture conflicts.
- When the game owner releases references and which bindings survive a reload.
- Request copies, queue limits, cancellation and callback order.
- Capture before Lua recording, script errors and temporary command storage.
- Recovery from a failed render-target or buffer replacement.
- Texture pixel copies, delayed installation and cleanup of pending uploads.
- Context loss and standalone renderers without a graphics service.

The opt-in `test_graphics_metal_lifetime` target uses real Metal. It checks
upload readback, pending-upload callbacks and native-object deletion without
`BeginFrame` or `Flip`. The tests use worker signals and observe native objects
being destroyed.

## Relationship to the original branch

This work comes from `issue-13082-decoupled-rendering-foundation-3` (tip
`6672023893`). It keeps that branch's frame references, mutation barrier,
queued changes, reload behavior and asynchronous texture installation.

The integration uses the code already merged into `dev`.

- Gamesys installs loading and mutation hooks when it creates the context,
  before extensions initialize.
- Graphics work uses `UpdateGraphicsService` and `DrainGraphicsService`, with
  the current checks for context loss and texture uploads.
- The engine tracks frames with `RenderFrameUsage`. Tests use focused helpers
  to access the state they need.
- `dev` already includes the Metal fix that delivers upload callbacks at
  shutdown. This branch adds regression tests for it.

## Validation for this split

These tests ran on arm64 macOS on November 26, 2026.

| Coverage | Thread support disabled | Thread support enabled |
| --- | --- | --- |
| Resource, loader, render and graphics-service suites | 695 passed, 11 native-thread cases skipped | 706 passed |
| Focused gamesys integration tests | 21 passed | 21 passed |
| Engine startup, mutation and shutdown tests | 12 passed | 2 startup/gate tests passed |

Even with thread support enabled, the engine rejects production threaded startup
until component migration is complete. Tests exercise native threads separately.
The frame-queue, component-render and component-resource suites each passed 50
times with thread support enabled.

Three lifetime tests passed on real Metal hardware with Metal API validation
enabled. Local testing skipped browsers, other GPU backends and ThreadSanitizer.
The nightly threaded sanitizer target includes the component-resource suite.

The full gamesys suite still had a known failure.
`ResourceFolderTest.TestCreateTextureFromScript` failed with an empty resource
path and left the test fixture in a state that caused later failures. The
original branch documents the same issue. The focused texture, target,
prototype and mutation tests passed.

## Benchmark against dev

The November 26, 2026 benchmark compared `dev` (`a7887793e3`) with the uncommitted
resource-lifetime changes (PR3). It measured CPU time per frame with inline
rendering. The two 128-draw workloads took about 0.3 µs more per frame on PR3.
Lower values are faster.

| Engine frame workload | dev (µs/frame) | PR3 (µs/frame) | Change |
| --- | ---: | ---: | ---: |
| Default commands, no render script | 7.280 | 7.115 | -2.27% |
| Clear-only render script | 8.045 | 7.860 | -2.30% |
| 128 draws | 41.885 | 42.205 | +0.76% |
| 128 draws, 256 constant vectors per draw | 56.935 | 57.225 | +0.51% |

The results show little change in steady-state CPU time. Background applications
were running, and the variation between runs makes small gains hard to interpret.
For the constant-heavy case, the median time per run ranged from 55.64–62.04 µs
on dev and 55.81–109.88 µs on PR3. The analysis kept all outliers.
These medians give no estimate of the slowest individual frames.

### How the engine benchmark ran

Both builds used Apple Clang 21, `RelWithDebInfo` (`-O2`), the null graphics
backend and threaded rendering disabled. The Apple M1 Pro laptop had 16 GiB of
RAM and ran macOS 26.5.2 on AC power. Builds were stopped during measurement,
and the system reported no thermal warning.

The same standalone harness ran an empty collection through the usual
`StepFrames` path on both revisions, with frame pacing off and no test-specific
extension callbacks. This exercises the check for pending resource changes.
Where a render script was present, the factory owned it. On PR3, the prototype's
reference count rose from 1 to 2 during recording and returned to 1 after the
frame retired. On dev it stayed at 1.

Each process ran 500 warmup frames, then timed 30 batches of 100 frames. The
harness verified all 3,500 frames and their `BeginFrame` and `Flip` calls in
each case. The two builds alternated for ten pairs of runs. Each table entry is
the median of the ten run medians for that build. Timing excluded startup and
printing. Preliminary runs had printed samples between batches. The ten pairs
reported here printed them after all measurements.

Both revisions needed the same fix for automatic adapter selection in the
renderer benchmark. Compiling the dev tests also required updating two unused
test calls to match the current `Init` signature. That fix was confined to test
code.

### Other benchmark checks

Each of these benchmarks ran five alternating pairs of dev and PR3 runs.

- **Renderer preparation.** Each case measured 5,000 frames with 1,000 or 10,000
  items, static or moving, in one or four views. Median time to prepare a captured
  frame inline changed by -2.79% to +0.77%. On both revisions, the direct and
  captured paths agreed on draw-order checksums, visible item counts and batch counts.
- **Render-script recording.** Across nine clear, draw, camera and constant
  workloads, median time changed by -4.88% to -1.28%. This harness records
  commands without retaining a factory resource, so it checks recording overhead.
- **Frame storage.** Capture directly into the frame arena took 0.65% less time.
  Capture by copying took 0.01% more. Both include the time spent measuring each
  phase of this small synthetic test.

The script and renderer benchmarks needed no new dynamic frame-storage blocks
after warmup. Copy counts and data checks matched. One extra retained reference
increased fixed frame storage from 1,062,090 to 1,062,114 bytes, or **24 bytes per
CPU slot**. This figure covers fixed frame storage only.

Threaded speedup, game frame rates, GPU work, upload-copy costs, reload throughput,
time spent waiting for readers and frames with many captured component resources
are outside the scope of these measurements.
