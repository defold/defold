# IBL compiler

`iblc` is the native tooling module for baking image-based lighting data. It is
separate from the graphics API and the runtime engine. The native core will use
`dmGraphics`; a JNI facade and a standalone verification tool share that core.

The native library can create and destroy a graphics context and report its
backend. Metal and Vulkan also support floating-point readback through
`dmGraphics`. HDR input, IBL filtering and texture output will follow in later
steps.

## Targets and installation

| Target | Purpose | SDK destination |
| --- | --- | --- |
| `iblc` | Native static library, without a JVM dependency | `lib/<platform>/` |
| `iblc_shared` | JNI shared library | `lib/<platform>/` |
| `iblc_jar` | `iblc.jar`, containing `com.dynamo.bob.pipeline.IblcJni` | `share/java/` |
| `iblc_standalone` | Native verification executable | `bin/<platform>/` |

The native header is installed to `include/iblc/iblc.h`. Desktop and host-tools
builds include the module. Bob/editor distribution and asset integration are
separate follow-up work.

## Build and verify

With the normal Defold SDK dependencies installed, enter `./scripts/build.py shell`
and run from the repository root (substitute the platform tuple for your host):

```sh
cmake -S . -B tmp/iblc-build -G Ninja \
  -DDEFOLD_BUILD_HOME="$PWD/tmp/iblc-build-root" \
  -DTARGET_PLATFORM=arm64-macos \
  -DDEFOLD_SELECTED_ENGINE_LIBS=dlib,ddf,platform,graphics,iblc \
  -DDEFOLD_SKIP_BOB_LIGHT=ON \
  -DBUILD_TESTS=ON
cmake --build tmp/iblc-build --target iblc iblc_shared iblc_jar iblc_standalone
cmake --build tmp/iblc-build --target run_test_iblc
cmake --build tmp/iblc-build --target run_test_iblc_host
cmake --build tmp/iblc-build --target run_test_iblc_read_pixels
```

The smoke test runs the native tool and calls the native version function through
the packaged JAR. It tests both an explicit library path and normal JVM library
lookup. The host tests exercise real graphics initialization, repeated creation,
ownership and thread checks, and recovery after requesting an unavailable backend.
They require a desktop graphics session; a hidden window is not a headless backend.

`iblc_standalone --help` describes the available options; `--version` calls the
native core. To verify graphics setup without baking:

```sh
tmp/iblc-build-root/engine/iblc/build/arm64-macos/src/standalone/iblc_standalone --probe
tmp/iblc-build-root/engine/iblc/build/arm64-macos/src/standalone/iblc_standalone --probe metal
```

The probe creates a hidden 64 x 64 window, a job system and a graphics context,
prints the selected backend, and releases them. It returns a nonzero exit code on
failure. `auto` uses the compiled adapters' normal priority order. An explicit
backend request never falls back. Backend availability follows the engine's CMake
graphics options, for example `-DWITH_VULKAN=ON`; macOS includes Metal by default.

## Floating-point readback

The typed `dmGraphics::ReadPixels` overload reads `TEXTURE_FORMAT_RGBA16F` or
`TEXTURE_FORMAT_RGBA32F` from color attachment zero. The requested format must
match the attachment; the result contains native-endian RGBA half or full floats
without clamping or conversion. It returns a `ReadPixelsResult`, including explicit
unsupported-format and unsupported-adapter results. The existing overload keeps
its BGRA8 output.

Call between `BeginFrame` and `Flip`. Readback waits for the GPU and returns tightly
packed rows, top first, with region coordinates measured from the bottom left.
It reads mip zero of the selected cubemap face and resolves MSAA attachments.
The POC can use separate render targets for the different roughness resolutions,
then assemble the mip chain in CPU-owned bake results. Rendering into arbitrary
mip levels is not a prerequisite for that approach.

The readback tests run through the hidden-window host. They verify HDR range,
float precision, channel order, all cube faces, cropped row layout, guard bytes,
MSAA, rendering after readback, invalid requests and legacy byte readback. The
test target is available when Metal or Vulkan is built. It defaults to Metal on
macOS and Vulkan elsewhere. To exercise Vulkan on macOS, build with
`-DWITH_VULKAN=ON` and run:

```sh
IBLC_TEST_BACKEND=vulkan cmake --build tmp/iblc-build --target run_test_iblc_read_pixels
```

OpenGL, DirectX, WebGPU and null adapters currently return `READ_PIXELS_UNSUPPORTED`
for typed readback. The POC should explicitly select Metal or Vulkan.

On macOS, Vulkan's adapter probe currently emits a GLFW-not-initialized diagnostic
before the window is created. The static Vulkan loader must be configured during
that probe, before GLFW initialization. Context creation and readback succeed;
cleaning up this probe diagnostic is separate follow-up work. Vulkan validation
layers are enabled in the tests only with `-DWITH_VULKAN_VALIDATION=ON` and the
corresponding SDK dependencies installed.

## Native context ownership

`dmIblc::NewContext(params, &context)` returns a `Result` and an opaque handle.
On failure the handle is null and acquired resources are released. Destroy a
successful context using `dmIblc::DeleteContext(context)` on the creating thread.
The native host owns the window, graphics context and job system; bake passes can
use the graphics handle through the private module interface.

GLFW window operations belong on the main thread. macOS creation checks this
explicitly; deletion checks thread ownership on all desktop platforms. A rejected
deletion leaves the context alive for its owner to release. The graphics/platform
APIs use process-wide state, so only one IBL context can be active. The host must
have exclusive use of those APIs; it cannot run alongside another engine host in
the same library instance.

## Java facade

Java callers can set `-Diblc.library=<absolute-shared-library-path>` or add the
library directory to `-Djava.library.path=<directory>`, then call
`IblcJni.GetVersion()`. Loading errors propagate to the caller.

The JNI facade currently exposes only the version query. The native graphics host
is linked into `iblc` and the standalone tool. Java sessions will need main-thread
dispatch on macOS and sanitizer-free builds of the graphics/platform dependencies
before the host is linked into `iblc_shared`. The existing JNI target remains
compiled without sanitizers.
