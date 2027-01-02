# Basis Universal 3.0

Defold vendors the unmodified sources at
[`b63954fcf451`](https://github.com/BinomialLLC/basis_universal/tree/b63954fcf451dfb0222771cbba2e3865ccf1c176).
The copy in `package/basis_universal-3.0` contains `encoder`, `transcoder`,
`zstd`, `3rdparty/wuffs`, `LICENSES`, `LICENSE`, `NOTICE` and the upstream
`CMakeLists.txt` for reference. Defold's [CMake build](CMakeLists.txt)
applies the [null packer](defold-xuastc-pack-none.patch) and
[optional UASTC decoder](defold-optional-uastc.patch) patches to a build
copy and compiles the libraries. [The import helper](../../scripts/cmake/functions_basisu.cmake)
sets the same codec flags for each library and its consumers.

## Choosing a runtime

Select **Basis Transcoder** in the App Manifest assigned in `game.project`.
The selection controls both the compressor available in texture profiles
and the decoder linked into the game. With no manifest, UASTC is the default.

![Basis Transcoder set to XUASTC in the App Manifest](app-manifest.png)
![Available Basis Transcoder choices](basis-transcoder-options.png)

| Selection | Runtime library | Basis texture profiles |
| --- | --- | --- |
| UASTC, default | `basis_transcoder` | UASTC LDR 4×4, saved as `BasisU` |
| XUASTC | `basis_transcoder_xuastc` | XUASTC LDR at all 14 2D ASTC footprints |
| None | `graphics_transcoder_null` | No Basis Universal textures |

The two decoders are exclusive. Switching the manifest leaves saved profiles
intact and flags incompatible compressors. Bob checks the active platforms
when texture compression is enabled. Direct ASTC (astcenc) and uncompressed
textures remain available with every selection. Both Basis runtimes can
also read preserved ETC1S from KTX2. Preserved UASTC requires UASTC.

**Rebuild affected textures** with the matching Bob when switching decoders,
including live-update data. The XUASTC null packer uses a
Defold-specific payload. Stock 3.0 arithmetic, hybrid and Zstandard textures
and the experimental 2.50 Store textures are incompatible with this decoder.
The reverse also applies. Stock BasisU cannot read the null packer's output.

Both libraries use BasisU 3.0's required KTX2 support. The XUASTC build
retains shared tables and block helpers while omitting both UASTC decoders.
Neither runtime links Zstandard.
The desktop `basis_encoder` library serves Bob, texconvert and the editor.
BasisU 3.0 requires Zstandard in this offline library for other operations
such as KTX2 imports.

## XUASTC texture profiles

Choose the ASTC block size with the texture format. Choose the encoder
settings with a named preset. For example, a platform can use a single format
for an 8×8 texture with the fastest search.

```protobuf
formats {
    format: TEXTURE_FORMAT_RGBA_ASTC_8X8
    compressor: "XUASTC"
    compressor_preset: "XUASTC_EFFORT_0"
}
```

Defold tries the matching ASTC footprint first, then BC7 RGBA, ETC2 RGBA and
RGBA8. These are runtime choices for the same texture. Bob leaves ASTC encoder selection on automatic.

The built-in presets `XUASTC_EFFORT_0` through `XUASTC_EFFORT_10` use quality
75. The default is effort 3. A custom `TextureCompressorPreset` registered
for `XUASTC` can set two integer options.

| Option | Range | Meaning |
| --- | --- | --- |
| `xuastc_effort` | 0–10 | Required search effort. Lower values favor encoding speed. |
| `xuastc_quality` | 0–100 | Optional DCT quality, default 75. BasisU treats 0 as 1 and disables DCT at 100. |

The profile stores the preset name. The editor and Bob must both have the
preset registered. Additional BasisU settings need an explicit mapping in
the compressor and the native encoder.

## XUASTC null packer

The patches carry the encoder and transcoder changes from
[Basis Universal PR #496](https://github.com/BinomialLLC/basis_universal/pull/496)
at [`c3697275`](https://github.com/JCash/basis_universal/commit/c3697275b887121ae47fef48d36b8abc7a688754).
The encoder uses the same block fitting and weight transforms as the full
Zstandard profile. It writes the primary bitstream and 19 side streams
verbatim in one unstriped payload per mip, down to 1×1. The decoder reads
the sections in place. Defold's normal archive compression can then apply
LZ4 to the complete `.texturec`.

The API uses `cCustom = 3` and `cTotal = 4`. The first byte of a null-packed mip
is **7**. BasisU 3.0 uses bytes 3–5 for striped data and the earlier Defold
packed-weight experiment used byte 6. The block footprint and GPU formats
are unchanged.

For a separate BasisU build, apply the patches in the order shown in
[CMakeLists.txt](CMakeLists.txt). Enable the reference packer with
`-DBASISU_XUASTC_PACK_NONE=ON` (off by default). Choose it on the encoder
with `params.m_xuastc_pack = basisu::astc_ldr::pack_uncompressed_mip`.
Set `-DBASISU_XUASTC_PACK_ARITHMETIC=OFF` to omit arithmetic and hybrid coding.

For a standalone XUASTC runtime like Defold's, omit `zstddeclib.c` and set
`BASISD_SUPPORT_XUASTC_PACK_NONE=1`, `BASISD_SUPPORT_XUASTC_ARITH=0`,
`BASISD_SUPPORT_KTX2_ZSTD=0` and `BASISD_SUPPORT_UASTC=0`.
[Importing KTX2](../../engine/texc/README_KTX2.md) describes the build-time
handling of Zstandard-compressed files.

## Building locally

With the platform SDK set up, run these commands from the Defold root.
Omit `--enable-feature=xuastc` for the default engine.

```sh
./scripts/build.py --platform=arm64-macos install_ext
./scripts/build.py --platform=arm64-macos build_engine -- --enable-feature=xuastc
./scripts/build.py --platform=wasm-web install_ext
./scripts/build.py --platform=wasm-web build_engine -- --enable-feature=xuastc
```

Rebuild Bob and the editor's native texture library together with the
external libraries. The CMake targets `run_test_texc` (desktop) and
`run_test_transcoder` exercise encoding and runtime decoding. Bob's
`TextureGeneratorTest` covers preset resolution and encoding.
