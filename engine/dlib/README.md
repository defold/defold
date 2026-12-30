File embedding
--------------

Use `defold_embed_to_header` in the module's `CMakeLists.txt`. Provide an input file, an output header and an output C++ file. Add the generated C++ file to the consuming target and include the generated header to access the data and its size. For `test.embed` the default symbols are `TEST_EMBED` and `TEST_EMBED_SIZE`.

The [dlib test target](src/test/CMakeLists.txt) embeds `data/test.embed` this way. After configuring the engine with tests enabled, run it from the repository root:

```sh
cmake --build engine/build/arm64-macos --target run_test_embed
```

Replace `arm64-macos` with your configured platform.

Memory profiling
----------------

Enable **Profiler → Detailed Memory** in `game.project`
to collect [scoped heap counters](../docs/DEBUG_PORTS_AND_SERVICES.md#profilermemory)
in the debug engine. Tracking is off by default. The null profiler never
installs allocation hooks. Building with `-DWITH_MEMORY_SCOPES=OFF` also
compiles away the scope macro.

Global C++ allocation operators apply to the entire executable. On macOS,
iOS and Linux, an extension can supply its own `operator new` and
`operator delete`. Use the Defold allocation functions inside the replacement
pair to keep those bytes visible. On targets where the linker reports
conflicting operators, choose **Profiler → None** in the app manifest to
exclude the profiler from the whole game. The project setting only controls
collection at runtime.

For portable heap tracking in C and C++, include `<dmsdk/dlib/memory.h>`.
Use `Alloc`, `Calloc` and `Realloc` with `Free`.
For aligned storage, pair `AlignedAlloc(alignment, size)`
with `AlignedFree`. The alignment must be a power of two at least as large
as `sizeof(void*)`. Resizing a block preserves the original scope.
The older C++ functions `dmMemory::AlignedMalloc` and `dmMemory::AlignedFree`
are deprecated. Use `AlignedAlloc` in both languages and check its return
value for null. Use `::AlignedFree` in C++ if you import the `dmMemory` namespace.

C extensions use `<dmsdk/dlib/memprofile.h>`. Pair each begin with
`MemoryScopeEnd` on the same thread, including on early returns.

```c
HMemoryScope previous = MemoryScopeBegin("Decoder");
void* pixels = Alloc(size);
if (pixels)
{
    DecodeImage(data, pixels);
}
MemoryScopeEnd(previous);
Free(pixels);
```

To reuse a registered scope, pass its handle to `MemoryScopeBeginHandle`.
Use `MemoryScopeRegister(parent, name)` to create a handle. Pass zero for
the parent to register a root. Each name is a single component without `/`.

### C++ memory scopes

C++ extensions can include `<dmsdk/dlib/memprofile.hpp>` or `<dmsdk/sdk.h>`.
Both `DM_MEMORY_SCOPE` and `DM_MEMORY_SCOPE_DYN` restore the previous scope
at block exit, including on early returns.

Use a slash-separated literal for a fixed owner, for example
`DM_MEMORY_SCOPE("Font/Effects")`. The call site resolves this path once and
reuses the handle regardless of the caller or thread.

A single name is relative to the caller. The profiler registers paths on first use
and caches the last parent and child at the call site. When the parent
changes, it looks up the parent handle and local name in a fixed hash table.
Reads are lock-free. A mutex serializes registration of new paths.

Put the scope in the library that owns the allocation. For a third-party
library, put the scope around the calls into that library.

```cpp
DM_MEMORY_SCOPE("Graphics");
{
    DM_MEMORY_SCOPE("Texture");
    LoadTexture();
}
```

With no active scope, `Graphics` becomes a root and allocations inside
`LoadTexture` belong to `Graphics/Texture`. If `Resource` is already active,
the same code records `Resource/Graphics/Texture`. Each block restores its
parent on exit. A thread can enter any number of roots in succession.
Workers start with their own thread-local scope.

Use `DM_MEMORY_SCOPE_DYN(name)` when the name varies. For frequent callbacks,
register once and pass the cached handle to the same macro.

```cpp
if (MemoryScopeIsEnabled())
{
    HMemoryScope root = MemoryScopeRegister(0, "Extension");
    extension->m_MemoryScope = MemoryScopeRegister(root, extension->m_Name);
}

// At dispatch
DM_MEMORY_SCOPE_DYN(extension->m_MemoryScope);
```

A handle selects an absolute path and remains valid across project reboots.

The registry copies names. Use a bounded set of names such as component
types. Runtime names take a single component without `/`. A literal path
cannot have empty components.
Paths are limited to 127 bytes and the process can register 511 paths
in addition to `Unscoped`. Requests beyond these limits fall back to `Unscoped`.

The profiler hashes each native allocation's address to select one of 64
independently locked tables. A free on another thread finds the original
owner by the same address. A moving `realloc` carries that owner to the new
address. Each table grows as needed, starting with 64 entries. LuaJIT reports
sizes directly and skips the tables. The profiler reads the shared category
counters without taking any table locks.

Scopes only label allocations. They do not change who frees them or when.
For an arena, the profiler counts its backing allocation once. A scratch arena
can be reset when all its users are done. Buffers retained by a resource after
creation must survive that reset and remain valid until the resource releases them.
