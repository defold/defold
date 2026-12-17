# IBL compiler

`iblc` is the native tooling module for baking image-based lighting data. It is
separate from the graphics API and the runtime engine. The native core uses
`dmGraphics`; a JNI facade and a standalone verification tool share that core.

The native library loads a 2:1 Radiance HDR panorama. Metal or Vulkan raster
shaders bake the environment and irradiance cubemaps, GGX specular mipmaps
and an optional BRDF integration LUT. The CPU projects the original panorama
into nine diffuse spherical harmonic (SH9) coefficients per channel. The tool
exports CPU-owned RGBA32F images as HDR files and writes the coefficients into
a versioned manifest. A native sphere preview uses a local copy of the engine
PBR shader helpers with an IBL lighting contribution.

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
cmake --build tmp/iblc-build --target run_test_iblc_jni
cmake --build tmp/iblc-build --target run_test_iblc_host
cmake --build tmp/iblc-build --target run_test_iblc_read_pixels
cmake --build tmp/iblc-build --target run_test_iblc_bake
cmake --build tmp/iblc-build --target run_test_iblc_cli
cmake --build tmp/iblc-build --target run_test_iblc_preview
cmake --build tmp/iblc-build --target run_test_iblc_pbr
```

The build compiles the GLSL shaders to SPIR-V with the SDK's `glslang` and, for
Metal, to MSL with `shaderc_standalone`. The shader compiler is built from source
when its host target is available, otherwise the installed SDK executable is
used. Bake shaders are embedded into `iblc`, and preview shaders into the
executable; no compiler or shader files are needed at runtime. A build step
extracts Metal argument-buffer indices from the generated MSL so bindings follow
the compiler output, including per-stage differences.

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

## Convert a panorama

```sh
tmp/iblc-build-root/engine/iblc/build/arm64-macos/src/standalone/iblc_standalone \
  --input /path/to/environment.hdr --output /path/to/new-output-directory \
  --size 256 --backend metal
```

Use `--backend vulkan` on a build with Vulkan. The input must be a 2:1
equirectangular Radiance HDR panorama, with north at the top. The face size defaults
to 256 and need not be a power of two. Dimensions must fit the graphics device's
texture limits and each native output face must occupy less than 2 GiB. The tool
requires a desktop graphics session even though its window is hidden.

The output directory must be new and its parent must exist. A successful run
creates `environment_px_m0.hdr`, `environment_nx_m0.hdr`, `environment_py_m0.hdr`,
`environment_ny_m0.hdr`, `environment_pz_m0.hdr`, `environment_nz_m0.hdr`, and
`manifest.json`. Failure returns a nonzero exit status; file-writing failures
remove partial output. Existing output directories are rejected.

The manifest's `version: 1` describes the source projection and dimensions, bake
settings, backend, encoding and row order. Each image records its output type,
face index, mip level, dimensions, relative file name and orientation vectors.
Future tooling can use these fields to assemble textures without relying on
file-name conventions. This is an intermediate verification format, not a
compiled Defold texture resource.

All computation uses linear radiance. There is no exposure adjustment, tone
mapping, gamma conversion or color-primary conversion. Native images contain
tightly packed RGBA32F with alpha one. HDR exports use Radiance RGBE: alpha is
omitted and RGB shares an 8-bit exponent, so files have lower precision than the
native results. Values above RGBE's maximum of approximately 1.69e38 are rejected;
very small values may quantize to zero. Input HDR metadata does not trigger color
or exposure corrections.

### Orientation

Rows run from top to bottom. Face indices match `dmGraphics::CubeMapFace`:

| Index | Face | Forward | Right | Down |
| --- | --- | --- | --- | --- |
| 0 | px | +X | -Z | -Y |
| 1 | nx | -X | +Z | -Y |
| 2 | py | +Y | +X | +Z |
| 3 | ny | -Y | +X | -Z |
| 4 | pz | +Z | +X | -Y |
| 5 | nz | -Z | -X | -Y |

For pixel `(x, y)`, use `u = (x + 0.5) / width` and
`v = (y + 0.5) / height`. Its direction is
`normalize(forward + (2*u - 1)*right + (2*v - 1)*down)`.
Panorama longitude is `atan2(z, x) / (2*pi) + 0.5`, with +X at the center and
+Z at three quarters of the width. Latitude is `acos(y) / pi`.
Sampling wraps at the longitude seam and clamps at the poles. Explicit bilinear
sampling uses a nearest sampler so it does not require hardware RGBA32F filtering.

### Native bake API and verification

Call `LoadHDR` on encoded bytes and an empty `Image`, create a context with
`NewContext`, then call `BakeEnvironment` with that image and `BakeSettings`.
The bake runs synchronously on the context's creating thread. Release the input
with `FreeImage` and the context with `DeleteContext`. The `BakeResult` owns its
CPU pixel buffers and remains valid after both are released. Call
`WriteEnvironment` to export it, then `DeleteBakeResult` to release it. The result
array carries output types, faces, mip levels and perceptual roughness.
For the full pipeline, use `BakeIBL` and `WriteBakeResult`. BRDF LUT images use
`CUBE_FACE_COUNT` as a non-cubemap face sentinel. The full result contains the six
environment faces, six irradiance faces, specular faces grouped by increasing mip
level, and the optional BRDF LUT. Each group of six follows the face order above.

The native bake tests use constant and analytic directional panoramas to check
HDR range, face orientation, seam and pole sampling, repeated bakes, result
ownership and invalid input. The CLI tests independently decode exported RGBE
files and verify the manifest, pixel values, argument handling and preservation
of existing output. Both default to Metal on macOS and Vulkan elsewhere. To test
Vulkan on macOS:

```sh
IBLC_TEST_BACKEND=vulkan cmake --build tmp/iblc-build --target run_test_iblc_bake
IBLC_TEST_BACKEND=vulkan cmake --build tmp/iblc-build --target run_test_iblc_cli
```

## Full IBL bake

```sh
iblc_standalone --ibl --input environment.hdr --output new-directory --backend metal \
  --size 256 --min-specular-size 16 --irradiance-size 32 --brdf-size 128 --samples 1024
