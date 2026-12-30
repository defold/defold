# Graphics context restore browser tests

These tests lose the graphics context of a real engine in Chromium and check that everything is
drawn as before once the engine has restored it. WebGL contexts are lost with `WEBGL_lose_context`,
WebGPU devices with `GPUDevice.destroy()`.

`project/` is a small Defold project. Its screen cells show the kinds of resource that the restore
recreates: sprites, tile maps, labels with bitmap, distance field and dynamic fonts and a rich-text
gradient, models with skinning, custom vertex attributes and two materials, meshes with edited and
runtime buffers, material constants, constant buffers, render targets, runtime textures and GUI
nodes, one of them untextured. The game
reports events and states through `window.testbed` and takes commands from the page. Its render
script calls `render.reload_resources()` when the context is restored.

Each test compares the cells of the frame before the loss with the frame after the restore. Two
runtime textures are never uploaded again by the game, so their cells must differ from the frame
before the loss. One of them is drawn with two filters, so its sampler changes while it has no
content. The browser must also report the context as lost, which proves that the loss was real. The
tests also fail on page errors, WebGL and WebGPU errors, resources the engine couldn't recreate,
scene setup errors, and when the engine didn't install the graphics adapter of the variant.

`scenes/late.collection` is loaded only by the tests that create programs and materials around a
loss. They lose the context inside a WebGL call of the engine, so the programs are created or
reloaded only in part.

| Variant | Bundle | Engine |
|---|---|---|
| `webgl2` | default | any wasm-web build |
| `webgl1` | `settings/webgl1.ini`: WebGL 1 hint, GLSL ES 100 | any wasm-web build |
| `webgpu` | `settings/webgpu.ini`: WGSL shaders | built with `WITH_WEBGPU=ON` |

`build_bundle.py` bundles the project with `bob-light.jar` and the `dmengine` of the build, so no
build server is used.

## Running

After setting up the web SDK and engine dependencies as described in
[`scripts/cmake/README.md`](../../../../../scripts/cmake/README.md), run from the repository root:

```sh
npm ci --prefix engine/engine/src/test_browser/graphics_restore
npm exec --prefix engine/engine/src/test_browser/graphics_restore -- playwright install --with-deps --no-shell chromium
cmake -S . -B engine/build/wasm-web -G Ninja -DTARGET_PLATFORM=wasm-web -DBUILD_TESTS=ON -DWITH_WEBGPU=ON
cmake --build engine/build/wasm-web --target run_test_graphics_restore_browser
```

Without `-DWITH_WEBGPU=ON`, the `webgpu` variant is left out, and the Docker command below needs
`--project=webgl2 --project=webgl1`. The `run_test_graphics_restore_browser_smoke`
target runs only the test tagged `@smoke` on WebGL 2. CI runs it for every change; the engine
nightly runs every variant.

Chromium runs headless with SwiftShader, so no GPU is needed. On macOS, run the tests in the
Linux container to match CI:

```sh
docker run --rm --init --ipc=host --platform linux/amd64 \
  -v "$PWD/engine/engine/src/test_browser/graphics_restore:/tests:ro" \
  -v "$PWD/engine/engine/build/wasm-web/src/test_browser/graphics_restore:/bundles:ro" \
  -v "$PWD/engine/engine/build/wasm-web/graphics-restore-results:/results" \
  -w /tests -e CI=1 -e DEFOLD_GRAPHICS_RESTORE_BUNDLES=/bundles \
  -e PLAYWRIGHT_HTML_OUTPUT_DIR=/results/playwright-report \
  mcr.microsoft.com/playwright:v1.63.0-jammy \
  node node_modules/@playwright/test/cli.js test --output=/results/test-results
```

The bundles are built by the targets `graphics_restore_browser_bundle_<variant>`. Reports are in
`playwright-report/` and `test-results/` alongside this file; each test attaches the browser
console and the events of the game.
