# IBL compiler

`iblc` is the native tooling module for baking image-based lighting data. It is
separate from the graphics API and the runtime engine. The native core uses
`dmGraphics`; a JNI facade and a standalone verification tool share that core.

The native library loads an equirectangular Radiance HDR panorama, converts it to
environment, diffuse irradiance, GGX specular mipmaps and a BRDF integration LUT
using raster shaders on Metal or Vulkan. Results are CPU-owned RGBA32F images,
exportable as HDR files with a versioned manifest. A native sphere preview uses
a local copy of the engine PBR shader helpers with an IBL lighting contribution.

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
level, and the BRDF LUT. Each group of six follows the face order above.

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
  --size 256 --irradiance-size 32 --brdf-size 128 --samples 1024
```

`--ibl` adds diffuse irradiance, the complete specular roughness mip chain down to
1x1, and the environment-independent BRDF LUT. Full IBL requires a power-of-two
cube size of at least 2. The other sizes are positive integers; `--samples`
accepts 1 through 4096. The command above shows the defaults. Dimensions must also
fit device and native-buffer limits. The earlier environment-only conversion
remains available by omitting `--ibl` and `--preview`.

The full export uses manifest version 2. It adds `irradiance_<face>_m0.hdr`,
`specular_<face>_m<mip>.hdr`, and `brdf_lut_m0.hdr`, with explicit dimensions and
roughness per specular image. The LUT stores A in red, B in green and zero in
blue. RGBE is a verification/export format with shared-exponent quantization;
future texture tooling can consume the native float buffers to retain precision.

The conventions are:

- Diffuse stores irradiance divided by pi (`E_over_pi`). Apply diffuse color once.
- Specular uses GGX, with `alpha = perceptualRoughness²` and
  `roughness = mip / (mipCount - 1)`. Mip zero copies the environment exactly.
- The BRDF LUT uses NdotV horizontally and perceptual roughness vertically,
  increasing from the top row. It uses height-correlated Smith GGX visibility and
  the engine material's minimum roughness of 0.04. Specular response is `f0*A + f90*B`.

Convolution uses deterministic Hammersley samples. Diffuse uses cosine-weighted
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
panorama conversion; the BRDF LUT is unchanged. Manifest v2 records the filtering
method in `prefilter_sampling`, `source_mips` and `source_lod_bias`.

Filtering greatly reduces bright-light speckles at practical sample counts.
Source reprojection and finite-sample convolution remain approximations; very
small lights can still require higher source resolution or more samples.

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

The preview binds a specular cubemap, irradiance cubemap and BRDF LUT. Explicit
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
