// File: basisu_sse41_emu_map_begin.inl
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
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
// Scoped macro bridge mapping __m128* / _mm_* / _MM_* to ::basisu::sse41_emu::emu_*.
// MUST always be paired with basisu_sse41_emu_map_end.inl immediately after the included kernels,
// and MUST NEVER be included after <xmmintrin.h> / <emmintrin.h> / <smmintrin.h>.

#if defined(_MM_SHUFFLE) || defined(_MM_TRANSPOSE4_PS)
#error "basisu_sse41_emu_map_begin.inl must not be included after x86 SIMD intrinsic headers"
#endif

#define __m128  ::basisu::sse41_emu::emu_m128
#define __m128d ::basisu::sse41_emu::emu_m128d
#define __m128i ::basisu::sse41_emu::emu_m128i

#define _MM_SHUFFLE(z, y, x, w) (((int)(z) << 6) | ((int)(y) << 4) | ((int)(x) << 2) | (int)(w))
#define _MM_TRANSPOSE4_PS(r0, r1, r2, r3) ::basisu::sse41_emu::emu_transpose4_ps((r0), (r1), (r2), (r3))

#define _mm_add_epi16       ::basisu::sse41_emu::emu_mm_add_epi16
#define _mm_add_epi32       ::basisu::sse41_emu::emu_mm_add_epi32
#define _mm_add_epi8        ::basisu::sse41_emu::emu_mm_add_epi8
#define _mm_add_pd          ::basisu::sse41_emu::emu_mm_add_pd
#define _mm_add_ps          ::basisu::sse41_emu::emu_mm_add_ps
#define _mm_add_sd          ::basisu::sse41_emu::emu_mm_add_sd
#define _mm_add_ss          ::basisu::sse41_emu::emu_mm_add_ss
#define _mm_and_si128       ::basisu::sse41_emu::emu_mm_and_si128
#define _mm_blendv_pd       ::basisu::sse41_emu::emu_mm_blendv_pd
#define _mm_blendv_ps       ::basisu::sse41_emu::emu_mm_blendv_ps
#define _mm_castps_si128    ::basisu::sse41_emu::emu_mm_castps_si128
#define _mm_castsi128_ps    ::basisu::sse41_emu::emu_mm_castsi128_ps
#define _mm_cmpeq_epi8      ::basisu::sse41_emu::emu_mm_cmpeq_epi8
#define _mm_cmpge_pd        ::basisu::sse41_emu::emu_mm_cmpge_pd
#define _mm_cmpgt_pd        ::basisu::sse41_emu::emu_mm_cmpgt_pd
#define _mm_cmpgt_ps        ::basisu::sse41_emu::emu_mm_cmpgt_ps
#define _mm_cmple_pd        ::basisu::sse41_emu::emu_mm_cmple_pd
#define _mm_cvtepi16_epi32  ::basisu::sse41_emu::emu_mm_cvtepi16_epi32
#define _mm_cvtepi32_ps     ::basisu::sse41_emu::emu_mm_cvtepi32_ps
#define _mm_cvtepu16_epi32  ::basisu::sse41_emu::emu_mm_cvtepu16_epi32
#define _mm_cvtepu8_epi16   ::basisu::sse41_emu::emu_mm_cvtepu8_epi16
#define _mm_cvtps_pd        ::basisu::sse41_emu::emu_mm_cvtps_pd
#define _mm_cvtsd_f64       ::basisu::sse41_emu::emu_mm_cvtsd_f64
#define _mm_cvtsi128_si32   ::basisu::sse41_emu::emu_mm_cvtsi128_si32
#define _mm_cvtss_f32       ::basisu::sse41_emu::emu_mm_cvtss_f32
#define _mm_div_pd          ::basisu::sse41_emu::emu_mm_div_pd
#define _mm_div_ps          ::basisu::sse41_emu::emu_mm_div_ps
#define _mm_extract_epi16   ::basisu::sse41_emu::emu_mm_extract_epi16
#define _mm_extract_epi32   ::basisu::sse41_emu::emu_mm_extract_epi32
#define _mm_extract_epi8    ::basisu::sse41_emu::emu_mm_extract_epi8
#define _mm_hadd_epi32      ::basisu::sse41_emu::emu_mm_hadd_epi32
#define _mm_loadl_epi64     ::basisu::sse41_emu::emu_mm_loadl_epi64
#define _mm_loadu_pd        ::basisu::sse41_emu::emu_mm_loadu_pd
#define _mm_loadu_ps        ::basisu::sse41_emu::emu_mm_loadu_ps
#define _mm_loadu_si128     ::basisu::sse41_emu::emu_mm_loadu_si128
#define _mm_madd_epi16      ::basisu::sse41_emu::emu_mm_madd_epi16
#define _mm_maddubs_epi16   ::basisu::sse41_emu::emu_mm_maddubs_epi16
#define _mm_max_epu8        ::basisu::sse41_emu::emu_mm_max_epu8
#define _mm_max_pd          ::basisu::sse41_emu::emu_mm_max_pd
#define _mm_max_ps          ::basisu::sse41_emu::emu_mm_max_ps
#define _mm_max_sd          ::basisu::sse41_emu::emu_mm_max_sd
#define _mm_max_ss          ::basisu::sse41_emu::emu_mm_max_ss
#define _mm_min_epu32       ::basisu::sse41_emu::emu_mm_min_epu32
#define _mm_min_epu8        ::basisu::sse41_emu::emu_mm_min_epu8
#define _mm_min_pd          ::basisu::sse41_emu::emu_mm_min_pd
#define _mm_min_ps          ::basisu::sse41_emu::emu_mm_min_ps
#define _mm_min_sd          ::basisu::sse41_emu::emu_mm_min_sd
#define _mm_min_ss          ::basisu::sse41_emu::emu_mm_min_ss
#define _mm_movehdup_ps     ::basisu::sse41_emu::emu_mm_movehdup_ps
#define _mm_movehl_ps       ::basisu::sse41_emu::emu_mm_movehl_ps
#define _mm_movemask_epi8   ::basisu::sse41_emu::emu_mm_movemask_epi8
#define _mm_mul_pd          ::basisu::sse41_emu::emu_mm_mul_pd
#define _mm_mul_ps          ::basisu::sse41_emu::emu_mm_mul_ps
#define _mm_mullo_epi16     ::basisu::sse41_emu::emu_mm_mullo_epi16
#define _mm_mullo_epi32     ::basisu::sse41_emu::emu_mm_mullo_epi32
#define _mm_or_si128        ::basisu::sse41_emu::emu_mm_or_si128
#define _mm_packus_epi16    ::basisu::sse41_emu::emu_mm_packus_epi16
#define _mm_sad_epu8        ::basisu::sse41_emu::emu_mm_sad_epu8
#define _mm_set1_epi16      ::basisu::sse41_emu::emu_mm_set1_epi16
#define _mm_set1_epi32      ::basisu::sse41_emu::emu_mm_set1_epi32
#define _mm_set1_epi64x     ::basisu::sse41_emu::emu_mm_set1_epi64x
#define _mm_set1_epi8       ::basisu::sse41_emu::emu_mm_set1_epi8
#define _mm_set1_pd         ::basisu::sse41_emu::emu_mm_set1_pd
#define _mm_set1_ps         ::basisu::sse41_emu::emu_mm_set1_ps
#define _mm_set_epi16       ::basisu::sse41_emu::emu_mm_set_epi16
#define _mm_set_epi32       ::basisu::sse41_emu::emu_mm_set_epi32
#define _mm_set_pd          ::basisu::sse41_emu::emu_mm_set_pd
#define _mm_set_ps          ::basisu::sse41_emu::emu_mm_set_ps
#define _mm_setr_epi16      ::basisu::sse41_emu::emu_mm_setr_epi16
#define _mm_setr_epi8       ::basisu::sse41_emu::emu_mm_setr_epi8
#define _mm_setzero_pd      ::basisu::sse41_emu::emu_mm_setzero_pd
#define _mm_setzero_ps      ::basisu::sse41_emu::emu_mm_setzero_ps
#define _mm_setzero_si128   ::basisu::sse41_emu::emu_mm_setzero_si128
#define _mm_shuffle_epi32   ::basisu::sse41_emu::emu_mm_shuffle_epi32
#define _mm_shuffle_epi8    ::basisu::sse41_emu::emu_mm_shuffle_epi8
#define _mm_shuffle_ps      ::basisu::sse41_emu::emu_mm_shuffle_ps
#define _mm_slli_epi16      ::basisu::sse41_emu::emu_mm_slli_epi16
#define _mm_sqrt_ps         ::basisu::sse41_emu::emu_mm_sqrt_ps
#define _mm_srli_epi16      ::basisu::sse41_emu::emu_mm_srli_epi16
#define _mm_srli_si128      ::basisu::sse41_emu::emu_mm_srli_si128
#define _mm_storel_epi64    ::basisu::sse41_emu::emu_mm_storel_epi64
#define _mm_storeu_pd       ::basisu::sse41_emu::emu_mm_storeu_pd
#define _mm_storeu_ps       ::basisu::sse41_emu::emu_mm_storeu_ps
#define _mm_storeu_si128    ::basisu::sse41_emu::emu_mm_storeu_si128
#define _mm_sub_epi16       ::basisu::sse41_emu::emu_mm_sub_epi16
#define _mm_sub_epi32       ::basisu::sse41_emu::emu_mm_sub_epi32
#define _mm_sub_epi8        ::basisu::sse41_emu::emu_mm_sub_epi8
#define _mm_sub_pd          ::basisu::sse41_emu::emu_mm_sub_pd
#define _mm_sub_ps          ::basisu::sse41_emu::emu_mm_sub_ps
#define _mm_unpackhi_epi16  ::basisu::sse41_emu::emu_mm_unpackhi_epi16
#define _mm_unpackhi_epi32  ::basisu::sse41_emu::emu_mm_unpackhi_epi32
#define _mm_unpackhi_pd     ::basisu::sse41_emu::emu_mm_unpackhi_pd
#define _mm_unpacklo_epi16  ::basisu::sse41_emu::emu_mm_unpacklo_epi16
#define _mm_unpacklo_epi32  ::basisu::sse41_emu::emu_mm_unpacklo_epi32
#define _mm_unpacklo_epi8   ::basisu::sse41_emu::emu_mm_unpacklo_epi8
#define _mm_xor_si128       ::basisu::sse41_emu::emu_mm_xor_si128
