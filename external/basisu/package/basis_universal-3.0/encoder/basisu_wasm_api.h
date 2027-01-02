// File: basisu_wasm_api.h
#pragma once
#include "basisu_wasm_api_common.h"

BU_WASM_EXPORT("bu_get_version")
uint32_t bu_get_version();

BU_WASM_EXPORT("bu_enable_debug_printf")
void bu_enable_debug_printf(uint32_t flag);

BU_WASM_EXPORT("bu_init")
void     bu_init();

// Capability queries (these don't need bu_init()):
// Returns the flags_and_quality bits this library accepts: all of the low 32 bits (quality/effort level and BU_COMP_FLAGS_*; bit 17 is retired and
// ignored) plus the known bits >= 32 (BU_COMP_FLAGS_XUASTC_LDR_NO_MODEL_PRIMING/NO_STRIPES, the LRDO level field, BU_COMP_FLAGS_NORMAL_MAP, BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA). bu_compress_texture() fails if
// any other bit is set, so e.g. (bu_get_known_flags() & ((uint64_t)BU_COMP_FLAGS_LRDO_LEVEL_MASK << BU_COMP_FLAGS_LRDO_LEVEL_SHIFT)) tells whether
// this library understands the LRDO level field.
BU_WASM_EXPORT("bu_get_known_flags")
uint64_t bu_get_known_flags();

// Returns TRUE if the LRDO level (bu_comp_flags_lrdo_level()) has an effect when compressing to basis_tex_format (BTF_*) with this library: XUBC7 always,
// XUASTC LDR 4x4-12x12 and plain ASTC LDR 4x4-12x12 (its LZ-RDO stage: smaller Zstd-compressed output) only if XUASTC LDR LRDO was compiled in
// (BASISU_SUPPORT_XUASTC_LDR_LRDO=1; otherwise a nonzero level is ignored with a warning), FALSE for every other format (which ignore it) and for an invalid format value.
BU_WASM_EXPORT("bu_is_lrdo_supported")
wasm_bool_t bu_is_lrdo_supported(uint32_t basis_tex_format);

BU_WASM_EXPORT("bu_alloc")
uint64_t bu_alloc(uint64_t size);

BU_WASM_EXPORT("bu_free")
void     bu_free(uint64_t ofs);

BU_WASM_EXPORT("bu_new_comp_params")
uint64_t bu_new_comp_params();

BU_WASM_EXPORT("bu_delete_comp_params")
wasm_bool_t bu_delete_comp_params(uint64_t params_ofs);

// The compressed output of the last successful bu_compress_texture() call on these params (size 0 / ofs 0 if there's none).
// BUFFER LIFETIME: the data belongs to the params. The offset is only valid until the next bu_compress_texture(), bu_comp_params_clear() or
// bu_delete_comp_params() call on these params (each frees or replaces it): copy the data out (or write it to a file) before any of those.
BU_WASM_EXPORT("bu_comp_params_get_comp_data_size")
uint64_t bu_comp_params_get_comp_data_size(uint64_t params_ofs);

BU_WASM_EXPORT("bu_comp_params_get_comp_data_ofs")
uint64_t bu_comp_params_get_comp_data_ofs(uint64_t params_ofs);

BU_WASM_EXPORT("bu_comp_params_clear")
wasm_bool_t bu_comp_params_clear(uint64_t params_ofs);

BU_WASM_EXPORT("bu_comp_params_set_image_rgba32")
wasm_bool_t bu_comp_params_set_image_rgba32(
    uint64_t params_ofs,
    uint32_t image_index,
    uint64_t img_data_ofs,
    uint32_t width, uint32_t height,
    uint32_t pitch_in_bytes);

BU_WASM_EXPORT("bu_comp_params_set_image_float_rgba")
wasm_bool_t bu_comp_params_set_image_float_rgba(
    uint64_t params_ofs,
    uint32_t image_index,
    uint64_t img_data_ofs,
    uint32_t width, uint32_t height,
    uint32_t pitch_in_bytes);

// User-supplied mipmap levels for any texture type: sets level level_index (1+; level 0 is the image set with bu_comp_params_set_image_rgba32()
// / _float_rgba()) of source image image_index (2D: 0; arrays: the layer; cubemaps: the face, 6 per cubemap; video: the frame). Every source
// image must then get the same number of levels, each exactly max(1, width >> level) x max(1, height >> level) of its level 0, with no gaps,
// ending at 1x1 at the latest, and of the same kind (8-bit or float) as the level 0 images; bu_compress_texture() fails otherwise. Mipmap
// generation is off when any level is supplied; BU_COMP_FLAGS_Y_FLIP and BU_OPT_SWIZZLE apply to these levels too. For 2D textures the older way still works too (bu_comp_params_set_image_*() with image_index = the level), but not combined
// with this. Returns false for an invalid params_ofs, image, size, index (level_index 0 or > 15) or pitch.
BU_WASM_EXPORT("bu_comp_params_set_image_level_rgba32")
wasm_bool_t bu_comp_params_set_image_level_rgba32(
    uint64_t params_ofs,
    uint32_t image_index, uint32_t level_index,
    uint64_t img_data_ofs,
    uint32_t width, uint32_t height,
    uint32_t pitch_in_bytes);

