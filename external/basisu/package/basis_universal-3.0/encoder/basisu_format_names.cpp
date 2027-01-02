// basisu_format_names.cpp
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//    http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// See basisu_format_names.h. The large tables (vkFormat, GL, DXGI, D3DFORMAT, PVR) were generated from the headers named there; an enum
// value with several names (aliases) is listed once, under its first name.
#include "basisu_format_names.h"
#include "../transcoder/basisu_transcoder.h"
#include <stdio.h>

namespace basisu
{
	struct value_name
	{
		uint32_t m_value;
		const char* m_pName;
	};

	template<size_t N> static const char* find_value_name(const value_name (&table)[N], uint32_t v)
	{
		for (size_t i = 0; i < N; i++)
			if (table[i].m_value == v)
				return table[i].m_pName;
		return nullptr;
	}

	// KHR_DF_MODEL_* (khr_df.h), then basisu's own models (basisu_transcoder.h's KTX2_KDF_DF_MODEL_*, not yet registered with Khronos).
	static const value_name g_dfd_model_names[] =
	{
		{ 0, "UNSPECIFIED" }, { 1, "RGBSDA" }, { 2, "YUVSDA" }, { 3, "YIQSDA" }, { 4, "LABSDA" }, { 5, "CMYKA" }, { 6, "XYZW" },
		{ 7, "HSVA_ANG" }, { 8, "HSLA_ANG" }, { 9, "HSVA_HEX" }, { 10, "HSLA_HEX" }, { 11, "YCGCOA" }, { 12, "YCCBCCRC" }, { 13, "ICTCP" },
		{ 14, "CIEXYZ" }, { 15, "CIEXYY" },
		{ 128, "BC1A" }, { 129, "BC2" }, { 130, "BC3" }, { 131, "BC4" }, { 132, "BC5" }, { 133, "BC6H" }, { 134, "BC7" },
		{ 160, "ETC1" }, { 161, "ETC2" }, { 162, "ASTC" }, { 163, "ETC1S" }, { 164, "PVRTC" }, { 165, "PVRTC2" }, { 166, "UASTC" },
		{ basist::KTX2_KDF_DF_MODEL_UASTC_HDR_4X4, "UASTC_HDR_4X4, basisu's own" },
		{ basist::KTX2_KDF_DF_MODEL_UASTC_HDR_6X6_INTERMEDIATE, "UASTC_HDR_6X6_INTERMEDIATE, basisu's own" },
		{ basist::KTX2_KDF_DF_MODEL_XUASTC_LDR_INTERMEDIATE, "XUASTC_LDR_INTERMEDIATE, basisu's own" },
		{ basist::KTX2_KDF_DF_MODEL_XUBC7, "XUBC7, basisu's own" }
	};

	// KHR_DF_PRIMARIES_* (aliases joined with /).
	static const value_name g_dfd_primaries_names[] =
	{
		{ 0, "UNSPECIFIED" }, { 1, "BT709/SRGB" }, { 2, "BT601_EBU" }, { 3, "BT601_SMPTE" }, { 4, "BT2020/BT2100" }, { 5, "CIEXYZ" }, { 6, "ACES" },
		{ 7, "ACESCC" }, { 8, "NTSC1953" }, { 9, "PAL525" }, { 10, "DISPLAYP3" }, { 11, "ADOBERGB" }
	};

	// KHR_DF_TRANSFER_* (the first of each value's aliases).
	static const value_name g_dfd_transfer_names[] =
	{
		{ 0, "UNSPECIFIED" }, { 1, "LINEAR" }, { 2, "SRGB" }, { 3, "ITU" }, { 4, "NTSC" }, { 5, "SLOG" }, { 6, "SLOG2" }, { 7, "BT1886" },
		{ 8, "HLG_OETF" }, { 9, "HLG_EOTF" }, { 10, "PQ_EOTF" }, { 11, "PQ_OETF" }, { 12, "DCIP3" }, { 13, "PAL_OETF" }, { 14, "PAL625_EOTF" },
		{ 15, "ST240" }, { 16, "ACESCC" }, { 17, "ACESCCT" }, { 18, "ADOBERGB" }, { 19, "HLG_UNNORMALIZED_OETF" }
	};

	// KTX2 supercompressionScheme: Khronos's 0-3, 4 (UASTC HDR 6x6i: Khronos picked it, the transcoder says), then basisu's own 5-6
	// (basist::ktx2_supercompression).
	static const value_name g_ktx2_supercompression_names[] =
	{
		{ basist::KTX2_SS_NONE, "NONE" }, { basist::KTX2_SS_BASISLZ, "BASISLZ" }, { basist::KTX2_SS_ZSTANDARD, "ZSTANDARD" },
		{ basist::KTX2_SS_DEFLATE, "ZLIB" }, { basist::KTX2_SS_UASTC_HDR_6x6I, "UASTC_HDR_6X6I" }, { basist::KTX2_SS_XUASTC_LDR, "XUASTC_LDR, basisu's own" },
		{ basist::KTX2_SS_XUBC7, "XUBC7, basisu's own" }
	};

	// DDS_ALPHA_MODE_* (DirectXTex DDS.h).
	static const value_name g_dds_alpha_mode_names[] =
	{
		{ 0, "UNKNOWN" }, { 1, "STRAIGHT" }, { 2, "PREMULTIPLIED" }, { 3, "OPAQUE" }, { 4, "CUSTOM" }
	};

	// basist::basisu_decode_flags (basisu_transcoder.h): name and a short meaning.
	static const struct { uint32_t m_bit; const char* m_pName; const char* m_pMeaning; } g_decode_flags[] =
	{
		{ basist::cDecodeFlagsPVRTCDecodeToNextPow2, "cDecodeFlagsPVRTCDecodeToNextPow2", "PVRTC1: decode to the next power of 2 size (not implemented)" },
		{ basist::cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, "cDecodeFlagsTranscodeAlphaDataToOpaqueFormats", "opaque formats get the alpha data instead of color" },
		{ basist::cDecodeFlagsBC1ForbidThreeColorBlocks, "cDecodeFlagsBC1ForbidThreeColorBlocks", "BC1 output: no 3-color blocks" },
		{ basist::cDecodeFlagsOutputHasAlphaIndices, "cDecodeFlagsOutputHasAlphaIndices", "internal: the output holds alpha indices" },
		{ basist::cDecodeFlagsHighQuality, "cDecodeFlagsHighQuality", "slower, higher quality decoding (not ETC1S)" },
		{ basist::cDecodeFlagsDeprecatedNoETC1SChromaFiltering, "cDecodeFlagsDeprecatedNoETC1SChromaFiltering", "deprecated, ignored" }, // was cDecodeFlagsNoETC1SChromaFiltering (renamed 2026-11-26 to break old callers; ignored; ETC1S chroma filtering is now opt-in: cDecodeFlagsETC1SHighQualityChromaFiltering)
		{ basist::cDecodeFlagsNoDeblockFiltering, "cDecodeFlagsNoDeblockFiltering", "never deblock ASTC/XUASTC LDR" },
		{ basist::cDecodeFlagsForceDeblockFiltering, "cDecodeFlagsForceDeblockFiltering", "always deblock ASTC/XUASTC LDR" },
		{ basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding, "cDecodeFlagXUASTCLDRDisableFastBC7Transcoding", "XUASTC LDR to BC7: no direct fast path" },
		{ basist::cDecodeFlagsAllowJobPool, "cDecodeFlagsAllowJobPool", "may use the thread pool (multithreaded)" },
		{ basist::cDecodeFlagsNoFullETC2Encoder, "cDecodeFlagsNoFullETC2Encoder", "ETC2 output: plain ETC1 encoder" },
		{ basist::cDecodeFlagsBC7ExactOpaqueAlpha, "cDecodeFlagsBC7ExactOpaqueAlpha", "BC7 output: opaque alpha stays exactly 255" },
		{ basist::cDecodeFlagsETC1SHighQualityChromaFiltering, "cDecodeFlagsETC1SHighQualityChromaFiltering", "ETC1S: high quality chroma filtering" }
	};

	// ---- Generated tables ----------------------------------------------------------------------------------------------------------------------

