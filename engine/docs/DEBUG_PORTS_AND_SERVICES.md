# Engine services and ports

It is possible to connect to and interact with a debug version of the engine through a number of different open TCP ports and services. The following services and ports are typically available in a debug build of the engine:

* mDNS/DNS-SD - UDP Port 5353.
* Engine service - Port 8001 or the port specified in `DM_SERVICE_PORT` environment variable. When running from the editor `DM_SERVICE_PORT` is set to “dynamic” which means that the engine will let the OS assign a random available port.
* Redirect service - Port 8002. 
* Log service - Port assigned by OS. 
* Remotery - Port 17815.


## mDNS / DNS-SD
mDNS/DNS-SD is used by the running engine to broadcast its existence on the network so that the editor can discover it and connect to issue commands.

The service type is `_defold._tcp.local` and discovery metadata is provided through TXT records. The editor uses this metadata directly to build targets.
The advertised instance name is a protocol identifier, not display text: it is emitted as `defold[-<sanitized-address>][-<port>][-<startup-suffix>]`, must fit within one 63-byte DNS label, and may omit the address segment when keeping the port and suffix makes the label more useful. The editor-facing display name and stable target identity come from the TXT `name` and `id` entries instead of the wire instance label.

<details><summary>Example of discovery using `dns-sd` (macOS)</summary><p>

```bash
dns-sd -B _defold._tcp local
```
 
</p></details>

## Engine service
The engine service is implemented as a small web server running within the engine. The server provides a number of endpoints which can be used to query for data or issue commands:

The observation URLs are unversioned. `/ping`, `/info`, `/state`, and
`/openapi.json` accept only `GET` at the exact path, without a request body.
Query strings are accepted and ignored by these handlers.
Unsupported methods return `405` with `Allow: GET`. Unmatched paths return
`404` before profiler initialization; afterward, the existing `/` prefix
fallback serves profiler HTML. The profiler handler retains its existing method
and body handling. Unexpected bodies on observation endpoints return `400` and
close the connection without waiting for the upload. Invalid or unsupported body
framing, including chunked uploads, is rejected by the HTTP server. Observation errors use
`{"error":{"code":"...","message":"..."}}`; routing and framing errors can be plain text.

Header values share a 1024-byte storage budget, including one terminating byte
per value. Requests that exceed this budget return `431 headers_too_large` and
close the connection without waiting for the body. Rejection happens before
instance validation or handler dispatch, so oversized headers cannot bypass an
instance precondition.

The engine service processes requests on the engine thread during its extension
`Update`, before input bindings and system message dispatch. Other extensions
may run before or after it. If the running engine skips all updates in an
iteration, `EVENT_UPDATE_SKIPPED` lets the service process requests once without
advancing simulation or rendering. This covers throttling, iconification and
iterations with zero scheduled steps.

Response bytes are copied into an asynchronous sender. Slow readers do not
retain engine contexts. OS suspension, a debugger stop or a blocked callback can
prevent polling. A response does not guarantee that a queued command has run.

Graphical and headless debug engines expose these endpoints where socket-server
support is available. Release builds omit both `engine_service` and
`engine_service_null`. Custom debug and headless manifests can use
`engine_service_null` to keep the `EngineStateService` registration symbol
without starting a listener. The current web engine has no HTTP engine service.

### /openapi.json

`GET http://<engine-address>:<engine-service-port>/openapi.json` returns an
OpenAPI 3.0.3 document with `Content-Type: application/json`. It describes the
currently registered engine and native-extension HTTP handlers that provide
OpenAPI metadata, including their
methods, parameters, request bodies and responses. The document uses a relative
server URL, so it also works with a dynamically assigned service port.
The engine logs the full OpenAPI URL when the service starts.

The endpoint is available wherever the debug engine service is available. Other
methods return `405` with `Allow: GET`. The document is assembled on request, so
adding or removing a handler changes the next response. The profiler UI remains
available at `/`.

#### Native-extension handlers

`dmWebServer::AddHandler` accepts an OpenAPI JSON string as its fourth argument.
The original three-argument overload remains available and registers a handler
without metadata, as does passing `0` as the fourth argument. These handlers
serve requests normally but do not contribute to `/openapi.json`.

