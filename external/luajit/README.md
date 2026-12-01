# LuaJIT

LuaJIT is built from the bundled upstream revision
`63c8f1a9b479ba5518cf6a170ff7729178bc3cfd`, with `defold.patch` renaming its
public Lua symbols to avoid conflicts with other libraries and preserving
Defold's 16-byte userdata and allocator alignment.

Build and install it through the regular Defold platform setup:

```sh
./scripts/build.py --platform=arm64-macos install_ext
```

`build_ext` rebuilds source dependencies without reinstalling packages. It
builds host dependencies first when cross-compiling. LuaJIT is included on
native targets; web targets use the engine's Lua 5.1 implementation.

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

To update LuaJIT, change the revision in `version.sh` and `CMakeLists.txt` and
bundle the corresponding upstream archive. In a clean LuaJIT checkout at that
revision, apply the existing Defold patch and stage any adjustments needed for
the new upstream code. Run these commands from the Defold repository root:

```sh
git -C "$LUAJIT_CHECKOUT" apply --index "$PWD/external/luajit/defold.patch"
external/luajit/make-patch.sh "$LUAJIT_CHECKOUT"
```

The script writes `external/luajit/defold.patch` from the staged tree, including
new files such as `src/lua_rename.h`.