	// VkFormat (Vulkan's vulkan_core.h, via KTX-Software's vkformat_enum.h)
	static const value_name g_vk_format_names[] =
	{
		{ 0u, "UNDEFINED" }, { 1u, "R4G4_UNORM_PACK8" }, { 2u, "R4G4B4A4_UNORM_PACK16" }, { 3u, "B4G4R4A4_UNORM_PACK16" }, { 4u, "R5G6B5_UNORM_PACK16" },
		{ 5u, "B5G6R5_UNORM_PACK16" }, { 6u, "R5G5B5A1_UNORM_PACK16" }, { 7u, "B5G5R5A1_UNORM_PACK16" }, { 8u, "A1R5G5B5_UNORM_PACK16" },
		{ 9u, "R8_UNORM" }, { 10u, "R8_SNORM" }, { 11u, "R8_USCALED" }, { 12u, "R8_SSCALED" }, { 13u, "R8_UINT" }, { 14u, "R8_SINT" }, { 15u, "R8_SRGB" },
		{ 16u, "R8G8_UNORM" }, { 17u, "R8G8_SNORM" }, { 18u, "R8G8_USCALED" }, { 19u, "R8G8_SSCALED" }, { 20u, "R8G8_UINT" }, { 21u, "R8G8_SINT" },
		{ 22u, "R8G8_SRGB" }, { 23u, "R8G8B8_UNORM" }, { 24u, "R8G8B8_SNORM" }, { 25u, "R8G8B8_USCALED" }, { 26u, "R8G8B8_SSCALED" },
		{ 27u, "R8G8B8_UINT" }, { 28u, "R8G8B8_SINT" }, { 29u, "R8G8B8_SRGB" }, { 30u, "B8G8R8_UNORM" }, { 31u, "B8G8R8_SNORM" },
		{ 32u, "B8G8R8_USCALED" }, { 33u, "B8G8R8_SSCALED" }, { 34u, "B8G8R8_UINT" }, { 35u, "B8G8R8_SINT" }, { 36u, "B8G8R8_SRGB" },
		{ 37u, "R8G8B8A8_UNORM" }, { 38u, "R8G8B8A8_SNORM" }, { 39u, "R8G8B8A8_USCALED" }, { 40u, "R8G8B8A8_SSCALED" }, { 41u, "R8G8B8A8_UINT" },
		{ 42u, "R8G8B8A8_SINT" }, { 43u, "R8G8B8A8_SRGB" }, { 44u, "B8G8R8A8_UNORM" }, { 45u, "B8G8R8A8_SNORM" }, { 46u, "B8G8R8A8_USCALED" },
		{ 47u, "B8G8R8A8_SSCALED" }, { 48u, "B8G8R8A8_UINT" }, { 49u, "B8G8R8A8_SINT" }, { 50u, "B8G8R8A8_SRGB" }, { 51u, "A8B8G8R8_UNORM_PACK32" },
		{ 52u, "A8B8G8R8_SNORM_PACK32" }, { 53u, "A8B8G8R8_USCALED_PACK32" }, { 54u, "A8B8G8R8_SSCALED_PACK32" }, { 55u, "A8B8G8R8_UINT_PACK32" },
		{ 56u, "A8B8G8R8_SINT_PACK32" }, { 57u, "A8B8G8R8_SRGB_PACK32" }, { 58u, "A2R10G10B10_UNORM_PACK32" }, { 59u, "A2R10G10B10_SNORM_PACK32" },
		{ 60u, "A2R10G10B10_USCALED_PACK32" }, { 61u, "A2R10G10B10_SSCALED_PACK32" }, { 62u, "A2R10G10B10_UINT_PACK32" },
		{ 63u, "A2R10G10B10_SINT_PACK32" }, { 64u, "A2B10G10R10_UNORM_PACK32" }, { 65u, "A2B10G10R10_SNORM_PACK32" },
		{ 66u, "A2B10G10R10_USCALED_PACK32" }, { 67u, "A2B10G10R10_SSCALED_PACK32" }, { 68u, "A2B10G10R10_UINT_PACK32" },
		{ 69u, "A2B10G10R10_SINT_PACK32" }, { 70u, "R16_UNORM" }, { 71u, "R16_SNORM" }, { 72u, "R16_USCALED" }, { 73u, "R16_SSCALED" },
		{ 74u, "R16_UINT" }, { 75u, "R16_SINT" }, { 76u, "R16_SFLOAT" }, { 77u, "R16G16_UNORM" }, { 78u, "R16G16_SNORM" }, { 79u, "R16G16_USCALED" },
		{ 80u, "R16G16_SSCALED" }, { 81u, "R16G16_UINT" }, { 82u, "R16G16_SINT" }, { 83u, "R16G16_SFLOAT" }, { 84u, "R16G16B16_UNORM" },
		{ 85u, "R16G16B16_SNORM" }, { 86u, "R16G16B16_USCALED" }, { 87u, "R16G16B16_SSCALED" }, { 88u, "R16G16B16_UINT" }, { 89u, "R16G16B16_SINT" },
		{ 90u, "R16G16B16_SFLOAT" }, { 91u, "R16G16B16A16_UNORM" }, { 92u, "R16G16B16A16_SNORM" }, { 93u, "R16G16B16A16_USCALED" },
		{ 94u, "R16G16B16A16_SSCALED" }, { 95u, "R16G16B16A16_UINT" }, { 96u, "R16G16B16A16_SINT" }, { 97u, "R16G16B16A16_SFLOAT" }, { 98u, "R32_UINT" },
		{ 99u, "R32_SINT" }, { 100u, "R32_SFLOAT" }, { 101u, "R32G32_UINT" }, { 102u, "R32G32_SINT" }, { 103u, "R32G32_SFLOAT" },
		{ 104u, "R32G32B32_UINT" }, { 105u, "R32G32B32_SINT" }, { 106u, "R32G32B32_SFLOAT" }, { 107u, "R32G32B32A32_UINT" }, { 108u, "R32G32B32A32_SINT" },
		{ 109u, "R32G32B32A32_SFLOAT" }, { 110u, "R64_UINT" }, { 111u, "R64_SINT" }, { 112u, "R64_SFLOAT" }, { 113u, "R64G64_UINT" },
		{ 114u, "R64G64_SINT" }, { 115u, "R64G64_SFLOAT" }, { 116u, "R64G64B64_UINT" }, { 117u, "R64G64B64_SINT" }, { 118u, "R64G64B64_SFLOAT" },
		{ 119u, "R64G64B64A64_UINT" }, { 120u, "R64G64B64A64_SINT" }, { 121u, "R64G64B64A64_SFLOAT" }, { 122u, "B10G11R11_UFLOAT_PACK32" },
		{ 123u, "E5B9G9R9_UFLOAT_PACK32" }, { 124u, "D16_UNORM" }, { 125u, "X8_D24_UNORM_PACK32" }, { 126u, "D32_SFLOAT" }, { 127u, "S8_UINT" },
		{ 128u, "D16_UNORM_S8_UINT" }, { 129u, "D24_UNORM_S8_UINT" }, { 130u, "D32_SFLOAT_S8_UINT" }, { 131u, "BC1_RGB_UNORM_BLOCK" },
		{ 132u, "BC1_RGB_SRGB_BLOCK" }, { 133u, "BC1_RGBA_UNORM_BLOCK" }, { 134u, "BC1_RGBA_SRGB_BLOCK" }, { 135u, "BC2_UNORM_BLOCK" },
		{ 136u, "BC2_SRGB_BLOCK" }, { 137u, "BC3_UNORM_BLOCK" }, { 138u, "BC3_SRGB_BLOCK" }, { 139u, "BC4_UNORM_BLOCK" }, { 140u, "BC4_SNORM_BLOCK" },
		{ 141u, "BC5_UNORM_BLOCK" }, { 142u, "BC5_SNORM_BLOCK" }, { 143u, "BC6H_UFLOAT_BLOCK" }, { 144u, "BC6H_SFLOAT_BLOCK" },
		{ 145u, "BC7_UNORM_BLOCK" }, { 146u, "BC7_SRGB_BLOCK" }, { 147u, "ETC2_R8G8B8_UNORM_BLOCK" }, { 148u, "ETC2_R8G8B8_SRGB_BLOCK" },
		{ 149u, "ETC2_R8G8B8A1_UNORM_BLOCK" }, { 150u, "ETC2_R8G8B8A1_SRGB_BLOCK" }, { 151u, "ETC2_R8G8B8A8_UNORM_BLOCK" },
		{ 152u, "ETC2_R8G8B8A8_SRGB_BLOCK" }, { 153u, "EAC_R11_UNORM_BLOCK" }, { 154u, "EAC_R11_SNORM_BLOCK" }, { 155u, "EAC_R11G11_UNORM_BLOCK" },
		{ 156u, "EAC_R11G11_SNORM_BLOCK" }, { 157u, "ASTC_4x4_UNORM_BLOCK" }, { 158u, "ASTC_4x4_SRGB_BLOCK" }, { 159u, "ASTC_5x4_UNORM_BLOCK" },
		{ 160u, "ASTC_5x4_SRGB_BLOCK" }, { 161u, "ASTC_5x5_UNORM_BLOCK" }, { 162u, "ASTC_5x5_SRGB_BLOCK" }, { 163u, "ASTC_6x5_UNORM_BLOCK" },
		{ 164u, "ASTC_6x5_SRGB_BLOCK" }, { 165u, "ASTC_6x6_UNORM_BLOCK" }, { 166u, "ASTC_6x6_SRGB_BLOCK" }, { 167u, "ASTC_8x5_UNORM_BLOCK" },
		{ 168u, "ASTC_8x5_SRGB_BLOCK" }, { 169u, "ASTC_8x6_UNORM_BLOCK" }, { 170u, "ASTC_8x6_SRGB_BLOCK" }, { 171u, "ASTC_8x8_UNORM_BLOCK" },
		{ 172u, "ASTC_8x8_SRGB_BLOCK" }, { 173u, "ASTC_10x5_UNORM_BLOCK" }, { 174u, "ASTC_10x5_SRGB_BLOCK" }, { 175u, "ASTC_10x6_UNORM_BLOCK" },
		{ 176u, "ASTC_10x6_SRGB_BLOCK" }, { 177u, "ASTC_10x8_UNORM_BLOCK" }, { 178u, "ASTC_10x8_SRGB_BLOCK" }, { 179u, "ASTC_10x10_UNORM_BLOCK" },
		{ 180u, "ASTC_10x10_SRGB_BLOCK" }, { 181u, "ASTC_12x10_UNORM_BLOCK" }, { 182u, "ASTC_12x10_SRGB_BLOCK" }, { 183u, "ASTC_12x12_UNORM_BLOCK" },
		{ 184u, "ASTC_12x12_SRGB_BLOCK" }, { 1000054000u, "PVRTC1_2BPP_UNORM_BLOCK_IMG" }, { 1000054001u, "PVRTC1_4BPP_UNORM_BLOCK_IMG" },
		{ 1000054002u, "PVRTC2_2BPP_UNORM_BLOCK_IMG" }, { 1000054003u, "PVRTC2_4BPP_UNORM_BLOCK_IMG" }, { 1000054004u, "PVRTC1_2BPP_SRGB_BLOCK_IMG" },
		{ 1000054005u, "PVRTC1_4BPP_SRGB_BLOCK_IMG" }, { 1000054006u, "PVRTC2_2BPP_SRGB_BLOCK_IMG" }, { 1000054007u, "PVRTC2_4BPP_SRGB_BLOCK_IMG" },
		{ 1000066000u, "ASTC_4x4_SFLOAT_BLOCK" }, { 1000066001u, "ASTC_5x4_SFLOAT_BLOCK" }, { 1000066002u, "ASTC_5x5_SFLOAT_BLOCK" },
		{ 1000066003u, "ASTC_6x5_SFLOAT_BLOCK" }, { 1000066004u, "ASTC_6x6_SFLOAT_BLOCK" }, { 1000066005u, "ASTC_8x5_SFLOAT_BLOCK" },
		{ 1000066006u, "ASTC_8x6_SFLOAT_BLOCK" }, { 1000066007u, "ASTC_8x8_SFLOAT_BLOCK" }, { 1000066008u, "ASTC_10x5_SFLOAT_BLOCK" },
		{ 1000066009u, "ASTC_10x6_SFLOAT_BLOCK" }, { 1000066010u, "ASTC_10x8_SFLOAT_BLOCK" }, { 1000066011u, "ASTC_10x10_SFLOAT_BLOCK" },
		{ 1000066012u, "ASTC_12x10_SFLOAT_BLOCK" }, { 1000066013u, "ASTC_12x12_SFLOAT_BLOCK" }, { 1000156000u, "G8B8G8R8_422_UNORM" },
		{ 1000156001u, "B8G8R8G8_422_UNORM" }, { 1000156002u, "G8_B8_R8_3PLANE_420_UNORM" }, { 1000156003u, "G8_B8R8_2PLANE_420_UNORM" },
		{ 1000156004u, "G8_B8_R8_3PLANE_422_UNORM" }, { 1000156005u, "G8_B8R8_2PLANE_422_UNORM" }, { 1000156006u, "G8_B8_R8_3PLANE_444_UNORM" },
		{ 1000156007u, "R10X6_UNORM_PACK16" }, { 1000156008u, "R10X6G10X6_UNORM_2PACK16" }, { 1000156009u, "R10X6G10X6B10X6A10X6_UNORM_4PACK16" },
		{ 1000156010u, "G10X6B10X6G10X6R10X6_422_UNORM_4PACK16" }, { 1000156011u, "B10X6G10X6R10X6G10X6_422_UNORM_4PACK16" },
		{ 1000156012u, "G10X6_B10X6_R10X6_3PLANE_420_UNORM_3PACK16" }, { 1000156013u, "G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16" },
		{ 1000156014u, "G10X6_B10X6_R10X6_3PLANE_422_UNORM_3PACK16" }, { 1000156015u, "G10X6_B10X6R10X6_2PLANE_422_UNORM_3PACK16" },
		{ 1000156016u, "G10X6_B10X6_R10X6_3PLANE_444_UNORM_3PACK16" }, { 1000156017u, "R12X4_UNORM_PACK16" }, { 1000156018u, "R12X4G12X4_UNORM_2PACK16" },
		{ 1000156019u, "R12X4G12X4B12X4A12X4_UNORM_4PACK16" }, { 1000156020u, "G12X4B12X4G12X4R12X4_422_UNORM_4PACK16" },
		{ 1000156021u, "B12X4G12X4R12X4G12X4_422_UNORM_4PACK16" }, { 1000156022u, "G12X4_B12X4_R12X4_3PLANE_420_UNORM_3PACK16" },
		{ 1000156023u, "G12X4_B12X4R12X4_2PLANE_420_UNORM_3PACK16" }, { 1000156024u, "G12X4_B12X4_R12X4_3PLANE_422_UNORM_3PACK16" },
		{ 1000156025u, "G12X4_B12X4R12X4_2PLANE_422_UNORM_3PACK16" }, { 1000156026u, "G12X4_B12X4_R12X4_3PLANE_444_UNORM_3PACK16" },
		{ 1000156027u, "G16B16G16R16_422_UNORM" }, { 1000156028u, "B16G16R16G16_422_UNORM" }, { 1000156029u, "G16_B16_R16_3PLANE_420_UNORM" },
		{ 1000156030u, "G16_B16R16_2PLANE_420_UNORM" }, { 1000156031u, "G16_B16_R16_3PLANE_422_UNORM" }, { 1000156032u, "G16_B16R16_2PLANE_422_UNORM" },
		{ 1000156033u, "G16_B16_R16_3PLANE_444_UNORM" }, { 1000288000u, "ASTC_3x3x3_UNORM_BLOCK_EXT" }, { 1000288001u, "ASTC_3x3x3_SRGB_BLOCK_EXT" },
		{ 1000288002u, "ASTC_3x3x3_SFLOAT_BLOCK_EXT" }, { 1000288003u, "ASTC_4x3x3_UNORM_BLOCK_EXT" }, { 1000288004u, "ASTC_4x3x3_SRGB_BLOCK_EXT" },
		{ 1000288005u, "ASTC_4x3x3_SFLOAT_BLOCK_EXT" }, { 1000288006u, "ASTC_4x4x3_UNORM_BLOCK_EXT" }, { 1000288007u, "ASTC_4x4x3_SRGB_BLOCK_EXT" },
		{ 1000288008u, "ASTC_4x4x3_SFLOAT_BLOCK_EXT" }, { 1000288009u, "ASTC_4x4x4_UNORM_BLOCK_EXT" }, { 1000288010u, "ASTC_4x4x4_SRGB_BLOCK_EXT" },
		{ 1000288011u, "ASTC_4x4x4_SFLOAT_BLOCK_EXT" }, { 1000288012u, "ASTC_5x4x4_UNORM_BLOCK_EXT" }, { 1000288013u, "ASTC_5x4x4_SRGB_BLOCK_EXT" },
		{ 1000288014u, "ASTC_5x4x4_SFLOAT_BLOCK_EXT" }, { 1000288015u, "ASTC_5x5x4_UNORM_BLOCK_EXT" }, { 1000288016u, "ASTC_5x5x4_SRGB_BLOCK_EXT" },
		{ 1000288017u, "ASTC_5x5x4_SFLOAT_BLOCK_EXT" }, { 1000288018u, "ASTC_5x5x5_UNORM_BLOCK_EXT" }, { 1000288019u, "ASTC_5x5x5_SRGB_BLOCK_EXT" },
		{ 1000288020u, "ASTC_5x5x5_SFLOAT_BLOCK_EXT" }, { 1000288021u, "ASTC_6x5x5_UNORM_BLOCK_EXT" }, { 1000288022u, "ASTC_6x5x5_SRGB_BLOCK_EXT" },
		{ 1000288023u, "ASTC_6x5x5_SFLOAT_BLOCK_EXT" }, { 1000288024u, "ASTC_6x6x5_UNORM_BLOCK_EXT" }, { 1000288025u, "ASTC_6x6x5_SRGB_BLOCK_EXT" },
		{ 1000288026u, "ASTC_6x6x5_SFLOAT_BLOCK_EXT" }, { 1000288027u, "ASTC_6x6x6_UNORM_BLOCK_EXT" }, { 1000288028u, "ASTC_6x6x6_SRGB_BLOCK_EXT" },
		{ 1000288029u, "ASTC_6x6x6_SFLOAT_BLOCK_EXT" }, { 1000330000u, "G8_B8R8_2PLANE_444_UNORM" },
		{ 1000330001u, "G10X6_B10X6R10X6_2PLANE_444_UNORM_3PACK16" }, { 1000330002u, "G12X4_B12X4R12X4_2PLANE_444_UNORM_3PACK16" },
		{ 1000330003u, "G16_B16R16_2PLANE_444_UNORM" }, { 1000340000u, "A4R4G4B4_UNORM_PACK16" }, { 1000340001u, "A4B4G4R4_UNORM_PACK16" },
		{ 1000464000u, "R16G16_SFIXED5_NV" }, { 1000470000u, "A1B5G5R5_UNORM_PACK16_KHR" }, { 1000470001u, "A8_UNORM_KHR" }
	};