An optional fifth argument combines routing constraints:
`dmWebServer::MATCH_EXACT_PATH | dmWebServer::GET_ONLY | dmWebServer::NO_REQUEST_BODY`.
Exact-path matching ignores the query string while preserving it in
`request->m_Resource`. Method and body constraints are checked before invoking
the selected handler. Omitting the flags or passing `0` keeps prefix matching
and leaves method and body handling to the callback. OpenAPI metadata describes
the handler; it does not impose these constraints.

A non-null string contains a non-empty OpenAPI **Paths Object**, including the endpoint
paths and their methods. One routing prefix can describe several endpoint paths.
For example, a handler registered at `/example` can describe both `/example` and
`/example/{id}`.

```cpp
static const char EXAMPLE_OPENAPI[] = R"json(
{
  "/example": {
    "get": {
      "summary": "Get extension status",
      "responses": {
        "200": {
          "description": "OK",
          "content": {
            "text/plain": {
              "schema": { "type": "string" }
            }
          }
        }
      }
    }
  }
}
)json";

dmWebServer::HandlerParams handler_params;
handler_params.m_Handler = MyHandler;
handler_params.m_Userdata = context;
dmWebServer::Result result = dmWebServer::AddHandler(
    server, "/example", &handler_params, EXAMPLE_OPENAPI);
```

The server retains the string pointer without copying it. Keep the string
unchanged and valid until `RemoveHandler` or server destruction; a
`static const char[]` definition is recommended. Removal also removes the
handler's OpenAPI entries.

Registration checks JSON syntax and basic OpenAPI structure. Documented paths
must start with the registered prefix. Each path belongs to one handler, which
describes all of its methods. Duplicate paths, including templates that differ
only in parameter names, are rejected. Invalid or conflicting metadata returns
`RESULT_ERROR_INVAL` without registering the handler. A duplicate routing prefix
returns `RESULT_HANDLER_ALREADY_REGISTRED`.
Invalid metadata is logged with the handler prefix, a byte offset, and a reason.
Path conflicts identify both handlers and their original documented paths.

Keep schemas inline or reference schemas under paths in the assembled document;
the registration argument does not add top-level `components`. Metadata describes
the handler's contract; the callback remains responsible for handling methods
and validating requests. Validate the complete document with an OpenAPI validator
when adding or changing a service, for example:

```sh
curl -fsS http://127.0.0.1:8001/openapi.json | python3 -m openapi_spec_validator -
```

This command requires the `openapi-spec-validator` Python package.

### /post
This endpoint will accept a POST request containing a protobuf command. One such example is the `Reload` command from `resource_ddf.proto` to reload a resource when hot-reloading content. Examples (also check `engine.clj` where some of these are used):

* `/post/@system/reboot` - Reboot the engine. `com.dynamo.system.proto.System$Reboot`
* `/post/@system/exit` - Exit the engine. `com.dynamo.system.proto.System$Exit`
* `/post/@system/run_script` - Run a Lua script. `com.dynamo.engine.proto.Engine$RunScript`
* `/post/@resource/reload` - Reload a resource (ie hot-reload). `com.dynamo.resource.proto.Resource$Reload`

Requests contain binary protobuf data and are limited to 1,024 bytes. Delivery
is asynchronous; the HTTP response does not confirm execution. OpenAPI documents
the binary payloads and links to their protobuf definitions. It does not add JSON
request support.

### /ping
Returns `PONG\n` as `text/plain` to check that the engine is responding.

### /info
This endpoint will accept a GET request and reply with a JSON formatted string containing information about the engine:

```json
{"version": "1.14.2", "platform": "arm64-macos", "sha1": "<build-sha>", "log_port": "7001", "service_api_version": 2}
```

The build values are illustrative. The existing four fields remain strings.
`service_api_version` is an integer identifying the common observation contract;
version 1 introduced the state fields below. Version 2 adds `/window/resize`
receipts. Compatible additions retain the version. Its absence means the engine does not expose this contract. Engine
release versions and OpenAPI's `info.version` identify the build separately.
Both `/info` and `/state` return `application/json` with `Cache-Control: no-store`.

### /state

Returns one consistent observation, with HTTP `200` even when not ready:

```json
{"connection_mode": false, "engine_instance_id": "<opaque-token>", "ready": true, "frame": 42}
```