```

The example shows the defaults. Full IBL requires a power-of-two cube size of
at least 2. `--min-specular-size` takes a power of two from 1 to 4096. The baker
caps this minimum at half the cube size so the mirror and rough endpoints always
have separate levels. The default 256 cube produces five levels at 256, 128, 64,
32 and 16 pixels per face. Set the minimum to 1 to bake down to 1×1.
`--irradiance-size`, `--brdf-size` and `--samples` accept integers from 1 to 4096.
Dimensions must also fit device and native-buffer limits. Omit `--ibl` and
`--preview` for the original environment-only conversion and version 1 manifest.

Full bakes and standalone BRDF exports use manifest version 3. A full export
includes `irradiance_<face>_m0.hdr`, `specular_<face>_m<mip>.hdr` and, by default,
`brdf_lut_m0.hdr`. The LUT stores A in red, B in green and zero in blue.
RGBE quantizes channels with a shared exponent. Texture tooling can use the native
float buffers to retain precision.

### Sampling the baked data

- Both diffuse representations store irradiance divided by pi (`E_over_pi`).
  Apply diffuse color once. `diffuse_sh` holds nine RGB triples in the order
  given by `diffuse_sh_basis`. For unit normal `(x,y,z)`, multiply the triples
  by `[1, y, z, x, x*y, y*z, 3*z*z-1, x*z, x*x-y*y]`, sum, and clamp each
  channel to zero or above. Native results store the 27 floats in `m_DiffuseSH`.
  The CPU integrates each panorama texel over its solid angle as a constant
  radiance patch. The coefficients include basis normalization and the Lambertian
  band weights 1, 2/3 and 1/4. The cubemap uses a separate GPU convolution.
- Specular uses GGX with `alpha = r²` for perceptual roughness `r`. Mip zero
  copies the environment exactly. Read `specular_mip_count` (native
  `m_SpecularMipCount`) and use `lod = (count - 1) * r * (2 - r)`. Each image
  records its roughness `r = 1 - sqrt(1 - mip / (count - 1))`. Consumers of
  version 2 manifests used a linear mapping. Rebake those assets before using
  the new mapping. Preserve the authored mip levels during texture import.
- The BRDF LUT uses NdotV horizontally and perceptual roughness vertically,
  increasing from the top row. It uses height-correlated Smith GGX visibility and
  the engine material's minimum roughness of 0.04. Specular response is `f0*A + f90*B`.

GPU convolution uses deterministic Hammersley samples. Diffuse uses cosine-weighted
hemisphere sampling; specular uses GGX half-vector sampling with V=N and NdotL
weighting. The LUT integrates the same visibility function as the engine BRDF.
Diffuse and specular use filtered importance sampling. An internal source cubemap
has a face size rounded up to a power of two from `panoramaWidth / 4`, independent
of the output size. Its base level integrates 8x8 panorama samples per cube texel;
its ordinary mip chain averages linear radiance with solid-angle weights. Both
passes run as GPU raster shaders. The current graphics API has no texture-copy or
render-to-mip operation, so float readback/upload assembles the source texture.

Each convolution sample uses its direction PDF to estimate an angular footprint,
`1 / (sampleCount * pdf)`. The ratio to the average source cube texel solid angle
selects the source LOD: `0.5 * log2(sampleAngle / texelAngle)`, clamped to the chain.
Specular uses a +1 source-LOD bias (four times the sample area) to overlap
footprints and reduce residual bright-light structure; diffuse uses zero bias.
Explicit spatial and mip interpolation handles cube edges without requiring
hardware RGBA32F filtering. The source mips are distinct from the exported GGX
roughness mips. Environment output and specular mip zero retain the original
panorama conversion; the BRDF LUT is unchanged. Manifest v3 records the filtering
method in `prefilter_sampling`, `source_mips` and `source_lod_bias`.

Filtering greatly reduces bright-light speckles at practical sample counts.
Source reprojection and finite-sample convolution remain approximations; very
small lights can still require higher source resolution or more samples.

### Reusing a BRDF LUT

The BRDF depends on the integration settings and shading model alone. To
generate it once for multiple environments, use separate output directories.

```sh
iblc_standalone --brdf-lut --output shared-lut --brdf-size 128 --samples 1024
iblc_standalone --ibl --no-brdf-lut --input environment.hdr --output new-environment
```

`--brdf-lut` needs a graphics context and takes no panorama. Its output contains
one LUT and its manifest. `--no-brdf-lut` skips integration and export for
offline `--ibl` bakes. The PBR preview always generates the LUT. Native callers
can use `BakeBrdfLut` with `WriteBakeResult` and `DeleteBakeResult`, then set
`BakeSettings::m_IncludeBrdfLut` to false for `BakeIBL`.

## Sphere preview

```sh
iblc_standalone --preview --input environment.hdr --backend metal \
  --metallic 1 --roughness 0.25 --exposure 0