	// glInternalFormat (KTX-Software's gl_format.h / glformat_str.c, plus the formats basisu_unpack's KTX1 reader accepts)
	static const value_name g_gl_internal_format_names[] =
	{
		{ 6403u, "RED" }, { 6406u, "ALPHA" }, { 6407u, "RGB" }, { 6408u, "RGBA" }, { 6409u, "LUMINANCE" }, { 6410u, "LUMINANCE_ALPHA" },
		{ 10768u, "R3_G3_B2" }, { 32827u, "ALPHA4" }, { 32828u, "ALPHA8_EXT" }, { 32829u, "ALPHA12" }, { 32830u, "ALPHA16" }, { 32831u, "LUMINANCE4" },
		{ 32832u, "LUMINANCE8_EXT" }, { 32833u, "LUMINANCE12" }, { 32834u, "LUMINANCE16" }, { 32835u, "LUMINANCE4_ALPHA4_EXT" },
		{ 32836u, "LUMINANCE6_ALPHA2" }, { 32837u, "LUMINANCE8_ALPHA8_EXT" }, { 32838u, "LUMINANCE12_ALPHA4" }, { 32839u, "LUMINANCE12_ALPHA12" },
		{ 32840u, "LUMINANCE16_ALPHA16" }, { 32847u, "RGB4" }, { 32848u, "RGB5" }, { 32849u, "RGB8" }, { 32850u, "RGB10" }, { 32851u, "RGB12" },
		{ 32852u, "RGB16" }, { 32853u, "RGBA2" }, { 32854u, "RGBA4" }, { 32855u, "RGB5_A1" }, { 32856u, "RGBA8" }, { 32857u, "RGB10_A2" },
		{ 32858u, "RGBA12" }, { 32859u, "RGBA16" }, { 32992u, "BGR" }, { 32993u, "BGRA" }, { 33189u, "DEPTH_COMPONENT16" },
		{ 33190u, "DEPTH_COMPONENT24" }, { 33191u, "DEPTH_COMPONENT32" }, { 33317u, "COMPRESSED_RED" }, { 33318u, "COMPRESSED_RG" }, { 33319u, "RG" },
		{ 33321u, "R8" }, { 33322u, "R16" }, { 33323u, "RG8" }, { 33324u, "RG16" }, { 33325u, "R16F" }, { 33326u, "R32F" }, { 33327u, "RG16F" },
		{ 33328u, "RG32F" }, { 33329u, "R8I" }, { 33330u, "R8UI" }, { 33331u, "R16I" }, { 33332u, "R16UI" }, { 33333u, "R32I" }, { 33334u, "R32UI" },
		{ 33335u, "RG8I" }, { 33336u, "RG8UI" }, { 33337u, "RG16I" }, { 33338u, "RG16UI" }, { 33339u, "RG32I" }, { 33340u, "RG32UI" },
		{ 33776u, "COMPRESSED_RGB_S3TC_DXT1_EXT" }, { 33777u, "COMPRESSED_RGBA_S3TC_DXT1_EXT" }, { 33778u, "COMPRESSED_RGBA_S3TC_DXT3_EXT" },
		{ 33779u, "COMPRESSED_RGBA_S3TC_DXT5_EXT" }, { 34029u, "COMPRESSED_RGB" }, { 34030u, "COMPRESSED_RGBA" }, { 34480u, "COMPRESSED_RGB_FXT1_3DFX" },
		{ 34481u, "COMPRESSED_RGBA_FXT1_3DFX" }, { 34798u, "ATC_RGBA_INTERPOLATED_ALPHA_AMD" }, { 34836u, "RGBA32F" }, { 34837u, "RGB32F" },
		{ 34838u, "ALPHA32F_ARB" }, { 34839u, "INTENSITY32F_ARB" }, { 34840u, "LUMINANCE32F_ARB" }, { 34841u, "LUMINANCE_ALPHA32F_ARB" },
		{ 34842u, "RGBA16F" }, { 34843u, "RGB16F" }, { 34844u, "ALPHA16F_ARB" }, { 34845u, "INTENSITY16F_ARB" }, { 34846u, "LUMINANCE16F_ARB" },
		{ 34847u, "LUMINANCE_ALPHA16F_ARB" }, { 35056u, "DEPTH24_STENCIL8" }, { 35412u, "COMPRESSED_SRGB_PVRTC_2BPPV1_EXT" },
		{ 35413u, "COMPRESSED_SRGB_PVRTC_4BPPV1_EXT" }, { 35414u, "COMPRESSED_SRGB_ALPHA_PVRTC_2BPPV1_EXT" },
		{ 35415u, "COMPRESSED_SRGB_ALPHA_PVRTC_4BPPV1_EXT" }, { 35840u, "COMPRESSED_RGB_PVRTC_4BPPV1_IMG" }, { 35841u, "COMPRESSED_RGB_PVRTC_2BPPV1_IMG" },
		{ 35842u, "COMPRESSED_RGBA_PVRTC_4BPPV1_IMG" }, { 35843u, "COMPRESSED_RGBA_PVRTC_2BPPV1_IMG" }, { 35898u, "R11F_G11F_B10F" },
		{ 35901u, "RGB9_E5" }, { 35904u, "SRGB" }, { 35905u, "SRGB8" }, { 35906u, "SRGB_ALPHA" }, { 35907u, "SRGB8_ALPHA8" },
		{ 35912u, "COMPRESSED_SRGB" }, { 35913u, "COMPRESSED_SRGB_ALPHA" }, { 35916u, "COMPRESSED_SRGB_S3TC_DXT1_EXT" },
		{ 35917u, "COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT" }, { 35918u, "COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT" },
		{ 35919u, "COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT" }, { 35986u, "ATC_RGB_AMD" }, { 35987u, "ATC_RGBA_EXPLICIT_ALPHA_AMD" },
		{ 36012u, "DEPTH_COMPONENT32F" }, { 36013u, "DEPTH32F_STENCIL8" }, { 36166u, "STENCIL_INDEX1" }, { 36167u, "STENCIL_INDEX4" },
		{ 36168u, "STENCIL_INDEX8" }, { 36169u, "STENCIL_INDEX16" }, { 36194u, "RGB565" }, { 36196u, "ETC1_RGB8_OES" }, { 36208u, "RGBA32UI" },
		{ 36209u, "RGB32UI" }, { 36214u, "RGBA16UI" }, { 36215u, "RGB16UI" }, { 36220u, "RGBA8UI" }, { 36221u, "RGB8UI" }, { 36226u, "RGBA32I" },
		{ 36227u, "RGB32I" }, { 36232u, "RGBA16I" }, { 36233u, "RGB16I" }, { 36238u, "RGBA8I" }, { 36239u, "RGB8I" }, { 36283u, "COMPRESSED_RED_RGTC1" },
		{ 36284u, "COMPRESSED_SIGNED_RED_RGTC1" }, { 36285u, "COMPRESSED_RG_RGTC2" }, { 36286u, "COMPRESSED_SIGNED_RG_RGTC2" },
		{ 36492u, "COMPRESSED_RGBA_BPTC_UNORM" }, { 36493u, "COMPRESSED_SRGB_ALPHA_BPTC_UNORM" }, { 36494u, "COMPRESSED_RGB_BPTC_SIGNED_FLOAT" },
		{ 36495u, "COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT" }, { 36756u, "R8_SNORM" }, { 36757u, "RG8_SNORM" }, { 36758u, "RGB8_SNORM" },
		{ 36759u, "RGBA8_SNORM" }, { 36760u, "R16_SNORM" }, { 36761u, "RG16_SNORM" }, { 36762u, "RGB16_SNORM" }, { 36763u, "RGBA16_SNORM" },
		{ 36797u, "SR8" }, { 36798u, "SRG8" }, { 36975u, "RGB10_A2UI" }, { 37175u, "COMPRESSED_RGBA_PVRTC_2BPPV2_IMG" },
		{ 37176u, "COMPRESSED_RGBA_PVRTC_4BPPV2_IMG" }, { 37488u, "COMPRESSED_R11_EAC" }, { 37489u, "COMPRESSED_SIGNED_R11_EAC" },
		{ 37490u, "COMPRESSED_RG11_EAC" }, { 37491u, "COMPRESSED_SIGNED_RG11_EAC" }, { 37492u, "COMPRESSED_RGB8_ETC2" },
		{ 37493u, "COMPRESSED_SRGB8_ETC2" }, { 37494u, "COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2" },
		{ 37495u, "COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2" }, { 37496u, "COMPRESSED_RGBA8_ETC2_EAC" }, { 37497u, "COMPRESSED_SRGB8_ALPHA8_ETC2_EAC" },
		{ 37808u, "COMPRESSED_RGBA_ASTC_4x4_KHR" }, { 37809u, "COMPRESSED_RGBA_ASTC_5x4_KHR" }, { 37810u, "COMPRESSED_RGBA_ASTC_5x5_KHR" },
		{ 37811u, "COMPRESSED_RGBA_ASTC_6x5_KHR" }, { 37812u, "COMPRESSED_RGBA_ASTC_6x6_KHR" }, { 37813u, "COMPRESSED_RGBA_ASTC_8x5_KHR" },
		{ 37814u, "COMPRESSED_RGBA_ASTC_8x6_KHR" }, { 37815u, "COMPRESSED_RGBA_ASTC_8x8_KHR" }, { 37816u, "COMPRESSED_RGBA_ASTC_10x5_KHR" },
		{ 37817u, "COMPRESSED_RGBA_ASTC_10x6_KHR" }, { 37818u, "COMPRESSED_RGBA_ASTC_10x8_KHR" }, { 37819u, "COMPRESSED_RGBA_ASTC_10x10_KHR" },
		{ 37820u, "COMPRESSED_RGBA_ASTC_12x10_KHR" }, { 37821u, "COMPRESSED_RGBA_ASTC_12x12_KHR" }, { 37824u, "COMPRESSED_RGBA_ASTC_3x3x3_OES" },
		{ 37825u, "COMPRESSED_RGBA_ASTC_4x3x3_OES" }, { 37826u, "COMPRESSED_RGBA_ASTC_4x4x3_OES" }, { 37827u, "COMPRESSED_RGBA_ASTC_4x4x4_OES" },
		{ 37828u, "COMPRESSED_RGBA_ASTC_5x4x4_OES" }, { 37829u, "COMPRESSED_RGBA_ASTC_5x5x4_OES" }, { 37830u, "COMPRESSED_RGBA_ASTC_5x5x5_OES" },
		{ 37831u, "COMPRESSED_RGBA_ASTC_6x5x5_OES" }, { 37832u, "COMPRESSED_RGBA_ASTC_6x6x5_OES" }, { 37833u, "COMPRESSED_RGBA_ASTC_6x6x6_OES" },
		{ 37840u, "COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR" }, { 37841u, "COMPRESSED_SRGB8_ALPHA8_ASTC_5x4_KHR" },
		{ 37842u, "COMPRESSED_SRGB8_ALPHA8_ASTC_5x5_KHR" }, { 37843u, "COMPRESSED_SRGB8_ALPHA8_ASTC_6x5_KHR" },
		{ 37844u, "COMPRESSED_SRGB8_ALPHA8_ASTC_6x6_KHR" }, { 37845u, "COMPRESSED_SRGB8_ALPHA8_ASTC_8x5_KHR" },
		{ 37846u, "COMPRESSED_SRGB8_ALPHA8_ASTC_8x6_KHR" }, { 37847u, "COMPRESSED_SRGB8_ALPHA8_ASTC_8x8_KHR" },
		{ 37848u, "COMPRESSED_SRGB8_ALPHA8_ASTC_10x5_KHR" }, { 37849u, "COMPRESSED_SRGB8_ALPHA8_ASTC_10x6_KHR" },
		{ 37850u, "COMPRESSED_SRGB8_ALPHA8_ASTC_10x8_KHR" }, { 37851u, "COMPRESSED_SRGB8_ALPHA8_ASTC_10x10_KHR" },
		{ 37852u, "COMPRESSED_SRGB8_ALPHA8_ASTC_12x10_KHR" }, { 37853u, "COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR" },
		{ 37856u, "COMPRESSED_SRGB8_ALPHA8_ASTC_3x3x3_OES" }, { 37857u, "COMPRESSED_SRGB8_ALPHA8_ASTC_4x3x3_OES" },
		{ 37858u, "COMPRESSED_SRGB8_ALPHA8_ASTC_4x4x3_OES" }, { 37859u, "COMPRESSED_SRGB8_ALPHA8_ASTC_4x4x4_OES" },
		{ 37860u, "COMPRESSED_SRGB8_ALPHA8_ASTC_5x4x4_OES" }, { 37861u, "COMPRESSED_SRGB8_ALPHA8_ASTC_5x5x4_OES" },
		{ 37862u, "COMPRESSED_SRGB8_ALPHA8_ASTC_5x5x5_OES" }, { 37863u, "COMPRESSED_SRGB8_ALPHA8_ASTC_6x5x5_OES" },
		{ 37864u, "COMPRESSED_SRGB8_ALPHA8_ASTC_6x6x5_OES" }, { 37865u, "COMPRESSED_SRGB8_ALPHA8_ASTC_6x6x6_OES" },
		{ 37872u, "COMPRESSED_SRGB_ALPHA_PVRTC_2BPPV2_IMG" }, { 37873u, "COMPRESSED_SRGB_ALPHA_PVRTC_4BPPV2_IMG" }
	};

