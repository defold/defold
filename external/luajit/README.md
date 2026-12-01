# LuaJIT

LuaJIT is built from the bundled upstream revision
`63c8f1a9b479ba5518cf6a170ff7729178bc3cfd`. The patches are applied in order:

1. `defold.patch` prefixes public Lua symbols and preserves Defold's 16-byte userdata and allocator alignment.
2. `defold-wasm.patch` adds the Wasm interpreter and its regression tests.

Both patch hashes participate in the extracted-source signature, so changing
either patch causes the source tree to be regenerated. The Wasm additions do
not replace the native assembler backends.

Build and install it through the regular Defold platform setup:

```sh
./scripts/build.py --platform=arm64-macos install_ext
```

`build_ext` rebuilds source dependencies without reinstalling packages. It
builds host dependencies first when cross-compiling. LuaJIT is included on
native targets and both `wasm-web` and `wasm_pthread-web`. MemorySanitizer
builds retain the engine's Lua 5.1 implementation.

To build just LuaJIT from the repository root, with the platform SDK installed:

```sh
cmake -S external/luajit -B external/luajit/build/arm64-macos -G Ninja \
  -DTARGET_PLATFORM=arm64-macos -DBUILD_TESTS=OFF \
  -DDEFOLD_BUILD_HOME="$PWD" -DDEFOLD_SDK_ROOT="$DYNAMO_HOME"
cmake --build external/luajit/build/arm64-macos
cmake --install external/luajit/build/arm64-macos
```

The static library installs into `ext/lib/<platform>` and headers into
`ext/include/luajit-2.1`. Host builds install Lua modules into
`ext/share/luajit/jit`; cross-builds preserve these host modules. When building a
cross-target directly with CMake, build and install the host first.
Desktop targets also install `ext/bin/<platform>/luajit-64` (with `.exe` on
Windows), which Bob uses to compile both 32-bit and 64-bit bytecode.

The runtime inherits `defold_sdk` compiler, SDK and platform settings. CMake
host tools generate the VM and headers using the target compiler's
LuaJIT architecture settings. Mobile targets keep JIT disabled and dual-number
mode; `armv7-android` also disables GC64 and uses internal unwinding. Console
targets disable JIT and use the system allocator. Xbox keeps FFI enabled;
other console targets disable FFI. A 32-bit target requires a matching 32-bit host
toolchain, such as Linux with `libc6-dev-i386` and `gcc-multilib` installed. On
Windows, CMake selects the x86 compiler and SDK libraries for these generators.
On macOS, the generators are built as 32-bit WebAssembly and run in Node.
`./scripts/build.py --platform=armv7-android install_sdk` also installs the Web
SDK needed for these generators. A local Emscripten installation can be selected
through `EMSDK` or `EMSCRIPTEN`. `./scripts/build.py check_sdk --platform=armv7-android`
verifies the Android toolchain and, on macOS, the Emscripten compiler and Node
needed by the generators. The runtime still uses the Android SDK and its platform
flags.
See the [upstream cross-compilation requirements](https://luajit.org/install.html#cross).

To update, change the revision in `version.sh` and `CMakeLists.txt`, bundle
the corresponding upstream archive, and regenerate `defold.patch` with
`make-patch.sh`. Rebase `defold-wasm.patch` against the symbol-renamed source,
then verify that both patches apply in that order. LuaJIT is installed directly
and no package tarballs are built.

## Web runtime and bytecode

Web builds use Lua 5.1 by default. To opt in to the experimental LuaJIT
interpreter, select an app manifest in `game.project` under
`native_extension.app_manifest` and add:

```yaml
platforms:
  wasm-web:
    context:
      excludeLibs: [lua]
      libs: [luajit-5.1]
```

Use `wasm_pthread-web` for the pthread target, or `web` to select both.
The normal app-manifest library selection chooses the runtime; there is no
runtime browser check or automatic fallback. CMake engine and test builds can
select the interpreter with `-DWITH_LUAJIT=ON`.

The Wasm interpreter disables JIT compilation, FFI and profiling, and uses
dual-number mode and LuaJIT's built-in allocator with Defold's 16-byte alignment.
It uses an iterative dispatcher, requires no Wasm tail-call instructions, and
works with Emscripten's default JavaScript-based setjmp/longjmp support.
No additional tail-call or Wasm exception-handling flags are required.
The web browser minimums are unchanged. Asyncify remains supported, including
suspension from C callbacks through Lua, coroutines, protected calls and C/Lua
reentry; the regression runner exercises JavaScript promises with Asyncify enabled.
Native targets continue to use the existing assembler backends.

For opted-in web builds, Bob packages 32-bit, non-GC64 LuaJIT bytecode for
`.lua`, `.script`, `.gui_script` and `.render_script` resources. Bob computes the
runtime selection once before creating build tasks and includes it in every Lua
builder's compiler signature, so runtime changes invalidate cached Lua resources.
Unrelated app-manifest edits retain their Lua cache signatures. If a bundle
includes both web architectures and only one selects
LuaJIT, Bob keeps shared source that both engines can load. Use `web` in the
manifest to select LuaJIT for both, or `--architectures=wasm-web` to build only
that target with bytecode. Default Lua web builds keep source, and the explicit
`--use-uncompressed-lua-source` option still packages source with either runtime.
The default encryption and archive-compression flags are preserved.

Bob uses the rebuilt native `luajit-64` and matching `jit` modules at the pinned
revision, with the existing `-W` bytecode option. The upstream version-2 bytecode
format is unchanged; GC64 (`-X`) bytecode is rejected by the Wasm interpreter.
Rebuild Bob after installing the updated host compiler and modules, and rebuild
web content together with the selected engine.
