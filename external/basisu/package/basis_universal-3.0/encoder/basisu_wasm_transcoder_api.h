// File: basisu_wasm_transcoder_api.h - Transcoding API support for WASM WASI modules and Python native support.
// Containers: KTX2 (bt_ktx2_*) and .DDS (bt_dds_*, basist::dds_transcoder). (.basis files: the C++ API only.)
#pragma once
#include "basisu_wasm_api_common.h"

// High-level functions

BU_WASM_EXPORT("bt_get_version")
uint32_t bt_get_version();

// What this build of the transcoder supports (logically OR'd BT_CAP_* bits). Safe to call any time (also before bt_init()).
#define BT_CAP_KTX2				1	// KTX2 files (BASISD_SUPPORT_KTX2): bt_ktx2_open() etc.
#define BT_CAP_KTX2_ZSTD		2	// Zstd supercompressed KTX2 files (BASISD_SUPPORT_KTX2_ZSTD): UASTC Zstd, the Zstd and hybrid XUASTC LDR profiles
#define BT_CAP_SIMD				4	// the SIMD code paths are compiled in and can run here (SSE 4.1 / WASM SIMD / ARM64 NEON; bt_init() decides whether to use them)
#define BT_CAP_JOB_POOL			8	// threads: bt_set_job_pool_threads() can create a pool (same as bt_is_job_pool_supported())
#define BT_CAP_XUASTC			16	// XUASTC LDR, ASTC LDR and XUBC7 sources, and the real-time encoder (BASISD_SUPPORT_XUASTC)
#define BT_CAP_DDS				32	// .DDS files: bt_dds_open() etc. (always set: the DDS transcoder has no compile switch; which targets a DDS file
									// can be transcoded to still depends on the build, see bt_dds_is_transcode_format_supported())
BU_WASM_EXPORT("bt_get_capabilities")
uint32_t bt_get_capabilities();