	// glFormat
	static const value_name g_gl_format_names[] =
	{
		{ 6401u, "STENCIL_INDEX" }, { 6402u, "DEPTH_COMPONENT" }, { 6403u, "RED" }, { 6404u, "GREEN" }, { 6405u, "BLUE" }, { 6406u, "ALPHA" },
		{ 6407u, "RGB" }, { 6408u, "RGBA" }, { 6409u, "LUMINANCE" }, { 6410u, "LUMINANCE_ALPHA" }, { 32992u, "BGR" }, { 32993u, "BGRA" }, { 33319u, "RG" },
		{ 33320u, "RG_INTEGER" }, { 34041u, "DEPTH_STENCIL" }, { 35904u, "SRGB" }, { 35906u, "SRGB_ALPHA" }, { 36244u, "RED_INTEGER" },
		{ 36245u, "GREEN_INTEGER" }, { 36246u, "BLUE_INTEGER" }, { 36248u, "RGB_INTEGER" }, { 36249u, "RGBA_INTEGER" }, { 36250u, "BGR_INTEGER" },
		{ 36251u, "BGRA_INTEGER" }
	};

	// glType
	static const value_name g_gl_type_names[] =
	{
		{ 5120u, "BYTE" }, { 5121u, "UNSIGNED_BYTE" }, { 5122u, "SHORT" }, { 5123u, "UNSIGNED_SHORT" }, { 5124u, "INT" }, { 5125u, "UNSIGNED_INT" },
		{ 5126u, "FLOAT" }, { 5131u, "HALF_FLOAT" }, { 32818u, "UNSIGNED_BYTE_3_3_2" }, { 32819u, "UNSIGNED_SHORT_4_4_4_4" },
		{ 32820u, "UNSIGNED_SHORT_5_5_5_1" }, { 32821u, "UNSIGNED_INT_8_8_8_8" }, { 32822u, "UNSIGNED_INT_10_10_10_2" },
		{ 33634u, "UNSIGNED_BYTE_2_3_3_REV" }, { 33635u, "UNSIGNED_SHORT_5_6_5" }, { 33636u, "UNSIGNED_SHORT_5_6_5_REV" },
		{ 33637u, "UNSIGNED_SHORT_4_4_4_4_REV" }, { 33638u, "UNSIGNED_SHORT_1_5_5_5_REV" }, { 33639u, "UNSIGNED_INT_8_8_8_8_REV" },
		{ 33640u, "UNSIGNED_INT_2_10_10_10_REV" }, { 34042u, "UNSIGNED_INT_24_8" }, { 35899u, "UNSIGNED_INT_10F_11F_11F_REV" },
		{ 35902u, "UNSIGNED_INT_5_9_9_9_REV" }, { 36193u, "HALF_FLOAT_OES" }, { 36269u, "FLOAT_32_UNSIGNED_INT_24_8_REV" }
	};