```

`--preview` performs a full bake, uploads the CPU results into GPU textures and
draws one procedural sphere. `--output` optionally exports the same results.
`--metallic` and `--roughness` accept values in [0,1], with the defaults shown above;
the PBR material clamps effective roughness to at least 0.04. Base color is fixed
at linear RGB (0.8,0.8,0.8). `--reflection` selects the original environment-only
mirror diagnostic, which does not use material metallic/roughness settings.

The camera is fixed, with no UI or mouse input. Close the window to exit.
`--exposure` sets display exposure in stops (range -20 to 20), followed by Reinhard
tone mapping and sRGB encoding. Baked radiance remains unchanged. The preview uses
only the environment for lighting; indirect diffuse and specular remain separate
through the engine's PBR material derivation and lighting composition. Diffuse
energy sharing uses a roughness-aware Schlick approximation. The local PBR helper
copies are under `src/standalone/shaders`, with their source revision recorded.

The preview uses SH9 by default (`--diffuse sh`). Use `--diffuse cubemap` to
compare the independently filtered irradiance cubemap. Both modes use the
same specular cubemap and BRDF LUT. Explicit
spatial and mip interpolation with nearest samplers preserves RGBA32F radiance
without depending on hardware float32 filtering. Cross-face taps follow the same
orientation convention as the baker.

For repeatable GPU verification, `--frames N` exits after N rendered frames.
`--capture image.png` saves an 800x600 offscreen rendering of the same sphere and
defaults to one frame unless `--frames` is supplied. Existing capture files are
rejected. The preview requires a desktop session even in capture mode.

```sh
cmake --build tmp/iblc-build --target run_test_iblc_preview run_test_iblc_pbr
IBLC_TEST_BACKEND=vulkan cmake --build tmp/iblc-build --target run_test_iblc_preview run_test_iblc_pbr
```

The reflection test independently traces rays against a sphere. The full tests
check analytic E/pi irradiance, constant radiance at every mip, the LUT against
uniform-hemisphere BRDF quadrature, complete exports and PBR texture bindings.
Bright-light tests check diffuse/specular convergence and energy at the equator,
longitude seam and pole, including odd-sized and minimal input panoramas.
A localized HDR light must produce a broader, dimmer specular highlight as
roughness increases.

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

Vulkan validation
layers are enabled in the tests only with `-DWITH_VULKAN_VALIDATION=ON` and the
corresponding SDK dependencies installed.

## Native context ownership

`dmIblc::NewContext(params, &context)` returns a `Result` and an opaque handle.
On failure the handle is null and acquired resources are released. Destroy a
successful context using `dmIblc::DeleteContext(context)` on the creating thread.
The native host owns the window, graphics context and job system; bake passes can
use the graphics handle through the private module interface.

Window operations belong on the main thread. macOS creation checks this
explicitly; deletion checks thread ownership on all desktop platforms. A rejected
deletion leaves the context alive for its owner to release. The graphics/platform
APIs use process-wide state, so only one IBL context can be active. The host must
have exclusive use of those APIs; it cannot run alongside another engine host in
the same library instance.

## Java facade

Java callers can set `-Diblc.library=<absolute-shared-library-path>` or add the
library directory to `-Djava.library.path=<directory>`, then call
`IblcJni.GetVersion()`. Loading errors propagate to the caller.

`IblcJni.Bake` runs the complete native bake and returns Java-owned direct pixel
buffers with output type, face, mip, dimensions and roughness. For example:

```java
byte[] hdr = java.nio.file.Files.readAllBytes(java.nio.file.Paths.get("environment.hdr"));
IblcJni.BakeSettings settings = new IblcJni.BakeSettings(256, 32, 128, 1024);
IblcJni.BakeResult result = IblcJni.Bake(hdr, settings, IblcJni.Backend.AUTO);
for (IblcJni.BakeImage image : result.images()) {
    java.nio.FloatBuffer rgba = image.pixels();
    // Use image.type, face, mipLevel, width, height and roughness to assemble textures.
}
```

The result also records the actual backend, source dimensions and bake settings.
`result.diffuseSH()` returns a copy of the 27 coefficients. Use
`result.specularMipCount` to compute LOD. The six-argument settings constructor
adds `minSpecularSize` and `includeBrdfLut` after the sample count. Use
`IblcJni.BakeBrdfLut(settings, backend)` for a standalone `BakeImage`.

The output order, orientation, E/pi normalization and BRDF conventions match the
native API and manifest v3. `CubeFace.NONE` identifies the BRDF LUT. `pixels()`
returns a read-only direct FloatBuffer; `bytes()` returns a read-only direct
ByteBuffer in native byte order. Each call returns a fresh view with independent
position/limit. Rows are top-to-bottom linear RGBA32F, with alpha one. There is no
RGBE encoding, display conversion or precision loss in this transfer.

Every call creates, bakes with and destroys its native graphics context. The
input is copied before decoding; callers must not mutate it during the call.
Output pixels are copied into buffers allocated by Java. Native results are
freed before return, including when Java allocation throws. Java buffers and
their views remain valid across subsequent bakes and are reclaimed by the JVM;
there is no native result handle or explicit close operation.

The call is synchronous. In a GUI application, invoke it from a worker and keep
the application's main event loop available. On macOS, native graphics work is
dispatched synchronously to that main thread; it executes directly if already
there. The main thread must not wait for a worker that is waiting for this
dispatch. The standard Java launcher needs no `-XstartOnFirstThread` option.
Embedded JVM launchers must provide a working native main run loop. A bake
currently occupies the main thread for its GPU work; progress/cancellation and
moving rendering off that thread remain future work.

The macOS wrapper preserves the host application's delegate, menu, activation
policy and registered user defaults while creating and destroying Cocoa windows.
It does not take ownership of the JavaFX event loop. Concurrent or reentrant
bakes are rejected with `RESULT_CONTEXT_IN_USE` (-2), rather than queued. The
guard also covers image decoding and result transfer. Exclusive ownership of
this library's graphics/platform globals is still required.

`AUTO` selects Metal on macOS and Vulkan on other desktops. Explicit selections
never fall back. The shared library includes only the enabled Metal/Vulkan
baking adapters. Other backend selections return `RESULT_ADAPTER_UNSUPPORTED`;
an unbuilt supported adapter returns `RESULT_ADAPTER_UNAVAILABLE`. Vulkan must
be enabled with `-DWITH_VULKAN=ON`. A desktop graphics session is still required.

Invalid Java settings throw `IllegalArgumentException`; null arguments throw
`NullPointerException`. Native failures throw `IblcJni.BakeException`, with the
native result code in `result` and the operation/result literal in its message.
JVM allocation failures propagate as `OutOfMemoryError`. No partial result is
returned, and the next call can retry after a failure.

`iblc_shared` compiles the same baker and embedded shaders as the static library,
and links sanitizer-free graphics/platform/dlib/ddf/image dependencies. This
also applies when native executable tests are built with sanitizers.

`run_test_iblc_jni` uses `-Xcheck:jni` and exercises full output metadata and float
data, retained buffers, repeated context lifetimes, invalid input/settings,
unsupported backends, worker/concurrent calls, and recovery from Java direct
memory exhaustion. On macOS it also checks the native main-thread path using
`-XstartOnFirstThread`. Select Vulkan with `IBLC_TEST_BACKEND=vulkan`.

An optional JavaFX hosting test opens a small window, bakes from a worker and the
UI thread, then verifies subsequent UI dispatch and shutdown. Set
`-DIBLC_TEST_JAVAFX_MODULE_PATH=<module-path>` when configuring CMake, pointing at
the matching JavaFX base/graphics modules and platform natives, then run
`run_test_iblc_javafx`. JavaFX is not a library dependency. This optional test
omits `-Xcheck:jni` because JavaFX's own native window/shutdown code emits warnings;
the ordinary JNI suite retains strict checking.

Bob/editor packaging and resource integration remain separate deliveries.