BU_WASM_EXPORT("bu_comp_params_set_image_level_float_rgba")
wasm_bool_t bu_comp_params_set_image_level_float_rgba(
    uint64_t params_ofs,
    uint32_t image_index, uint32_t level_index,
    uint64_t img_data_ofs,
    uint32_t width, uint32_t height,
    uint32_t pitch_in_bytes);

// flags_and_quality: BU_COMP_FLAGS_* (64 bits: bits 32-33 are BU_COMP_FLAGS_XUASTC_LDR_NO_MODEL_PRIMING/NO_STRIPES, 34-40 are the LRDO level
// (bu_comp_flags_lrdo_level()), 41 is BU_COMP_FLAGS_NORMAL_MAP, 42 is BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA, 43-63 are reserved and fail)
BU_WASM_EXPORT("bu_compress_texture")
wasm_bool_t bu_compress_texture(
    uint64_t params_ofs,
    uint32_t desired_basis_tex_format,
    int quality_level, int effort_level,
    uint64_t flags_and_quality,
    float low_level_uastc_rdo_or_dct_quality);

// Returns why the last bu_compress_texture() call on these params failed: a BU_COMP_ERROR_* code (BU_COMP_ERROR_SUCCESS if it succeeded, or if
// bu_compress_texture() hasn't been called yet; bu_comp_params_clear() resets it). An invalid params_ofs returns BU_COMP_ERROR_FAILED_INVALID_PARAMETERS.
BU_WASM_EXPORT("bu_comp_params_get_error")
uint32_t bu_comp_params_get_error(uint64_t params_ofs);

// Copies a readable description of a BU_COMP_ERROR_* code (its name, then a short explanation) to dst_mem_ofs. The result is always 0-terminated,
// truncated to dst_size - 1 characters if needed; dst_size 0 writes nothing (use it to get the length). Returns the full length without the
// terminator, so a return value >= dst_size means it was truncated. An unknown code gets "unknown error" (not a caller error). A 0 dst_mem_ofs
// with a nonzero dst_size is a caller error (Debug builds assert; nothing is written).
BU_WASM_EXPORT("bu_get_error_string")
uint32_t bu_get_error_string(uint32_t error_code, uint64_t dst_mem_ofs, uint32_t dst_size);

// Returns one quality statistic (stat_id: BU_STAT_*) of the last successful bu_compress_texture() call on these params (computed unless turned off
// with bu_comp_params_set_option_u32(params_ofs, BU_OPT_COMPUTE_STATS, 0)). Returns 0.0 if stats aren't available (BU_STAT_VALID is 0.0: no successful compression yet, it failed,
// or stats were off), for an invalid stat_id, or an invalid params_ofs.
BU_WASM_EXPORT("bu_comp_params_get_stat")
float bu_comp_params_get_stat(uint64_t params_ofs, uint32_t stat_id);

// Sets a compression option (BU_OPT_*, see basisu_wasm_api_common.h) for the following bu_compress_texture() calls on these params. Returns false
// (and changes nothing) for an invalid params_ofs, an unknown option id, or a value the option doesn't accept.
BU_WASM_EXPORT("bu_comp_params_set_option_u32")
wasm_bool_t bu_comp_params_set_option_u32(uint64_t params_ofs, uint32_t option_id, uint32_t value);

// Returns an option's current value (its default if never set), or 0 for an invalid params_ofs or an unknown option id.
BU_WASM_EXPORT("bu_comp_params_get_option_u32")
uint32_t bu_comp_params_get_option_u32(uint64_t params_ofs, uint32_t option_id);

// Adds a key/value pair to the output file's key/value data (KTX2 and .basis) of the following bu_compress_texture() calls on these params, or
// replaces the value of a key added before. The key: key_len bytes of UTF-8 (1-255, no zero byte; the library adds the terminator). The value:
// value_len raw bytes (0-65536; 0 = an empty value). Both buffers are copied, so they can be freed right after the call. Returns false for an
// invalid params_ofs or key/value, or a reserved key: the "KTX"/"ktx" prefix (KTX2 reserves it), "BasisULibVers", "DeblockFilterID",
// "LDRUpconversionMultiplier" and "LDRUpconversionSRGBToLinear", which the library writes itself, and any key made only of 0x7F bytes (e.g.
// "\x7f": the KTX2 writer's alignment padding key). bu_comp_params_clear() removes them all. A file may have at most 4096 key/value entries
// (basist::BASISU_MAX_KEY_VALUE_ENTRIES), counting the few the library adds itself, so about 4090 added here is the practical limit; more
// fails bu_compress_texture().
BU_WASM_EXPORT("bu_comp_params_add_key_value")
wasm_bool_t bu_comp_params_add_key_value(uint64_t params_ofs, uint64_t key_ofs, uint32_t key_len, uint64_t value_ofs, uint32_t value_len);

// Removes every key/value pair added with bu_comp_params_add_key_value(). Returns false for an invalid params_ofs.
BU_WASM_EXPORT("bu_comp_params_clear_key_values")
wasm_bool_t bu_comp_params_clear_key_values(uint64_t params_ofs);

// The number of key/value pairs added (0 for an invalid params_ofs).
BU_WASM_EXPORT("bu_comp_params_get_total_key_values")
uint32_t bu_comp_params_get_total_key_values(uint64_t params_ofs);

