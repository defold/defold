#!/usr/bin/env python3
"""Bundles the graphics restore test project for the web with bob-light and a locally built engine.

    build_bundle.py --bob-light <bob-light.jar> --engine <dmengine.js> --variant webgl2|webgl1|webgpu --output <dir>

Bob takes the engine from DM_BOB_ROOTFOLDER/wasm-web, so no engine is downloaded and no build
server is used. The project gets the builtins of every engine module, as the engine embeds them.
The bundle is written to <output>/bundle/graphics_restore.

  webgl1  WebGL 1 hint and GLSL ES 100 shaders. model_static draws with the builtin model.material,
          because the builtin gltf.fp indexes its light array in a way GLSL ES 100 rejects.
  webgpu  WGSL shaders next to GLSL. The engine must be linked with WITH_WEBGPU=ON.

An engine linked with WITH_WEBGPU=ON has both adapters and asks the loader whether the browser has
a WebGPU adapter, so every bundle of it needs the loader's adapter probe. Bob writes the probe only
when an app manifest selects the WebGPU adapter, and such a manifest requires a build server, so
the probe is copied from the loader template of bob-light, as Bob would write it.
"""

import argparse
import filecmp
import os
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROJECT = HERE / "project"
ENGINE_ROOT = HERE.parents[3]
TITLE = "graphics_restore"
LOADER_TEMPLATE = "com/dynamo/bob/bundle/resources/web/dmloader.js"

WEBGL1_MODEL_STATIC = """mesh: "/builtins/assets/gltf/cube.gltf"
name: "model_static"
default_animation: ""
materials {
  name: "default"
  material: "/builtins/materials/model.material"
  textures {
    sampler: "tex0"
    texture: "/images/gradient.png"
  }
}
create_go_bones: false
"""


def stage(source, variant):
    if source.exists():
        shutil.rmtree(source)
    shutil.copytree(PROJECT, source)
    builtins = source / "builtins"
    for content in sorted(ENGINE_ROOT.glob("*/content/builtins")):
        shutil.copytree(content, builtins, dirs_exist_ok=True)
    if variant == "webgl1":
        (source / "scenes" / "components" / "model_static.model").write_text(WEBGL1_MODEL_STATIC)


def enable_webgpu_probe(loader, bob_light):
    with zipfile.ZipFile(bob_light) as jar:
        template = jar.read(LOADER_TEMPLATE).decode("utf-8")
    blocks = re.findall(r"\{\{#DEFOLD_HAS_WEBGPU\}\}\n?(.*?)[ \t]*\{\{/DEFOLD_HAS_WEBGPU\}\}", template, re.S)
    if len(blocks) != 3 or any("{{" in b for b in blocks):
        sys.exit(f"{LOADER_TEMPLATE}: expected 3 DEFOLD_HAS_WEBGPU sections, found {len(blocks)}")
    probe, condition, start = blocks
    text = loader.read_text()

    def replace_once(pattern, new):
        nonlocal text
        text, count = re.subn(pattern, lambda _: new, text)
        if count != 1:
            sys.exit(f"{loader}: {pattern!r} matches {count} times")

    replace_once(r"\n    hasWebGLSupport: function\(\) \{", "\n" + probe + "\n    hasWebGLSupport: function() {")
    replace_once(r"if \(Module\.hasWebGLSupport\(\)\) \{", "if (Module.hasWebGLSupport()" + condition + ") {")
    # Without WebGPU the loader starts the engine at once instead of after the adapter probe
    replace_once(r"\n[ \t]*startApp\(\);\n", "\n" + start)
    loader.write_text(text)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--bob-light", required=True, type=Path)
    parser.add_argument("--engine", required=True, type=Path, help="dmengine.js of a wasm-web build; dmengine.wasm next to it")
    parser.add_argument("--variant", required=True, choices=["webgl2", "webgl1", "webgpu"])
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--java", default="java")
    args = parser.parse_args()

    out = args.output.resolve()
    engine_js = args.engine.resolve()
    engine_wasm = engine_js.with_suffix(".wasm")
    has_webgpu = "navigator.gpu" in engine_js.read_text()
    if args.variant == "webgpu" and not has_webgpu:
        sys.exit(f"{engine_js} has no WebGPU adapter: build it with WITH_WEBGPU=ON")

    root = out / "bob-root"
    shutil.rmtree(root, ignore_errors=True)
    (root / "wasm-web").mkdir(parents=True)
    shutil.copy(engine_js, root / "wasm-web" / "dmengine.js")
    shutil.copy(engine_wasm, root / "wasm-web" / "dmengine.wasm")

    source = out / "project"
    stage(source, args.variant)
    bundle = out / "bundle"
    shutil.rmtree(bundle, ignore_errors=True)

    settings = []
    if args.variant != "webgl2":
        settings = ["--settings", str(HERE / "settings" / f"{args.variant}.ini")]
    env = dict(os.environ, DM_BOB_ROOTFOLDER=str(root))
    command = [args.java, *os.environ.get("DM_JAVA_RUNTIME_FLAGS", "").split(), "-jar", str(args.bob_light.resolve()),
               "--root", str(source), "--output", "build/default",
               "--platform", "wasm-web", "--architectures", "wasm-web", "--variant", "debug",
               *settings, "--bundle-output", str(bundle), "build", "bundle"]
    subprocess.run(command, cwd=source, env=env, check=True, stdin=subprocess.DEVNULL)

    target = bundle / TITLE
    # Bob downloads a released engine if it can't find the local one
    if not filecmp.cmp(engine_wasm, target / f"{TITLE}.wasm", shallow=False):
        sys.exit(f"{target} doesn't contain {engine_wasm}")
    if has_webgpu:
        enable_webgpu_probe(target / "dmloader.js", args.bob_light)
    print(f"bundled {args.variant} into {target}")


if __name__ == "__main__":
    main()