* `connection_mode` is true once the built-in connection app has initialized successfully. It stays false if startup fails before `STATE_INITIALIZED`.
* `engine_instance_id` is allocated when the engine service attaches in `AppInitialize`. It changes on restart or reboot, including rebooting the same project, and is retained by hot reload. It is `null` while detached, including when a project fails to load before `AppInitialize`. Use this opaque token to correlate observations. It cannot authenticate a client or identify a project.
* `ready` is true only after engine initialization and bootstrap collection initialization succeed for a real project. It is false during initialization, in connection mode, after failure, and after teardown. It does not promise completion of application loading, collection proxy loading, or frame presentation. Bootstrap failure retains the existing engine startup policy.
* `frame` is the authoritative unsigned 32-bit engine frame counter, sampled immediately before service polling. It starts at zero and is `null` without an attached engine. The normal poll excludes the frame still being processed: the counter increments at the end of the frame, after `Flip()` when rendering is enabled. Complete render-disabled iterations count; skipped simulation iterations do not. This is not a GPU-completion or scene-snapshot sequence.

Discover the existing service port, check `/info` and `/openapi.json`, then poll
`/state` with a client-side monotonic timeout. Reads do not wait for a condition
and accept no wait/timeout parameter. On an instance change, discard old
observations and reacquire subsystem state. Detect frame progress by a changed
value or unsigned modular comparison: the counter wraps at 32 bits without
changing the instance identity. Intermediate startup and teardown states may
be unobservable. The service provides no event history.

Reboot closes the HTTP listener and its connections. Clients should reconnect
and check `/state` again. The new server tries to reuse the previous port. If
another process has claimed a dynamically assigned port, the engine requests
and announces a new one. If a fixed port is busy, the engine continues
without the HTTP service.

The engine service publishes the shared HTTP server in `AppInitialize`. Extension
initialization order is unspecified within each phase. Platform, Recording and
Screenshot look up `WEBSERVER_CONTEXT_NAME` in `Initialize`, after all
`AppInitialize` callbacks have run.

### Window metrics and resizing

The debug-only `platform_service` library registers the `EnginePlatform` native
extension. In `Initialize` it borrows the engine service's HTTP server,
registers routes and attaches the window. It owns only window
metrics and resize operations. Its internal typed observation API exposes the
same geometry revision as HTTP. Engine identity, readiness, and frame count
remain in `/state`.

The extension advances resizing through its ordinary `Update` callback, before a
graphics frame begins. `Finalize` detaches the window and retires receipts
before native teardown. `AppFinalize` unregisters the routes and frees the service.
After reboot, the extension registers its routes on the new HTTP server.
Release engines omit the library and extension. Headless debug engines retain the
observation routes.

`GET /window` reads the surface metrics on demand. All window routes return JSON with
`Cache-Control: no-store` and accept only their documented exact paths/methods.

```json
{
  "revision": "w3",
  "window": {"width": 960, "height": 640},
  "drawable": {"width": 1920, "height": 1280},
  "display_scale": 2,
  "native_window": {"type": "cocoa", "id": "123456"},
  "resize": {"supported": true, "unavailable_reason": null, "max_operations": 64, "retention_ms": 60000}
}
```

The values above are illustrative. `window` is the client area in native setter
units, excluding decorations; `drawable` is the presentable image in pixels.
Unavailable dimensions are `null`, including window/drawable on headless engines.
Native mobile and vendor backends fall back to their existing window width/height
for client metrics and do not advertise resize support. Desktop backends report
client dimensions separately from drawable pixels, including on high-DPI displays.
Desktop windowed modes support resize; fullscreen modes do not.

`native_window` is an optional OS identity obtained through
`dmPlatform::GetNativeWindowId()`. Its `type` is `win32` for an HWND, `cocoa` for
an NSWindow window number (CGWindowID), or `x11` for an X11 Window on the same
X server. The `id` is an unsigned decimal string so JSON clients preserve every
bit. It is `null` for closed, headless, mobile, vendor, and Wayland windows.
An identity is borrowed and usable only in the same desktop session while the
native window exists. IDs may be reused: read it again after window recreation
or engine restart, and retain the engine instance from `/state` when using it.
Native identity changes do not advance the geometry revision.

The service advances the geometry revision when it observes changed window/drawable
dimensions or availability, or when a window is attached or detached. Changes away
and back between observations are not tracked.
Camera, viewport, render target and image-content changes do not change it.
Coordinates have a top-left origin, X right and Y down. Pixel `(i,j)` has center
`(i+0.5,j+0.5)`. Convert client coordinates with
`(x * drawable.width / window.width, y * drawable.height / window.height)` using
one observation. Reject missing/zero dimensions; display scale is diagnostic
metadata, not the transform. These metrics do not establish a world/GUI projection
or prove that a frame has rendered at the observed dimensions.