	// DXGI_FORMAT (Windows SDK dxgiformat.h)
	static const value_name g_dxgi_format_names[] =
	{
		{ 0u, "UNKNOWN" }, { 1u, "R32G32B32A32_TYPELESS" }, { 2u, "R32G32B32A32_FLOAT" }, { 3u, "R32G32B32A32_UINT" }, { 4u, "R32G32B32A32_SINT" },
		{ 5u, "R32G32B32_TYPELESS" }, { 6u, "R32G32B32_FLOAT" }, { 7u, "R32G32B32_UINT" }, { 8u, "R32G32B32_SINT" }, { 9u, "R16G16B16A16_TYPELESS" },
		{ 10u, "R16G16B16A16_FLOAT" }, { 11u, "R16G16B16A16_UNORM" }, { 12u, "R16G16B16A16_UINT" }, { 13u, "R16G16B16A16_SNORM" },
		{ 14u, "R16G16B16A16_SINT" }, { 15u, "R32G32_TYPELESS" }, { 16u, "R32G32_FLOAT" }, { 17u, "R32G32_UINT" }, { 18u, "R32G32_SINT" },
		{ 19u, "R32G8X24_TYPELESS" }, { 20u, "D32_FLOAT_S8X24_UINT" }, { 21u, "R32_FLOAT_X8X24_TYPELESS" }, { 22u, "X32_TYPELESS_G8X24_UINT" },
		{ 23u, "R10G10B10A2_TYPELESS" }, { 24u, "R10G10B10A2_UNORM" }, { 25u, "R10G10B10A2_UINT" }, { 26u, "R11G11B10_FLOAT" },
		{ 27u, "R8G8B8A8_TYPELESS" }, { 28u, "R8G8B8A8_UNORM" }, { 29u, "R8G8B8A8_UNORM_SRGB" }, { 30u, "R8G8B8A8_UINT" }, { 31u, "R8G8B8A8_SNORM" },
		{ 32u, "R8G8B8A8_SINT" }, { 33u, "R16G16_TYPELESS" }, { 34u, "R16G16_FLOAT" }, { 35u, "R16G16_UNORM" }, { 36u, "R16G16_UINT" },
		{ 37u, "R16G16_SNORM" }, { 38u, "R16G16_SINT" }, { 39u, "R32_TYPELESS" }, { 40u, "D32_FLOAT" }, { 41u, "R32_FLOAT" }, { 42u, "R32_UINT" },
		{ 43u, "R32_SINT" }, { 44u, "R24G8_TYPELESS" }, { 45u, "D24_UNORM_S8_UINT" }, { 46u, "R24_UNORM_X8_TYPELESS" }, { 47u, "X24_TYPELESS_G8_UINT" },
		{ 48u, "R8G8_TYPELESS" }, { 49u, "R8G8_UNORM" }, { 50u, "R8G8_UINT" }, { 51u, "R8G8_SNORM" }, { 52u, "R8G8_SINT" }, { 53u, "R16_TYPELESS" },
		{ 54u, "R16_FLOAT" }, { 55u, "D16_UNORM" }, { 56u, "R16_UNORM" }, { 57u, "R16_UINT" }, { 58u, "R16_SNORM" }, { 59u, "R16_SINT" },
		{ 60u, "R8_TYPELESS" }, { 61u, "R8_UNORM" }, { 62u, "R8_UINT" }, { 63u, "R8_SNORM" }, { 64u, "R8_SINT" }, { 65u, "A8_UNORM" }, { 66u, "R1_UNORM" },
		{ 67u, "R9G9B9E5_SHAREDEXP" }, { 68u, "R8G8_B8G8_UNORM" }, { 69u, "G8R8_G8B8_UNORM" }, { 70u, "BC1_TYPELESS" }, { 71u, "BC1_UNORM" },
		{ 72u, "BC1_UNORM_SRGB" }, { 73u, "BC2_TYPELESS" }, { 74u, "BC2_UNORM" }, { 75u, "BC2_UNORM_SRGB" }, { 76u, "BC3_TYPELESS" }, { 77u, "BC3_UNORM" },
		{ 78u, "BC3_UNORM_SRGB" }, { 79u, "BC4_TYPELESS" }, { 80u, "BC4_UNORM" }, { 81u, "BC4_SNORM" }, { 82u, "BC5_TYPELESS" }, { 83u, "BC5_UNORM" },
		{ 84u, "BC5_SNORM" }, { 85u, "B5G6R5_UNORM" }, { 86u, "B5G5R5A1_UNORM" }, { 87u, "B8G8R8A8_UNORM" }, { 88u, "B8G8R8X8_UNORM" },
		{ 89u, "R10G10B10_XR_BIAS_A2_UNORM" }, { 90u, "B8G8R8A8_TYPELESS" }, { 91u, "B8G8R8A8_UNORM_SRGB" }, { 92u, "B8G8R8X8_TYPELESS" },
		{ 93u, "B8G8R8X8_UNORM_SRGB" }, { 94u, "BC6H_TYPELESS" }, { 95u, "BC6H_UF16" }, { 96u, "BC6H_SF16" }, { 97u, "BC7_TYPELESS" },
		{ 98u, "BC7_UNORM" }, { 99u, "BC7_UNORM_SRGB" }, { 100u, "AYUV" }, { 101u, "Y410" }, { 102u, "Y416" }, { 103u, "NV12" }, { 104u, "P010" },
		{ 105u, "P016" }, { 106u, "420_OPAQUE" }, { 107u, "YUY2" }, { 108u, "Y210" }, { 109u, "Y216" }, { 110u, "NV11" }, { 111u, "AI44" },
		{ 112u, "IA44" }, { 113u, "P8" }, { 114u, "A8P8" }, { 115u, "B4G4R4A4_UNORM" }, { 130u, "P208" }, { 131u, "V208" }, { 132u, "V408" },
		{ 189u, "SAMPLER_FEEDBACK_MIN_MIP_OPAQUE" }, { 190u, "SAMPLER_FEEDBACK_MIP_REGION_USED_OPAQUE" }, { 191u, "A4B4G4R4_UNORM" }
	};

