# IBL compiler

`iblc` is the native tooling module for baking image-based lighting data. It is
separate from the graphics API and the runtime engine. The native core will use
`dmGraphics`; a JNI facade and a standalone verification tool share that core.

The current scaffold only exposes the Defold build version. GPU context creation,
HDR input, IBL filtering, readback, and texture output will follow in later steps.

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
  -DDEFOLD_SELECTED_ENGINE_LIBS=iblc \
  -DDEFOLD_SKIP_BOB_LIGHT=ON \
  -DBUILD_TESTS=ON
cmake --build tmp/iblc-build --target iblc iblc_shared iblc_jar iblc_standalone
cmake --build tmp/iblc-build --target run_test_iblc
```

The smoke test runs the native tool and calls the native version function through
the packaged JAR. It tests both an explicit library path and normal JVM library
lookup. JNI sources are compiled without sanitizers, like the other compiler tools.

`iblc_standalone --help` describes the available options; `--version` calls the
native core. Other arguments return a failure until baking is implemented.

Java callers can set `-Diblc.library=<absolute-shared-library-path>` or add the
library directory to `-Djava.library.path=<directory>`, then call
`IblcJni.GetVersion()`. Loading errors propagate to the caller.