`POST /window/resize` requires `Content-Type: application/json`. Clients that
need to pin the request to an engine instance can supply `X-Engine-Instance`
from live `/state`. The engine service checks supplied headers before routing
any request and rejects a mismatched instance with `410 stale_instance`.
Receipt polling requires the header, so clients that need completion should
acquire and retain it before submission. The platform service does not store
engine identity. The resize body accepts at most 1024 bytes:

```json
{"width": 640, "height": 360, "expected_window_revision": "w3", "timeout_ms": 30000}
```

Width and height are positive signed 32-bit integers in client units. The native
window system can constrain the requested size; receipts report the observed
result. Resizing preserves the graphics reference resolution used by
`render.get_width()` and `render.get_height()`. Optional `timeout_ms` is 1–60000, default
30000. Optional `expected_window_revision` is checked at acceptance and again
before the setter runs. Unknown/duplicate fields are rejected.

Optional `supersede` defaults to `false`. With `true`, an accepted request replaces
any pending resize, including one awaiting an OS size change. The replaced receipt
becomes `failed` with `resize_superseded` and retains its observed dimensions.
Invalid, stale-instance, or revision-conflicting requests never replace pending work.

A `202` response contains a queued receipt and a `Location` URL. To confirm
completion, poll `GET /window/resize/{id}` with the same `X-Engine-Instance` to observe
`queued -> awaiting_window -> complete | failed`. IDs are local to the service;
keep the original instance header even if the engine reboots during polling.
The setter runs once during the extension update, before a graphics frame begins.
Resizes wait while simulation is skipped, including throttled, paused, or
zero-step iterations. Deadlines continue to use elapsed monotonic time and are
checked when updates resume or a new resize is admitted, so expired work cannot
block a new selection while paused. Reads never advance a frame or dispatch a resize.

```json
{
  "operation_id": "r1",
  "state": "complete", "expires_in_ms": 59980,
  "requested": {"width": 640, "height": 360},
  "observed": {"window": {"width": 640, "height": 360}, "drawable": {"width": 1280, "height": 720}},
  "window_revision": "w4", "already_matches": false, "error": null
}
```

Completion means an actual client-size observation matched the request. It does
not promise a rendered frame. `already_matches` is true when no setter was needed.
OS clamping/refusal or a missed deadline produces `resize_not_observed` with the
last observed dimensions. Post-acceptance conflicts fail the receipt. Terminal
observations are immutable, and retained for up to 60 seconds using monotonic time;
later manual/application resizes do not rewrite them. Pending expiry is `null`.
HTTP disconnect does not cancel accepted work; retries create new operations.

One resize can be active, with at most 64 receipts in a bounded ring. A new
request evicts the oldest completed receipt when the ring is full; completed
history never blocks a resize. Expired and evicted receipts return `410`. Errors use
`{"error":{"code":"...","message":"..."}}`: `400` for invalid requests,
`409` for busy/revision conflicts, `410` for stale instances or
expired receipts, `413` for oversized bodies, and `501` for unavailable resizing.
Unknown current-instance operation IDs return `404`. Receipt reads return `200`
even when the operation failed. Unsupported methods return `405` and `Allow`.
Unexpected/oversized bodies are rejected by closing before responding; partial
valid uploads yield without admitting an operation. Release builds expose no
window service. Screenshot capture and image endpoints are a separate delivery.