	// D3DFORMAT numeric codes (Windows SDK d3d9types.h)
	static const value_name g_d3dfmt_names[] =
	{
		{ 0u, "D3DFMT_UNKNOWN" }, { 20u, "D3DFMT_R8G8B8" }, { 21u, "D3DFMT_A8R8G8B8" }, { 22u, "D3DFMT_X8R8G8B8" }, { 23u, "D3DFMT_R5G6B5" },
		{ 24u, "D3DFMT_X1R5G5B5" }, { 25u, "D3DFMT_A1R5G5B5" }, { 26u, "D3DFMT_A4R4G4B4" }, { 27u, "D3DFMT_R3G3B2" }, { 28u, "D3DFMT_A8" },
		{ 29u, "D3DFMT_A8R3G3B2" }, { 30u, "D3DFMT_X4R4G4B4" }, { 31u, "D3DFMT_A2B10G10R10" }, { 32u, "D3DFMT_A8B8G8R8" }, { 33u, "D3DFMT_X8B8G8R8" },
		{ 34u, "D3DFMT_G16R16" }, { 35u, "D3DFMT_A2R10G10B10" }, { 36u, "D3DFMT_A16B16G16R16" }, { 40u, "D3DFMT_A8P8" }, { 41u, "D3DFMT_P8" },
		{ 50u, "D3DFMT_L8" }, { 51u, "D3DFMT_A8L8" }, { 52u, "D3DFMT_A4L4" }, { 60u, "D3DFMT_V8U8" }, { 61u, "D3DFMT_L6V5U5" }, { 62u, "D3DFMT_X8L8V8U8" },
		{ 63u, "D3DFMT_Q8W8V8U8" }, { 64u, "D3DFMT_V16U16" }, { 67u, "D3DFMT_A2W10V10U10" }, { 70u, "D3DFMT_D16_LOCKABLE" }, { 71u, "D3DFMT_D32" },
		{ 73u, "D3DFMT_D15S1" }, { 75u, "D3DFMT_D24S8" }, { 77u, "D3DFMT_D24X8" }, { 79u, "D3DFMT_D24X4S4" }, { 80u, "D3DFMT_D16" }, { 81u, "D3DFMT_L16" },
		{ 82u, "D3DFMT_D32F_LOCKABLE" }, { 83u, "D3DFMT_D24FS8" }, { 84u, "D3DFMT_D32_LOCKABLE" }, { 85u, "D3DFMT_S8_LOCKABLE" },
		{ 100u, "D3DFMT_VERTEXDATA" }, { 101u, "D3DFMT_INDEX16" }, { 102u, "D3DFMT_INDEX32" }, { 110u, "D3DFMT_Q16W16V16U16" }, { 111u, "D3DFMT_R16F" },
		{ 112u, "D3DFMT_G16R16F" }, { 113u, "D3DFMT_A16B16G16R16F" }, { 114u, "D3DFMT_R32F" }, { 115u, "D3DFMT_G32R32F" },
		{ 116u, "D3DFMT_A32B32G32R32F" }, { 117u, "D3DFMT_CxV8U8" }, { 118u, "D3DFMT_A1" }, { 119u, "D3DFMT_A2B10G10R10_XR_BIAS" },
		{ 199u, "D3DFMT_BINARYBUFFER" }
	};

