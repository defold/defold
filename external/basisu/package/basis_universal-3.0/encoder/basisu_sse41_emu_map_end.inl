// File: basisu_sse41_emu_map_end.inl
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
// Undefines every macro introduced by basisu_sse41_emu_map_begin.inl.

#undef __m128
#undef __m128d
#undef __m128i

#undef _MM_SHUFFLE
#undef _MM_TRANSPOSE4_PS

#undef _mm_add_epi16
#undef _mm_add_epi32
#undef _mm_add_epi8
#undef _mm_add_pd
#undef _mm_add_ps
#undef _mm_add_sd
#undef _mm_add_ss
#undef _mm_and_si128
#undef _mm_blendv_pd
#undef _mm_blendv_ps
#undef _mm_castps_si128
#undef _mm_castsi128_ps
#undef _mm_cmpeq_epi8
#undef _mm_cmpge_pd
#undef _mm_cmpgt_pd
#undef _mm_cmpgt_ps
#undef _mm_cmple_pd
#undef _mm_cvtepi16_epi32
#undef _mm_cvtepi32_ps
#undef _mm_cvtepu16_epi32
#undef _mm_cvtepu8_epi16
#undef _mm_cvtps_pd
#undef _mm_cvtsd_f64
#undef _mm_cvtsi128_si32
#undef _mm_cvtss_f32
#undef _mm_div_pd
#undef _mm_div_ps
#undef _mm_extract_epi16
#undef _mm_extract_epi32
#undef _mm_extract_epi8
#undef _mm_hadd_epi32
#undef _mm_loadl_epi64
#undef _mm_loadu_pd
#undef _mm_loadu_ps
#undef _mm_loadu_si128
#undef _mm_madd_epi16
#undef _mm_maddubs_epi16
#undef _mm_max_epu8
#undef _mm_max_pd
#undef _mm_max_ps
#undef _mm_max_sd
#undef _mm_max_ss
#undef _mm_min_epu32
#undef _mm_min_epu8
#undef _mm_min_pd
#undef _mm_min_ps
#undef _mm_min_sd
#undef _mm_min_ss
#undef _mm_movehdup_ps
#undef _mm_movehl_ps
#undef _mm_movemask_epi8
#undef _mm_mul_pd
#undef _mm_mul_ps
#undef _mm_mullo_epi16
#undef _mm_mullo_epi32
#undef _mm_or_si128
#undef _mm_packus_epi16
#undef _mm_sad_epu8
#undef _mm_set1_epi16
#undef _mm_set1_epi32
#undef _mm_set1_epi64x
#undef _mm_set1_epi8
#undef _mm_set1_pd
#undef _mm_set1_ps
#undef _mm_set_epi16
#undef _mm_set_epi32
#undef _mm_set_pd
#undef _mm_set_ps
#undef _mm_setr_epi16
#undef _mm_setr_epi8
#undef _mm_setzero_pd
#undef _mm_setzero_ps
#undef _mm_setzero_si128
#undef _mm_shuffle_epi32
#undef _mm_shuffle_epi8
#undef _mm_shuffle_ps
#undef _mm_slli_epi16
#undef _mm_sqrt_ps
#undef _mm_srli_epi16
#undef _mm_srli_si128
#undef _mm_storel_epi64
#undef _mm_storeu_pd
#undef _mm_storeu_ps
#undef _mm_storeu_si128
#undef _mm_sub_epi16
#undef _mm_sub_epi32
#undef _mm_sub_epi8
#undef _mm_sub_pd
#undef _mm_sub_ps
#undef _mm_unpackhi_epi16
#undef _mm_unpackhi_epi32
#undef _mm_unpackhi_pd
#undef _mm_unpacklo_epi16
#undef _mm_unpacklo_epi32
#undef _mm_unpacklo_epi8
#undef _mm_xor_si128