**Compatibility / release note:** The debug engine now uses service API version 2.
The editor sends one width/height JSON request with `supersede: true` to
`/window/resize` for each simulator change, without an instance preflight or receipt
polling. The latest selection replaces pending work, including while paused or
awaiting a refused resize. It retains the existing request timeout and HTTP error
behavior. Acceptance does not confirm completion. The project
design resolution remains unchanged (#11025).
Presets specify window client units, so high-DPI hosts may have more drawable
pixels. Generic DDF HTTP dispatch remains unchanged, including `/post/@render/resize`.
The updated editor requires an engine that supports `/window/resize`.

### Profiler endpoints

`/` serves the profiler HTML. `/scene_graph` returns a JSON scene graph with
component-specific properties and recursive `children` arrays. `/resources_data`
and `/gameobjects_data` return binary profiler streams. Their formats and error
responses are described in `/openapi.json`.

### /profiler/memory

Debug engines on all targets support memory scopes, including single-threaded web builds.
Tracking is off by default.
Enable **Profiler → Detailed Memory** in `game.project` and restart the game.

```ini
[profiler]
track_detailed_memory = 1
```

For one run, pass `--config=profiler.track_detailed_memory=1`. The null profiler
and builds configured with `-DWITH_MEMORY_SCOPES=OFF` do not collect scopes.
Reading the endpoint never starts tracking. Use the engine service port printed
at startup.

```sh
curl -fsS http://127.0.0.1:8001/profiler/memory
```

`GET` returns JSON with `enabled`, `scopes` and `graphics`. When native scope
tracking is unavailable, `enabled` is false and the single `Unscoped` row has
zero heap counters. Check `graphics.enabled` separately.
Each row has a
`name`, current `live_bytes` and `live_count`, high-water mark `peak_bytes`,
and cumulative `total_bytes` and `total_count` since profiler initialization.
The counters change when memory is allocated, resized or released.
A request samples each field independently, so values can reflect slightly
different instants. Peaks can occur at different times.

| Target | Native allocations captured | Bytes per allocation |
| --- | --- | --- |
| macOS and Linux | Intercepted libc and C++ allocations | Allocator's usable size |
| Android and both web builds | C and C++ calls routed through the linked allocator hooks | Requested size |
| Windows, iOS and other targets | C++ `new` and `new[]`, Defold's aligned allocator and instrumented C allocators | Requested size |

All three paths track the Lua heap separately. A third-party library's direct
calls to libc can bypass tracking on targets without libc hooks. These bytes
do not appear in `Unscoped`.

Rows follow registration order with the root `Debug` branch last.
Nested scopes have slash-separated paths.
For example, `Component/spritec` and `Extension/ProfilerExt` identify callbacks
by their registered names. Parent rows exclude bytes charged to children,
so adding the rows gives the tracked total.

The shared reverse lookup tables and incremental hash strings use
`Debug/ReverseHash`. Profiler storage uses `Profiler/Basic` and
`Profiler/Remotery` across callers and threads. Screenshot capture, its Lua
binding and the HTTP service share `Extension/Screenshot`.

The innermost active scope on the allocating thread owns the block. Successful
reallocation counts the new block size again and retains its original scope.
Freeing on another thread debits the owner. `Unscoped` includes intercepted
allocations with no active scope. It cannot account for private heaps, direct
virtual memory mappings, GPU storage or other calls that bypass the hooks.

`Lua/Heap` reports requested bytes across the VM heaps of all engine script
contexts. It wraps LuaJIT's own allocator and uses the old and new sizes of
successful requests without storing individual pointers. The initial bytes
come from Lua's garbage collector. Lua does not expose the initial block count,
so each initial state is counted as one allocation and block counts are
approximate. Closing a state removes its remaining balances. JIT machine code
is separate. Native allocations made by Lua bindings keep their own scopes.

#### Estimated graphics storage

With detailed memory enabled, Metal and WebGPU report live graphics storage
even in builds without native allocation hooks. `graphics.enabled` is false
on unsupported adapters and when profiling is off. In those cases graphics
counters are zero.

`graphics.estimated_bytes` sums six exclusive fields. `texture_bytes` covers
ordinary textures. `render_target_bytes` covers owned color, depth, stencil,
multisample and resolve attachments, including those also sampled as textures.
The four buffer fields are `vertex_buffer_bytes`, `index_buffer_bytes`,
`uniform_buffer_bytes` and `storage_buffer_bytes`. Uniforms include reusable
constant and argument buffers.

The `graphics_bytes` field maps the same six counters to `Graphics/Texture`,
`Graphics/RenderTarget`, `Graphics/VertexBuffer`, `Graphics/IndexBuffer`,
`Graphics/UniformBuffer` and `Graphics/StorageBuffer`. Framebuffer attachments count as render targets.
All graphics storage appears under `Unscoped` when native scopes are unavailable.

Temporary heap allocations during a texture upload follow the active scopes
on that thread. An upload inside `Resource` records those bytes under
`Resource/Graphics/Texture`. A worker with no active scope records them under
`Graphics/Texture`.

Metal uses each owned resource's allocated size until the backend releases it.
WebGPU estimates storage from buffer capacity and texture descriptors,
including format conversions, compressed blocks, mip levels, layers, depth
and samples. Depth24Plus and Depth24PlusStencil8 are estimated at four bytes
per texel per sample. Borrowed swapchain images, extra texture views,
temporary upload and readback storage, driver overhead and pipelines are
excluded. These counters do not measure physical residency or available VRAM.

The resource listing already gives a size for individual assets. Loading an
asset does not add that listing size to the graphics counters. For example, a
sampled color attachment appears once under render targets, even if several
materials reference it. A CPU copy can appear in the heap counters. Keep the
graphics total separate from `live_bytes`, process memory and the resource
listing because these views can overlap, especially on unified memory systems.

#### Sound, GUI and ParticleFX memory

The following byte and size properties have moved to **Detailed Memory**.
Object, texture and vertex counts remain ordinary profiler properties.

| Former property | Where to find the allocation |
| --- | --- |
| `rmtp_SoundDataSize` | `Sound/Data` for copied audio and `Sound/Mixer/DataPool` for the preallocated slots and indices |
| `rmtp_ScratchBufferSize` | `Sound/Mixer/DecoderScratch` |
| `rmtp_InstanceBufferSize` | `Sound/Mixer` includes the instance frame buffers |
| `rmtp_GuiDynamicTexturesSizeMb` | `Graphics/Texture` includes dynamic textures. `Gui/DynamicTexture` covers the temporary heap copy for a flipped upload. |
| `rmtp_ParticleVertexSize` | `Component/particlefxc/VertexBuffer` for the CPU buffer retained between draws |
| `rmtp_ParticleVertexSizeGPU` | `Graphics/VertexBuffer` includes particle vertex buffers |

Fixed heap paths such as `Sound/Data` group allocations across callers.
For example, loading a sound under `Resource/Create` still charges `Sound/Data`.
Metal and WebGPU count each texture or buffer once in the shared graphics
totals. These totals cover all users of that resource type.

### Memory in the profiler

The engine samples memory once per profiler update. The in-game profiler,
Remotery and the HTML5 profiler all read the same **Memory** property tree.
Remotery and HTML5 report whole Kb. The in-game profiler converts these
values to Mb (1 Mb = 1,024 Kb = 1,048,576 bytes).

The in-game profiler shows **Memory (Mb)** and **Properties** separately.
Both sections are visible by default in the full view. The minimized header
shows the available memory totals in Mb. On narrow windows it uses shorter
labels and omits readings that do not fit. The Memory toggle also controls
these readings. Both toggles work on recorded frames and only affect the display.
The overlay shows two decimal places, or three for nonzero values below 0.1 Mb.

```lua
profiler.enable_ui(true)
profiler.set_ui_memory_visible(true)
profiler.set_ui_properties_visible(false)
```

**Resident** shows the process's resident memory (working set on Windows).
This can include pages from libraries, mapped files and the allocator itself.
**Peak Resident** is the highest value sampled since startup or reboot.
HTML5 shows **Wasm Memory** and **Peak Wasm Memory** instead.

**Graphics** shows the estimated graphics total and its six categories
in Mb when the adapter supports detailed tracking. Small categories below
1 Kb remain available in bytes through the endpoint.

**Heap** sums live allocations across all tracked scopes, including Lua,
before conversion to whole Kb. The overlay shows the combined Lua heaps
under **Heap** when native tracking is active. Otherwise it shows the Lua
garbage collector count under the platform memory reading.

Other scope rows show their own allocations, excluding children.
**Unscoped** covers intercepted allocations outside a scope. Subtracting
**Heap** from **Resident** cannot give **Unscoped** because resident pages
and live allocation sizes measure different things.

The overlay hides empty scope branches and rows below 1 Kb, except for
**Unscoped**. Builds with native memory scopes have room for 512 scope rows
alongside the regular 256 profiler properties. The overlay shows as many rows
as fit on screen. Use `/profiler/memory` for all registered paths, exact bytes,
peaks and allocation counts.

In Remotery, look for **Memory** in **Global Properties**. **Current** and
**Peak** report the platform readings. **Lua** is a child of **Current**.
With detailed tracking enabled, native heap scopes appear under **Tracked**
and graphics categories under **GraphicsEstimated** on supported platforms.

Clients reading the old profiler properties should migrate these paths even
when detailed memory is off.

| Previous property | New property | HTML5 path under `frame.detail.Root` |
| --- | --- | --- |
| `Profiler/Memory` | `Memory/Current` | `rmtp_Memory.rmtp_Current.value` |
| `Script/LuaMem` | `Memory/Current/Lua` | `rmtp_Memory.rmtp_Current.rmtp_Lua` |

On HTML5, enable `profiler.performance_timeline_enabled` to include memory in
the browser's `frame` marks. The browser keeps the `rmtp_` prefix. A counter
with children stores its own reading in `value`. Under `rmtp_Tracked`, each
scope has a `value` even before it gains children. Its child scopes appear
by name in `children` when present. Read the latest frame in the console.

```js
const frame = performance.getEntriesByName("frame", "mark").at(-1)
const memory = frame?.detail?.Root?.rmtp_Memory
if (memory) {
    console.log(memory.rmtp_Current.value, memory.rmtp_Current.rmtp_Lua, memory.rmtp_Peak)
    const heap = memory.rmtp_Tracked
    if (heap) console.log(heap.value, heap.children?.Unscoped?.value)
    const graphics = memory.rmtp_GraphicsEstimated
    if (graphics) console.log(graphics.value, graphics.Textures)
}
```

By default **Current** reports WebAssembly heap capacity. With
`profiler.track_detailed_memory` enabled it reports the allocator's in-use
bytes converted to Kb. Both single-threaded and threaded web builds support
native heap scopes. The browser's JavaScript heap is excluded.

### /profiler/gputrace

Capture complete rendered frames to a Metal `.gputrace` document without a native
extension. This requires macOS, the Metal graphics adapter, and an engine launched
with `METAL_CAPTURE_ENABLED=1`. Use the engine service port printed in the log.
Use a writable absolute output path on the engine host, with no existing trace at
that location.

```sh
ENGINE=http://127.0.0.1:8001
curl -fsS -X POST -H 'Content-Type: application/json' \
  --data '{"path":"/tmp/frame.gputrace","frames":1}' \
  "$ENGINE/profiler/gputrace"
curl -fsS "$ENGINE/profiler/gputrace"
curl -fsS -X DELETE "$ENGINE/profiler/gputrace"
```

`POST` schedules a capture and returns `pending`. `frames` defaults to 1 and
accepts integers from 1 through 10000. Query parameters are also accepted and
override JSON body fields. Use JSON for long paths, since the engine limits request
URLs to 127 bytes. Request headers and body together must be smaller than 65536
bytes, and output paths are limited to 1023 UTF-8 bytes. Incomplete uploads yield
to rendering and other service requests until the rest of the body arrives or the
connection times out. A second capture is rejected while one is pending or
active.

Capture starts before rendering the next frame and finishes after `Flip()` submits
the requested number of frames. Paused or iconified frames do not advance the
capture. `DELETE` cancels a pending capture or requests an early stop after the
current rendered frame; it does not delete the output. Shutdown and reboot also
stop captures before destroying the graphics context.

Poll `GET` until the state is `complete`, `canceled`, or `failed`. Success responses
use `{"ok":true,"data":{...}}`, with `state`, `path`, `frames`, `frames_captured`,
`stop_requested`, and an `error` string when capture startup failed. The initial
state is `idle`. Errors use
`{"ok":false,"error":{"status":400,"code":"bad_request","message":"..."}}`.
The endpoint and its OpenAPI entry are registered only on macOS builds. On macOS,
unsupported adapters or launch environments return HTTP 501.

#### Inspecting a trace with gpudebug

Open the completed trace in Xcode, or use Apple's GPU command-line tools if your
Xcode/macOS installation provides them:

```sh
xcrun --find gpudebug
gpudebug -t /tmp/frame.gputrace
```

At the `gpudebug>` prompt, use `list` and `go commands` to find command buffers,
encoders, and draw calls. Follow the names reported by `list --all`; their paths
depend on the capture. `info pipeline` inspects a selected draw's pipeline, and
`fetch color0` exports its color attachment. Use `help` or `man gpudebug` for the
commands supported by the installed tool.

For scripted analysis, `gpudebug -t /tmp/frame.gputrace -c "list"` starts a session.
Reuse its printed session id with `gpudebug -s <id> -c "<command>"`, then finish
with `gpudebug --terminate <id>`.

## Redirect service
The redirect service will redirect any request to the engine service on its actual port (see Engine Service)


## Log service
The log service can be used to read logs from the engine using a TCP socket.


## Remotery
Remotery, the high performance profiler used in Defold, serves data on port 17815 using a Web Socket connection.