	// PVR v3 compressed pixelFormat (pixelFormat high 32 bits 0), with the PVR File Format Specification's values; the names and the later values
	// (51 and up, which basisu_unpack doesn't decode) are the ones PVRTexTool uses
	static const value_name g_pvr_pixel_format_names[] =
	{
		{ 0u, "PVRTCI_2bpp_RGB" }, { 1u, "PVRTCI_2bpp_RGBA" }, { 2u, "PVRTCI_4bpp_RGB" }, { 3u, "PVRTCI_4bpp_RGBA" }, { 4u, "PVRTCII_2bpp" },
		{ 5u, "PVRTCII_4bpp" }, { 6u, "ETC1" }, { 7u, "DXT1" }, { 8u, "DXT2" }, { 9u, "DXT3" }, { 10u, "DXT4" }, { 11u, "DXT5" }, { 12u, "BC4" },
		{ 13u, "BC5" }, { 14u, "BC6" }, { 15u, "BC7" }, { 16u, "UYVY_422" }, { 17u, "YUY2_422" }, { 18u, "BW1bpp" }, { 19u, "SharedExponentR9G9B9E5" },
		{ 20u, "RGBG8888" }, { 21u, "GRGB8888" }, { 22u, "ETC2_RGB" }, { 23u, "ETC2_RGBA" }, { 24u, "ETC2_RGB_A1" }, { 25u, "EAC_R11" },
		{ 26u, "EAC_RG11" }, { 27u, "ASTC_4x4" }, { 28u, "ASTC_5x4" }, { 29u, "ASTC_5x5" }, { 30u, "ASTC_6x5" }, { 31u, "ASTC_6x6" }, { 32u, "ASTC_8x5" },
		{ 33u, "ASTC_8x6" }, { 34u, "ASTC_8x8" }, { 35u, "ASTC_10x5" }, { 36u, "ASTC_10x6" }, { 37u, "ASTC_10x8" }, { 38u, "ASTC_10x10" },
		{ 39u, "ASTC_12x10" }, { 40u, "ASTC_12x12" }, { 41u, "ASTC_3x3x3" }, { 42u, "ASTC_4x3x3" }, { 43u, "ASTC_4x4x3" }, { 44u, "ASTC_4x4x4" },
		{ 45u, "ASTC_5x4x4" }, { 46u, "ASTC_5x5x4" }, { 47u, "ASTC_5x5x5" }, { 48u, "ASTC_6x5x5" }, { 49u, "ASTC_6x6x5" }, { 50u, "ASTC_6x6x6" },
		{ 51u, "BASISU_ETC1S" }, { 52u, "BASISU_UASTC" }, { 53u, "RGBM" }, { 54u, "RGBD" }, { 55u, "PVRTCI_HDR_6bpp" }, { 56u, "PVRTCI_HDR_8bpp" },
		{ 57u, "PVRTCII_HDR_6bpp" }, { 58u, "PVRTCII_HDR_8bpp" }, { 59u, "VYUA10MSB_444" }, { 60u, "VYUA10LSB_444" }, { 61u, "VYUA12MSB_444" },
		{ 62u, "VYUA12LSB_444" }, { 63u, "UYV10A2_444" }, { 64u, "UYVA16_444" }, { 65u, "YUYV16_422" }, { 66u, "UYVY16_422" }, { 67u, "YUYV10MSB_422" },
		{ 68u, "YUYV10LSB_422" }, { 69u, "UYVY10MSB_422" }, { 70u, "UYVY10LSB_422" }, { 71u, "YUYV12MSB_422" }, { 72u, "YUYV12LSB_422" },
		{ 73u, "UYVY12MSB_422" }, { 74u, "UYVY12LSB_422" }, { 270u, "YUV_3P_444" }, { 271u, "YUV10MSB_3P_444" }, { 272u, "YUV10LSB_3P_444" },
		{ 273u, "YUV12MSB_3P_444" }, { 274u, "YUV12LSB_3P_444" }, { 275u, "YUV16_3P_444" }, { 276u, "YUV_3P_422" }, { 277u, "YUV10MSB_3P_422" },
		{ 278u, "YUV10LSB_3P_422" }, { 279u, "YUV12MSB_3P_422" }, { 280u, "YUV12LSB_3P_422" }, { 281u, "YUV16_3P_422" }, { 282u, "YUV_3P_420" },
		{ 283u, "YUV10MSB_3P_420" }, { 284u, "YUV10LSB_3P_420" }, { 285u, "YUV12MSB_3P_420" }, { 286u, "YUV12LSB_3P_420" }, { 287u, "YUV16_3P_420" },
		{ 288u, "YVU_3P_420" }, { 480u, "YUV_2P_422" }, { 481u, "YUV10MSB_2P_422" }, { 482u, "YUV10LSB_2P_422" }, { 483u, "YUV12MSB_2P_422" },
		{ 484u, "YUV12LSB_2P_422" }, { 485u, "YUV16_2P_422" }, { 486u, "YUV_2P_420" }, { 487u, "YUV10MSB_2P_420" }, { 488u, "YUV10LSB_2P_420" },
		{ 489u, "YUV12MSB_2P_420" }, { 490u, "YUV12LSB_2P_420" }, { 491u, "YUV16_2P_420" }, { 492u, "YUV_2P_444" }, { 493u, "YVU_2P_444" },
		{ 494u, "YUV10MSB_2P_444" }, { 495u, "YUV10LSB_2P_444" }, { 496u, "YVU10MSB_2P_444" }, { 497u, "YVU10LSB_2P_444" }, { 498u, "YVU_2P_422" },
		{ 499u, "YVU10MSB_2P_422" }, { 500u, "YVU10LSB_2P_422" }, { 501u, "YVU_2P_420" }, { 502u, "YVU10MSB_2P_420" }, { 503u, "YVU10LSB_2P_420" }
	};