// True if this build can transcode to the BT_TF_* target from at least one source format (false for a target compiled out, e.g. with
// BASISD_SUPPORT_PVRTC1=0, for RT-encode/image-only targets such as BT_TF_BC2_RGBA, or an out of range value). bt_basis_is_format_supported() answers it for one source format. The ASTC HDR 5x4-12x12 targets
// (BT_TF_ASTC_HDR_5X4_RGBA..BT_TF_ASTC_HDR_12X12_RGBA) are reachable only from the KTX2-read-only BTF_ASTC_HDR_5X4..BTF_ASTC_HDR_12X12 files: true when
// the ASTC HDR code is compiled in (BASISD_SUPPORT_UASTC_HDR).
BU_WASM_EXPORT("bt_basis_transcoder_format_is_compiled_in")
wasm_bool_t bt_basis_transcoder_format_is_compiled_in(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_enable_debug_printf")
void bt_enable_debug_printf(uint32_t flag);

// Initializes the transcoder. Call once, single threaded, before any other bt_* function.
// use_simd_if_available: nonzero = OK to use the transcoder's SIMD code paths (SSE 4.1/WASM SIMD/ARM64 NEON) if available/compiled in (BASISD_SUPPORT_SSE=1
// or BASISD_SUPPORT_NEON=1 and, on x86, the CPU supports SSE 4.1, checked at runtime); 0 = plain C++ code paths only. Output is bit-exact either way (including the XUASTC LDR weight-grid IDCT, when built with FP contraction disabled: -ffp-contract=off / /fp:precise).
// Only the first transcoder initialization in the process has any effect: bu_init() (the encoder API) already initializes the transcoder, with
// SIMD if compiled in and the CPU supports it, so a later bt_init() call can't change that.
BU_WASM_EXPORT("bt_init")
void bt_init(wasm_bool_t use_simd_if_available);

BU_WASM_EXPORT("bt_alloc")
uint64_t bt_alloc(uint64_t size);

BU_WASM_EXPORT("bt_free")
void bt_free(uint64_t ofs);

// Multithreaded transcoding and real-time encoding (opt-in): bt_set_job_pool_threads(n) creates the transcoder's global job pool with n EXTRA worker
// threads (the calling thread also works, so up to n + 1 threads), 0 = no pool (the default: everything single threaded). Calls passing
// BT_DECODE_FLAGS_ALLOW_JOB_POOL (bt_ktx2_transcode_image_level(), bt_dds_transcode_image_level()) or BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL (bt_rt_encode_image*()) may then use it; the output
// is the same either way. Which source formats / targets actually split the work is up to the transcoder (see basist::transcoder_job_pool).
// - Returns false if n > BT_MAX_JOB_POOL_EXTRA_THREADS or this build has no threads (n > 0 with bt_is_job_pool_supported() false, e.g. the
//   single threaded WASI module basisu_transcoder_module_st): caller errors, Debug builds assert. Also false (no assert, nothing changed; retry
//   later) while an opt-in call is running on any thread, and if a worker thread can't be created (no pool is set then).
// - Setting the current count again is a no-op that returns true. The pool replaces (and n = 0 clears) any job pool a native host set with
//   basist::basisu_transcoder_set_job_pool(): use one or the other. bt_get_job_pool_threads() is 0 unless this API's own pool is installed.
// - Call bt_set_job_pool_threads(0) before unloading the library or exiting, to stop and join the worker threads.
// - After fork(), a child process has no pool threads: its first bt_set_job_pool_threads() call drops the inherited pool (without joining) and
//   sets the new one. Don't fork while another thread is inside a bt_* call.
// - Never opt in from inside a task running on the pool. Concurrent opt-in calls from several threads may share it.
#define BT_MAX_JOB_POOL_EXTRA_THREADS 256

BU_WASM_EXPORT("bt_is_job_pool_supported")
wasm_bool_t bt_is_job_pool_supported();

BU_WASM_EXPORT("bt_set_job_pool_threads")
wasm_bool_t bt_set_job_pool_threads(uint32_t num_extra_threads);

// The current pool's extra worker thread count (0 = no pool).
BU_WASM_EXPORT("bt_get_job_pool_threads")
uint32_t bt_get_job_pool_threads();

// basis_tex_format helpers

BU_WASM_EXPORT("bt_basis_tex_format_is_xuastc_ldr")
wasm_bool_t bt_basis_tex_format_is_xuastc_ldr(uint32_t basis_tex_fmt_u32);

BU_WASM_EXPORT("bt_basis_tex_format_is_astc_ldr")
wasm_bool_t bt_basis_tex_format_is_astc_ldr(uint32_t basis_tex_fmt_u32);

BU_WASM_EXPORT("bt_basis_tex_format_is_xubc7")
wasm_bool_t bt_basis_tex_format_is_xubc7(uint32_t basis_tex_fmt_u32);

BU_WASM_EXPORT("bt_basis_tex_format_get_block_width")
uint32_t bt_basis_tex_format_get_block_width(uint32_t basis_tex_fmt_u32);

BU_WASM_EXPORT("bt_basis_tex_format_get_block_height")
uint32_t bt_basis_tex_format_get_block_height(uint32_t basis_tex_fmt_u32);

BU_WASM_EXPORT("bt_basis_tex_format_is_hdr")
wasm_bool_t bt_basis_tex_format_is_hdr(uint32_t basis_tex_format_u32);

BU_WASM_EXPORT("bt_basis_tex_format_is_ldr")
wasm_bool_t bt_basis_tex_format_is_ldr(uint32_t basis_tex_format_u32);

// transcoder_texture_format helpers

BU_WASM_EXPORT("bt_basis_get_bytes_per_block_or_pixel")
uint32_t bt_basis_get_bytes_per_block_or_pixel(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_transcoder_format_has_alpha")
wasm_bool_t bt_basis_transcoder_format_has_alpha(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_transcoder_format_is_hdr")
wasm_bool_t bt_basis_transcoder_format_is_hdr(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_transcoder_format_is_ldr")
wasm_bool_t bt_basis_transcoder_format_is_ldr(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_transcoder_texture_format_is_astc")
wasm_bool_t bt_basis_transcoder_texture_format_is_astc(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_transcoder_format_is_uncompressed")
wasm_bool_t bt_basis_transcoder_format_is_uncompressed(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_get_uncompressed_bytes_per_pixel")
uint32_t bt_basis_get_uncompressed_bytes_per_pixel(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_get_block_width")
uint32_t bt_basis_get_block_width(uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_basis_get_block_height")
uint32_t bt_basis_get_block_height(uint32_t transcoder_texture_format_u32);

// Note: an invalid basis_tex_format_u32 (>= cTotalFormats) returns cTFASTC_LDR_4x4_RGBA, a VALID format (Debug builds assert),
// so the result can't signal bad input: validate the argument first. (The FFI signature can't change.)
BU_WASM_EXPORT("bt_basis_get_transcoder_texture_format_from_basis_tex_format")
uint32_t bt_basis_get_transcoder_texture_format_from_basis_tex_format(uint32_t basis_tex_format_u32);

// Returns false (without asserting) for targets this source format can't produce, including targets compiled out of the transcoder
// (BASISD_SUPPORT_*=0). (Out of range enum values are a caller error: Debug builds assert.) For an open KTX2 file, prefer
// bt_ktx2_is_transcode_format_supported() before bt_ktx2_transcode_image_level() (which also checks per-file PVRTC1 PoT and Zstd rules).
BU_WASM_EXPORT("bt_basis_is_format_supported")
wasm_bool_t bt_basis_is_format_supported(uint32_t transcoder_texture_format_u32, uint32_t basis_tex_format_u32);

// basis_will_deblock(): XUASTC LDR / ASTC LDR sources, true if transcoding to this target with these decode flags applies the CPU deblocking filter, by the
// container-less low-level policy (no file, so no DeblockFilterID key: with neither deblocking flag, 10x8 and larger blocks deblock). Files follow their
// DeblockFilterID key instead (.basis and KTX2 alike; KTX2 files: bt_ktx2_will_deblock()). False for other sources, unsupported pairs and out of
// range values (Debug builds assert on out of range values).
BU_WASM_EXPORT("bt_basis_will_deblock")
wasm_bool_t bt_basis_will_deblock(uint32_t transcoder_texture_format_u32, uint32_t basis_tex_format_u32, uint32_t decode_flags);

BU_WASM_EXPORT("bt_basis_compute_transcoded_image_size_in_bytes")
uint32_t bt_basis_compute_transcoded_image_size_in_bytes(uint32_t transcoder_texture_format_u32, uint32_t orig_width, uint32_t orig_height);

// Transcoding
// Opens KTX2 file data: returns a handle, or 0 if the data isn't a valid/supported KTX2 file.
// BUFFER LIFETIME: the handle doesn't copy the file. It keeps reading data_mem_ofs (the image data, key/values) until bt_ktx2_close(), so the
// buffer must stay allocated and unchanged until then: free it (bt_free()) only after closing the handle.
BU_WASM_EXPORT("bt_ktx2_open")
uint64_t bt_ktx2_open(uint64_t data_mem_ofs, uint32_t data_len);

// Closes a handle (0 is ignored). The handle is invalid afterwards; the file data buffer can then be freed.
BU_WASM_EXPORT("bt_ktx2_close")
void bt_ktx2_close(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_width")
uint32_t bt_ktx2_get_width(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_height")
uint32_t bt_ktx2_get_height(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_levels")
uint32_t bt_ktx2_get_levels(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_faces")
uint32_t bt_ktx2_get_faces(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_layers")
uint32_t bt_ktx2_get_layers(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_basis_tex_format")
uint32_t bt_ktx2_get_basis_tex_format(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_etc1s")
wasm_bool_t bt_ktx2_is_etc1s(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_uastc_ldr_4x4")
wasm_bool_t bt_ktx2_is_uastc_ldr_4x4(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_hdr")
wasm_bool_t bt_ktx2_is_hdr(uint64_t handle);

// UASTC HDR 4x4 (BTF_UASTC_HDR_4X4) or standard ASTC HDR 4x4 (BTF_ASTC_HDR_4X4, KTX2-read-only); both have the same targets. Use
// bt_ktx2_get_basis_tex_format() to tell them apart. False for standard ASTC HDR at the other block sizes (BTF_ASTC_HDR_5X4..BTF_ASTC_HDR_12X12):
// bt_ktx2_is_hdr() is true for those, and bt_ktx2_get_block_width()/bt_ktx2_get_block_height() give the block size.
BU_WASM_EXPORT("bt_ktx2_is_hdr_4x4")
wasm_bool_t bt_ktx2_is_hdr_4x4(uint64_t handle);

// ASTC HDR 6x6 (BTF_ASTC_HDR_6X6) or UASTC HDR 6x6 intermediate (BTF_UASTC_HDR_6X6). False for BTF_ASTC_HDR_5X4..BTF_ASTC_HDR_12X12.
BU_WASM_EXPORT("bt_ktx2_is_hdr_6x6")
wasm_bool_t bt_ktx2_is_hdr_6x6(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_ldr")
wasm_bool_t bt_ktx2_is_ldr(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_astc_ldr")
wasm_bool_t bt_ktx2_is_astc_ldr(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_xuastc_ldr")
wasm_bool_t bt_ktx2_is_xuastc_ldr(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_xubc7")
wasm_bool_t bt_ktx2_is_xubc7(uint64_t handle);

// Standard BC1-5/BC7/BC6H KTX2 file (bt_ktx2_get_basis_tex_format() returns BTF_BC1..BTF_BC5, BTF_BC7 or BTF_BC6H; BC6H is HDR, so bt_ktx2_is_hdr()
// is also true for it): a KTX2-read-only format, whose targets are the same as bt_dds_* gives for the same BC data. Use bt_ktx2_is_transcode_format_supported() to check a target (PVRTC1 needs power of 2 sizes).
BU_WASM_EXPORT("bt_ktx2_is_bc")
wasm_bool_t bt_ktx2_is_bc(uint64_t handle);

// The KTX2 header's vkFormat (0 = VK_FORMAT_UNDEFINED, used by the Basis supercompressed formats; e.g. 145 = VK_FORMAT_BC7_UNORM_BLOCK).
BU_WASM_EXPORT("bt_ktx2_get_vk_format")
uint32_t bt_ktx2_get_vk_format(uint64_t handle);

// Is this BT_TF_* target supported for this file? Like bt_basis_is_format_supported(fmt, bt_ktx2_get_basis_tex_format(handle)), plus the checks
// that need the file (all LDR KTX2 formats: PVRTC1 needs power of 2 dimensions; built without Zstd: nothing in a Zstd-supercompressed file or
// full-Zstd XUASTC LDR slice). Quiet: an out of range value returns false.
BU_WASM_EXPORT("bt_ktx2_is_transcode_format_supported")
wasm_bool_t bt_ktx2_is_transcode_format_supported(uint64_t handle, uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_ktx2_get_block_width")
uint32_t bt_ktx2_get_block_width(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_block_height")
uint32_t bt_ktx2_get_block_height(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_deblocking_filter_index")
uint32_t bt_ktx2_get_deblocking_filter_index(uint64_t handle);

// ktx2_transcoder::will_deblock(): XUASTC LDR / ASTC LDR files, true if bt_ktx2_transcode_image_level() to this target with these decode flags applies the
// CPU deblocking filter (the file's DeblockFilterID decides when neither DECODE_FLAGS deblocking flag is passed), e.g. to tell a deblocked ASTC LDR 4x4
// re-encode from a plain re-encode or a passthrough. False for other formats, unsupported pairs, and out of range targets (out of range targets are caller errors: Debug builds assert).
BU_WASM_EXPORT("bt_ktx2_will_deblock")
wasm_bool_t bt_ktx2_will_deblock(uint64_t handle, uint32_t transcoder_texture_format_u32, uint32_t decode_flags);

BU_WASM_EXPORT("bt_ktx2_has_alpha")
wasm_bool_t bt_ktx2_has_alpha(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_color_model")
uint32_t bt_ktx2_get_dfd_color_model(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_color_primaries")
uint32_t bt_ktx2_get_dfd_color_primaries(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_transfer_func")
uint32_t bt_ktx2_get_dfd_transfer_func(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_srgb")
wasm_bool_t bt_ktx2_is_srgb(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_flags")
uint32_t bt_ktx2_get_dfd_flags(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_total_samples")
uint32_t bt_ktx2_get_dfd_total_samples(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_channel_id0")
uint32_t bt_ktx2_get_dfd_channel_id0(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_dfd_channel_id1")
uint32_t bt_ktx2_get_dfd_channel_id1(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_is_video")
wasm_bool_t bt_ktx2_is_video(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier")
float bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier(uint64_t handle);

// KTX2 key/value data access (by entry index, 0 to bt_ktx2_get_total_key_values()-1, in file order; valid right after bt_ktx2_open()).
// Sizes are in bytes and never include a terminator: the key name size is the UTF-8 name's length, the value size is the value's exact length in the
// file (values may be binary, and a text value may include its own 0 terminator). bt_ktx2_get_key_name()/bt_ktx2_get_key_value() copy the name/value to
// dst_mem_ofs (allocate with bt_alloc()), which must hold at least the name/value size; if dst_size is larger, a 0 byte is also written after the data.
// They return FALSE for an invalid index or a too small destination. The *_size functions return 0 for an invalid index. (These are caller
// errors: Debug builds assert.)
// Example: the encoder writes the HDR scale of HDR files as key "KTXmapRange": 8 bytes, little endian float32 scale + float32 offset. Decoded
// (sampled/transcoded) HDR texels must be multiplied by scale (then offset added) to get the original values (scale is 1.0 unless the source
// image's values were too large for ASTC HDR).
BU_WASM_EXPORT("bt_ktx2_get_total_key_values")
uint32_t bt_ktx2_get_total_key_values(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_get_key_name_size")
uint32_t bt_ktx2_get_key_name_size(uint64_t handle, uint32_t key_value_index);

BU_WASM_EXPORT("bt_ktx2_get_key_name")
wasm_bool_t bt_ktx2_get_key_name(uint64_t handle, uint32_t key_value_index, uint64_t dst_mem_ofs, uint32_t dst_size);

BU_WASM_EXPORT("bt_ktx2_get_key_value_size")
uint32_t bt_ktx2_get_key_value_size(uint64_t handle, uint32_t key_value_index);

BU_WASM_EXPORT("bt_ktx2_get_key_value")
wasm_bool_t bt_ktx2_get_key_value(uint64_t handle, uint32_t key_value_index, uint64_t dst_mem_ofs, uint32_t dst_size);

// The bt_ktx2_get_level_*() queries return 0/FALSE for an out of range level/layer/face index (a caller error: Debug builds assert).
BU_WASM_EXPORT("bt_ktx2_get_level_orig_width")
uint32_t bt_ktx2_get_level_orig_width(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_orig_height")
uint32_t bt_ktx2_get_level_orig_height(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_actual_width")
uint32_t bt_ktx2_get_level_actual_width(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_actual_height")
uint32_t bt_ktx2_get_level_actual_height(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_num_blocks_x")
uint32_t bt_ktx2_get_level_num_blocks_x(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_num_blocks_y")
uint32_t bt_ktx2_get_level_num_blocks_y(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_total_blocks")
uint32_t bt_ktx2_get_level_total_blocks(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_alpha_flag")
wasm_bool_t bt_ktx2_get_level_alpha_flag(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_ktx2_get_level_iframe_flag")
wasm_bool_t bt_ktx2_get_level_iframe_flag(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

// The number of stripes of one image (mipmap level, array layer, cubemap face), see ktx2_transcoder::get_image_level_num_stripes(): 1 for an
// image that isn't split into stripes, else 2-16. Only XUASTC LDR (every profile) and XUBC7 images can be striped: every other format always
// returns 1. A count > 1 means bt_ktx2_transcode_image_level() can decode the image's stripes in parallel with BT_DECODE_FLAGS_ALLOW_JOB_POOL and a
// job pool (bt_set_job_pool_threads()); it doesn't guarantee the image's block data is valid.
// XUASTC LDR and XUBC7 files need a successful bt_ktx2_start_transcoding() first.
// Returns 0 on:
// - a null/invalid handle or an out of range level/layer/face index (a caller error: Debug builds assert, like the other bt_ktx2_get_level_*()),
// - an XUASTC LDR or XUBC7 file before bt_ktx2_start_transcoding() succeeded (a caller error: Debug builds assert),
// - stripe data that can't be read (corrupt file data, an obsolete or invalid stripe container): a data error, no assert.
BU_WASM_EXPORT("bt_ktx2_get_level_num_stripes")
uint32_t bt_ktx2_get_level_num_stripes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

// Output buffer size for transcoding this level to the BT_TF_* format with a tight layout (output row pitch and rows 0): the bytes to bt_alloc(),
// and the same size in the unit bt_ktx2_transcode_image_level() takes (output_blocks_buf_size_in_blocks_or_pixels: blocks for block formats,
// pixels for uncompressed ones). 0 on an invalid handle, level/layer/face index or format (Debug builds assert), or a size that doesn't fit in
// 32 bits. Doesn't check that the file can be transcoded to this format: bt_ktx2_transcode_image_level() reports that.
BU_WASM_EXPORT("bt_ktx2_get_level_transcoded_size_in_bytes")
uint32_t bt_ktx2_get_level_transcoded_size_in_bytes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels")
uint32_t bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_ktx2_start_transcoding")
wasm_bool_t bt_ktx2_start_transcoding(uint64_t handle);

// *** WARNING: TRANSCODING THE SAME KTX2 HANDLE FROM SEVERAL THREADS AT ONCE NEEDS ONE TRANSCODE STATE PER THREAD. ***
// bt_ktx2_transcode_image_level()'s state_handle = 0 uses the KTX2 handle's single built-in default state. Two threads transcoding the same
// handle at the same time with state_handle = 0 share that one state: that's a DATA RACE (undefined behavior: corrupted output, crashes).
// For concurrent transcodes of the same handle, give each thread its own state (bt_ktx2_create_transcode_state()), and call
// bt_ktx2_start_transcoding() on the handle once, before the threads start. Different KTX2 handles have separate default states, so
// state_handle = 0 is fine when each thread uses its own handle. This is unrelated to the job pool (bt_set_job_pool_threads()), which
// concurrent opt-in calls may share.
BU_WASM_EXPORT("bt_ktx2_create_transcode_state")
uint64_t bt_ktx2_create_transcode_state();

BU_WASM_EXPORT("bt_ktx2_destroy_transcode_state")
void bt_ktx2_destroy_transcode_state(uint64_t handle);

// A state holds data of the file it was last used with: clear it before using it with another KTX2 file (0 is ignored).
BU_WASM_EXPORT("bt_ktx2_clear_transcode_state")
void bt_ktx2_clear_transcode_state(uint64_t handle);

BU_WASM_EXPORT("bt_ktx2_transcode_image_level")
wasm_bool_t bt_ktx2_transcode_image_level(
	uint64_t ktx2_handle, // handle to KTX2 file, see bt_ktx2_open()
	uint32_t level_index, uint32_t layer_index, uint32_t face_index, // KTX2 level/layer/face to transcode
	uint64_t output_block_mem_ofs, // allocate using bt_alloc()
	uint32_t output_blocks_buf_size_in_blocks_or_pixels,
	uint32_t transcoder_texture_format_u32, // target format, BT_TF_ETC1_RGB etc.
	uint32_t decode_flags, // BT_DECODE_FLAGS_*, OR'd
	uint32_t output_row_pitch_in_blocks_or_pixels, // can be 0
	uint32_t output_rows_in_pixels, // can be 0
	int channel0, int channel1, // Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
	uint64_t state_handle); // thread local state: can be 0, or bt_ktx2_create_transcode_state(). WARNING: 0 is NOT safe when other threads transcode the same ktx2_handle at the same time (see above)

// ---- .DDS files (basist::dds_transcoder, see transcoder/basisu_transcoder.h and transcoder/basisu_dds_transcoder.inl)
// Sources: BC1 (DXT1), BC2 (DXT2/3), BC3 (DXT4/5), BC4 (ATI1/BC4U), BC5 (ATI2/BC5U), BC7, BC6H (unsigned, UF16 only), and uncompressed 8/16/24/32-bit
// RGB(A), luminance and alpha layouts; DX9 and DX10 headers; mipmaps, cubemaps (DX9: all 6 faces), DX10 arrays and cube arrays. Not supported: 1D and
// volume textures, signed (SNORM/SF16) and float formats. A DDS file's slices are stored layer, then face, then mip level.
// Targets: an LDR source (everything but BC6H) can be transcoded to BC1, BC3, BC4, BC5, BC7, ETC1, ETC2 RGB/RGBA, EAC R11/RG11, ASTC LDR 4x4, PVRTC1
// RGB/RGBA (power of 2 dimensions only), RGBA32, RGB565, BGR565 and RGBA4444; a BC6H source to BC6H, ASTC HDR 4x4, RGB_HALF, RGBA_HALF (alpha 1.0) and RGB_9E5. LDR and HDR
// don't mix. A BC1/BC3/BC4/BC5/BC7/BC6H file transcoded to its own format (bt_dds_get_format()), and A8B8G8R8 (R,G,B,A in memory) to BT_TF_RGBA32,
// is a copy of the stored bytes (passthrough); everything else (BC2 and the other uncompressed layouts too, even to bt_dds_get_format()) is decoded
// and re-encoded with the transcoder's real-time encoders (which needs BASISD_SUPPORT_XUASTC for LDR sources and
// BASISD_SUPPORT_UASTC_HDR for HDR ones, plus BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC for ASTC HDR 4x4).
// Threads: a DDS handle has no transcode state, but don't use one handle from several threads at once (not thread-safe per handle); separate handles
// are independent. BC6H -> ASTC HDR 4x4 supports opt-in banded multithreading on large levels via BT_DECODE_FLAGS_ALLOW_JOB_POOL; other DDS transcodes stay single threaded.

// bt_dds_get_dds_format(): the exact physical format in the file (basist::dds_format).
#define BT_DDS_FORMAT_INVALID		0
#define BT_DDS_FORMAT_BC1			1	// DXT1
#define BT_DDS_FORMAT_BC2			2	// DXT2 / DXT3
#define BT_DDS_FORMAT_BC3			3	// DXT4 / DXT5
#define BT_DDS_FORMAT_BC4			4	// ATI1 / BC4U / BC4_UNORM
#define BT_DDS_FORMAT_BC5			5	// ATI2 / BC5U / BC5_UNORM
#define BT_DDS_FORMAT_BC7			6
#define BT_DDS_FORMAT_R5G6B5		7
#define BT_DDS_FORMAT_A1R5G5B5		8
#define BT_DDS_FORMAT_X1R5G5B5		9
#define BT_DDS_FORMAT_A4R4G4B4		10
#define BT_DDS_FORMAT_X4R4G4B4		11
#define BT_DDS_FORMAT_R8G8B8		12	// D3DFMT_R8G8B8: B,G,R in memory
#define BT_DDS_FORMAT_B8G8R8		13	// R,G,B in memory
#define BT_DDS_FORMAT_A8R8G8B8		14	// B,G,R,A in memory
#define BT_DDS_FORMAT_X8R8G8B8		15	// B,G,R,X in memory (opaque)
#define BT_DDS_FORMAT_A8B8G8R8		16	// R,G,B,A in memory
#define BT_DDS_FORMAT_X8B8G8R8		17	// R,G,B,X in memory (opaque)
#define BT_DDS_FORMAT_R8			18	// decodes to (R,0,0,255)
#define BT_DDS_FORMAT_R8G8			19	// decodes to (R,G,0,255)
#define BT_DDS_FORMAT_A8			20	// decodes to (0,0,0,A)
#define BT_DDS_FORMAT_L8			21	// decodes to (L,L,L,255)
#define BT_DDS_FORMAT_A8L8			22	// decodes to (L,L,L,A)
#define BT_DDS_FORMAT_BC6H			23	// BC6H_UF16 (HDR)
#define BT_DDS_FORMAT_TOTAL			24

// Opens .DDS file data: returns a handle, or 0 if the data isn't a valid/supported DDS file (never asserts: bad file data isn't a caller error).
// BUFFER LIFETIME: like bt_ktx2_open(), the handle doesn't copy the file: keep the buffer allocated and unchanged until bt_dds_close().
BU_WASM_EXPORT("bt_dds_open")
uint64_t bt_dds_open(uint64_t data_mem_ofs, uint32_t data_len);

// Closes a handle (0 is ignored; any other invalid handle is a caller error: Debug builds assert). The file data buffer can then be freed.
BU_WASM_EXPORT("bt_dds_close")
void bt_dds_close(uint64_t handle);

// Queries. A null or invalid handle is a caller error (Debug builds assert) and returns 0/FALSE.
BU_WASM_EXPORT("bt_dds_get_width")
uint32_t bt_dds_get_width(uint64_t handle);

BU_WASM_EXPORT("bt_dds_get_height")
uint32_t bt_dds_get_height(uint64_t handle);

// Mipmap levels (>= 1).
BU_WASM_EXPORT("bt_dds_get_levels")
uint32_t bt_dds_get_levels(uint64_t handle);

// Array layers: 0 = not an array (the KTX2 convention), so the layer indices are 0 to max(layers, 1) - 1. A DX10 cubemap with arraySize 1 has 0
// layers and 6 faces; a cube array of N cubes has N layers.
BU_WASM_EXPORT("bt_dds_get_layers")
uint32_t bt_dds_get_layers(uint64_t handle);

// 6 for cubemaps, else 1.
BU_WASM_EXPORT("bt_dds_get_faces")
uint32_t bt_dds_get_faces(uint64_t handle);

// The closest BT_TF_* value to the stored format: BC1/BC3/BC4/BC5/BC7/BC6H (a passthrough copy), BT_TF_BC3_RGBA for BC2 (a hint only: BC2 isn't
// byte compatible with BC3, so it's always re-encoded), BT_TF_RGB565 (6-bit green) or BT_TF_RGBA4444 for the 16-bit layouts, and BT_TF_RGBA32 for the
// other uncompressed layouts. Of the uncompressed layouts only A8B8G8R8 (R,G,B,A in memory) is copied; the others are converted.
// Returns 0 for an invalid handle (a caller error); note 0 is also BT_TF_ETC1_RGB, so check the handle, not this value.
BU_WASM_EXPORT("bt_dds_get_format")
uint32_t bt_dds_get_format(uint64_t handle);

// The exact stored format, a BT_DDS_FORMAT_* value.
BU_WASM_EXPORT("bt_dds_get_dds_format")
uint32_t bt_dds_get_dds_format(uint64_t handle);

// Format-level alpha (the texels aren't scanned): true for BC1 (it can carry 1-bit punchthrough alpha), BC2, BC3, BC7 and uncompressed layouts with an
// alpha mask; false for BC4, BC5, BC6H and the opaque layouts.
BU_WASM_EXPORT("bt_dds_has_alpha")
wasm_bool_t bt_dds_has_alpha(uint64_t handle);

// A best-effort hint (it never changes the decoded values): false for DX10 _UNORM formats that have an _SRGB variant (BC1/BC2/BC3/BC7, R8G8B8A8,
// B8G8R8A8, B8G8R8X8), BC4, BC5, BC6H, R8, R8G8 and A8; true for the _SRGB variants, the DX10 16-bit color formats (no _SRGB variant) and the other
// DX9 formats (DX9 carries no colorspace; true is the common albedo case).
BU_WASM_EXPORT("bt_dds_is_srgb")
wasm_bool_t bt_dds_is_srgb(uint64_t handle);

// True for a BC6H (HDR) source.
BU_WASM_EXPORT("bt_dds_is_hdr")
wasm_bool_t bt_dds_is_hdr(uint64_t handle);

// True if this file can be transcoded to the BT_TF_* target in this build (transcoder_texture_format value 7, cTFBC7_ALT, which has no BT_TF_ name, is treated as BT_TF_BC7_RGBA). A quiet query: never asserts, and an
// out of range value or a null/invalid handle returns false. PVRTC1 needs power of 2 dimensions (of level 0).
BU_WASM_EXPORT("bt_dds_is_transcode_format_supported")
wasm_bool_t bt_dds_is_transcode_format_supported(uint64_t handle, uint32_t transcoder_texture_format_u32);

// A level's original (unpadded) dimensions in texels. 0 for an out of range level/layer/face index (a caller error: Debug builds assert). For block
// targets, the level is ceil(width / 4) x ceil(height / 4) blocks.
BU_WASM_EXPORT("bt_dds_get_level_orig_width")
uint32_t bt_dds_get_level_orig_width(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

BU_WASM_EXPORT("bt_dds_get_level_orig_height")
uint32_t bt_dds_get_level_orig_height(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index);

// The tight output size for transcoding this level to the BT_TF_* target, in bytes and in the unit bt_dds_transcode_image_level() takes (blocks or pixels),
// like bt_ktx2_get_level_transcoded_size_in_bytes() (PVRTC1: levels smaller than 8x8 texels count the GL-sized 2x2 block minimum). 0 on an invalid handle,
// index or format value (Debug builds assert) or a size that doesn't fit in 32 bits. Doesn't check the target is supported for this file.
BU_WASM_EXPORT("bt_dds_get_level_transcoded_size_in_bytes")
uint32_t bt_dds_get_level_transcoded_size_in_bytes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32);

BU_WASM_EXPORT("bt_dds_get_level_transcoded_size_in_blocks_or_pixels")
uint32_t bt_dds_get_level_transcoded_size_in_blocks_or_pixels(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32);

// Transcodes one image (level, layer, face) to the BT_TF_* target. Returns false on a caller error (Debug builds assert; nothing is written), checked in this
// order: a null/invalid handle or a null output, an out of range target, PVRTC1 for a file whose level 0 isn't a power of 2 (a quiet false, no assert), a
// target bt_dds_is_transcode_format_supported() rejects, an out of range level/layer/face, channel0/channel1 > 3 (BC4, BC5, EAC R11/RG11; -1 = auto (the default):
// BC4/R11 R; BC5/RG11 R,G), and the output layout:
// - Uncompressed targets (RGBA32, RGB565, BGR565, RGBA4444, RGB_HALF, RGBA_HALF, RGB_9E5 (one uint32 per pixel)): row pitch (pixels, 0 = the level's width)
//   and rows (0 = its height), each at most 0x7FFFFFFF; the buffer must hold pitch * rows pixels. Unlike bt_ktx2_transcode_image_level(), a
//   pitch/rows SMALLER than the image is allowed: the output is clipped to the top-left pitch x rows texels.
// - PVRTC1: the row pitch must be 0 or ceil(width / 4); the buffer must hold ceil(width / 4) * ceil(height / 4) blocks (the tight size,
//   bt_dds_get_level_transcoded_size_in_blocks_or_pixels(), also fits the 2x2 block minimum of levels below 8x8 texels, which is then filled too).
// - Other block targets: row pitch in blocks (0 = ceil(width / 4), else at least that); the buffer must hold pitch * ceil(height / 4) blocks (a full last
//   row: a passthrough copy needs it). output_rows_in_pixels is ignored.
// - The output's size in bytes must fit in 32 bits.
// A false return for a valid call (no assert) means the file's data couldn't be transcoded.
// decode_flags: BT_DECODE_FLAGS_HIGH_QUALITY, BT_DECODE_FLAGS_NO_FULL_ETC2_ENCODER, BT_DECODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA and
// BT_DECODE_FLAGS_TRANSCODE_ALPHA_DATA_TO_OPAQUE_FORMATS (ETC1, ETC2 RGB and PVRTC1 from a source with alpha: encode the alpha channel) apply to the LDR
// re-encodes; for BC6H -> ASTC HDR 4x4, BT_DECODE_FLAGS_HIGH_QUALITY (slower/higher quality) and BT_DECODE_FLAGS_ALLOW_JOB_POOL (opt-in banded
// multithreading on large levels) apply; a passthrough and the other BC6H targets ignore them; other bits are ignored.
BU_WASM_EXPORT("bt_dds_transcode_image_level")
wasm_bool_t bt_dds_transcode_image_level(
	uint64_t dds_handle, // see bt_dds_open()
	uint32_t level_index, uint32_t layer_index, uint32_t face_index,
	uint64_t output_block_mem_ofs, // allocate using bt_alloc()
	uint32_t output_blocks_buf_size_in_blocks_or_pixels,
	uint32_t transcoder_texture_format_u32, // target format, BT_TF_*
	uint32_t decode_flags, // BT_DECODE_FLAGS_*, OR'd
	uint32_t output_row_pitch_in_blocks_or_pixels, // can be 0
	uint32_t output_rows_in_pixels, // can be 0
	int channel0, int channel1); // Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G.


// Real-time raster LDR -> GPU 4x4 block encoding (basist::basisu_rt_encode_image(), see transcoder/basisu_transcoder.h for the pipeline, channels and layout).
// True if bt_rt_encode_image() supports this BT_TF_* target in this build (BT_TF_BC1_RGB, BT_TF_BC2_RGBA, BT_TF_BC3_RGBA, BT_TF_BC4_R, BT_TF_BC5_RG, BT_TF_BC7_RGBA, BT_TF_ETC1_RGB,
// BT_TF_ETC2_RGB, BT_TF_ETC2_RGBA, BT_TF_ASTC_LDR_4X4_RGBA, BT_TF_ETC2_EAC_R11, BT_TF_ETC2_EAC_RG11). A quiet query (out of range values return false).
BU_WASM_EXPORT("bt_rt_encode_is_format_supported")
wasm_bool_t bt_rt_encode_is_format_supported(uint32_t transcoder_texture_format_u32);

// Encodes a width x height image of num_comps (1-4) bytes per texel (rows src_row_pitch_in_bytes apart, 0 = tight) at src_mem_ofs to the BT_TF_*
// target, into dst_buf_size_in_blocks blocks at dst_mem_ofs (rows dst_row_pitch_in_blocks blocks apart, 0 = tight; the tight size in blocks is
// bt_basis_compute_transcoded_image_size_in_bytes() / bt_basis_get_bytes_per_block_or_pixel()). Call bt_init() first.
// rt_flags: BT_RT_ENCODE_FLAGS_*. swizzle: see BT_RT_ENCODE_SWIZZLE_DEFAULT (0xFFFFFFFF, per-byte 0xFF) and BT_RT_ENCODE_SWIZZLE_IDENTITY
// (0 is R,R,R,R, not the identity). With the default swizzle, 2-component (gray, alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle entry
// you set, even to its identity value, makes the swizzle explicit: unset entries then mean their own channel (0,1,2,3).
// bc7f_flags / astc_bc7f_flags: the bc7f flags for BC7 / ASTC LDR 4x4 (rt_encode_params::m_bc7f_flags / m_astc_bc7f_flags, see BT_RT_ENCODE_BC7F_*),
// 0 = the default (BC7: BT_RT_ENCODE_BC7F_DEFAULT, or with BT_RT_ENCODE_FLAGS_HIGH_QUALITY BT_RT_ENCODE_BC7F_DEFAULT_PARTIALLY_ANALYTICAL; ASTC: always
// BT_RT_ENCODE_BC7F_DEFAULT). Returns false on a caller error (Debug builds assert; nothing is written): a 0 offset or one that doesn't fit a pointer,
// an invalid or unsupported BT_TF_* value, unknown rt_flags bits, a swizzle byte > 3 and not 0xFF or invalid bc7f flags (checked here), and basisu_rt_encode_image()'s
// other checks (sizes, pitches, the buffer size, bt_init() not called).
BU_WASM_EXPORT("bt_rt_encode_image")
wasm_bool_t bt_rt_encode_image(
	uint64_t src_mem_ofs, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
	uint64_t dst_mem_ofs, uint32_t dst_buf_size_in_blocks,
	uint32_t transcoder_texture_format_u32,
	uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags,
	uint32_t dst_row_pitch_in_blocks);

// "Two ETC1s" (basist::basisu_rt_encode_image_etc1_rgb_a()): two BT_TF_ETC1_RGB textures, R,G,B at dst_rgb_mem_ofs and A (as gray) at dst_alpha_mem_ofs,
// same rules as bt_rt_encode_image() (the planes must not overlap).
BU_WASM_EXPORT("bt_rt_encode_image_etc1_rgb_a")
wasm_bool_t bt_rt_encode_image_etc1_rgb_a(
	uint64_t src_mem_ofs, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
	uint64_t dst_rgb_mem_ofs, uint32_t dst_rgb_buf_size_in_blocks,
	uint64_t dst_alpha_mem_ofs, uint32_t dst_alpha_buf_size_in_blocks,
	uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags,
	uint32_t dst_row_pitch_in_blocks);