	// PVR v3 channelType
	static const value_name g_pvr_channel_type_names[] =
	{
		{ 0u, "UnsignedByteNorm" }, { 1u, "SignedByteNorm" }, { 2u, "UnsignedByte" }, { 3u, "SignedByte" }, { 4u, "UnsignedShortNorm" },
		{ 5u, "SignedShortNorm" }, { 6u, "UnsignedShort" }, { 7u, "SignedShort" }, { 8u, "UnsignedIntegerNorm" }, { 9u, "SignedIntegerNorm" },
		{ 10u, "UnsignedInteger" }, { 11u, "SignedInteger" }, { 12u, "SignedFloat" }, { 13u, "UnsignedFloat" }
	};

	// PVR v3 colourSpace
	static const value_name g_pvr_color_space_names[] =
	{
		{ 0u, "Linear" }, { 1u, "sRGB" }, { 2u, "BT601" }, { 3u, "BT709" }, { 4u, "BT2020" }
	};

	// ---- Lookups -------------------------------------------------------------------------------------------------------------------------------

	const char* get_ktx2_dfd_color_model_name(uint32_t v) { return find_value_name(g_dfd_model_names, v); }
	const char* get_ktx2_dfd_primaries_name(uint32_t v) { return find_value_name(g_dfd_primaries_names, v); }
	const char* get_ktx2_dfd_transfer_name(uint32_t v) { return find_value_name(g_dfd_transfer_names, v); }
	const char* get_ktx2_supercompression_name(uint32_t v) { return find_value_name(g_ktx2_supercompression_names, v); }
	const char* get_vk_format_name(uint32_t v) { return find_value_name(g_vk_format_names, v); }
	const char* get_dxgi_format_name(uint32_t v) { return find_value_name(g_dxgi_format_names, v); }
	const char* get_d3dfmt_name(uint32_t v) { return find_value_name(g_d3dfmt_names, v); }
	const char* get_gl_internal_format_name(uint32_t v)
	{
		// 0x94CC: the placeholder basisu writes for UASTC LDR 4x4 in KTX1 (KTX_COMPRESSED_RGBA_UASTC_4x4_KHR in basisu_gpu_texture.cpp).
		return (v == 0x94CC) ? "COMPRESSED_RGBA_UASTC_4x4_KHR, basisu's placeholder" : find_value_name(g_gl_internal_format_names, v);
	}
	const char* get_gl_format_name(uint32_t v) { return find_value_name(g_gl_format_names, v); }
	const char* get_gl_type_name(uint32_t v) { return find_value_name(g_gl_type_names, v); }
	const char* get_pvr_pixel_format_name(uint32_t v) { return find_value_name(g_pvr_pixel_format_names, v); }
	const char* get_pvr_channel_type_name(uint32_t v) { return find_value_name(g_pvr_channel_type_names, v); }
	const char* get_pvr_color_space_name(uint32_t v) { return find_value_name(g_pvr_color_space_names, v); }
	const char* get_dds_alpha_mode_name(uint32_t v) { return find_value_name(g_dds_alpha_mode_names, v); }

	static std::string hex_string(uint32_t v)
	{
		char buf[16];
		snprintf(buf, sizeof(buf), "0x%X", v);
		return buf;
	}

	std::string get_ktx2_dfd_flags_desc(uint32_t flags)
	{
		std::string s = (flags & 1) ? "ALPHA_PREMULTIPLIED" : "ALPHA_STRAIGHT";
		for (uint32_t b = 1; b < 32; b++)
			if (flags & (1u << b))
				s += ", unknown bit " + hex_string(1u << b);
		return s;
	}

	std::string get_pvr_pixel_format_desc(uint32_t pf_low, uint32_t pf_high)
	{
		if (!pf_high)
		{
			const char* pName = get_pvr_pixel_format_name(pf_low);
			return pName ? pName : "unknown";
		}
		// Uncompressed: up to 4 channel names (bytes of the low half) and their bit counts (bytes of the high half), in order.
		std::string names, bits;
		for (uint32_t i = 0; i < 4; i++)
		{
			const uint32_t c = (pf_low >> (i * 8)) & 0xFF, n = (pf_high >> (i * 8)) & 0xFF;
			if (!c && !n)
				continue;
			if ((c < 32) || (c > 126))
				return "unknown";
			names.push_back((char)c);
			char buf[8];
			snprintf(buf, sizeof(buf), "%s%u", bits.size() ? "," : "", n);
			bits += buf;
		}
		return names.size() ? (names + " " + bits + " bits") : "unknown";
	}

	std::string get_fourcc_text(uint32_t fourcc)
	{
		std::string s = "\"";
		for (uint32_t i = 0; i < 4; i++)
		{
			const uint32_t c = (fourcc >> (i * 8)) & 0xFF;
			if ((c < 32) || (c > 126))
				return "";
			s.push_back((char)c);
		}
		return s + "\"";
	}

	std::string value_and_name(uint32_t value, const char* pName)
	{
		char buf[32];
		snprintf(buf, sizeof(buf), "%u", value);
		return std::string(buf) + " (" + (pName ? pName : "unknown") + ")";
	}

	const char* get_decode_flag_name(uint32_t bit)
	{
		for (const auto& f : g_decode_flags)
			if (f.m_bit == bit)
				return f.m_pName;
		return nullptr;
	}

	const char* get_decode_flag_meaning(uint32_t bit)
	{
		for (const auto& f : g_decode_flags)
			if (f.m_bit == bit)
				return f.m_pMeaning;
		return nullptr;
	}

	std::string get_decode_flags_desc(uint32_t flags)
	{
		if (!flags)
			return "0x0 (none)";
		std::string s = hex_string(flags) + " =";
		bool first = true;
		for (uint32_t b = 0; b < 32; b++)
		{
			const uint32_t bit = 1u << b;
			if (!(flags & bit))
				continue;
			const char* pName = get_decode_flag_name(bit);
			s += first ? " " : " | ";
			s += pName ? std::string(pName) : ("unknown bit " + hex_string(bit));
			first = false;
		}
		return s;
	}

	std::string get_decode_flags_lines(uint32_t flags, const char* pIndent)
	{
		std::string s;
		for (uint32_t b = 0; b < 32; b++)
		{
			const uint32_t bit = 1u << b;
			if (!(flags & bit))
				continue;
			const char* pName = get_decode_flag_name(bit);
			s += pIndent;
			if (pName)
				s += std::string(pName) + " (" + hex_string(bit) + "): " + get_decode_flag_meaning(bit);
			else
				s += "unknown bit " + hex_string(bit);
			s += "\n";
		}
		return s;
	}

} // namespace basisu
