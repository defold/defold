// basisu_astc_pack.inl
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
// Bit-exact fast scalar (64-bit/SWAR) + SIMD (SSE 4.1 / WASM SIMD128 / ARM64 NEON)
// XUASTC LDR logical -> physical 128-bit ASTC block packer.
// Included ONCE inside namespace basist under #if BASISD_SUPPORT_XUASTC.
// transcoder/basisu_astc_helpers.h stays untouched as the golden scalar reference.

#if defined(__has_builtin)
	#if __has_builtin(__builtin_bitreverse64)
		#define BASISD_ASTC_PACK_HAS_BITREVERSE64 1
	#else
		#define BASISD_ASTC_PACK_HAS_BITREVERSE64 0
	#endif
#else
	#define BASISD_ASTC_PACK_HAS_BITREVERSE64 0
#endif

	// ------------------------------------------------------------------------------------------------
	// C++17 compile-time LUTs (zero runtime initialization, zero global constructors)

	struct astc_pack_grid_cfg_table_t
	{
		uint16_t m_entries[256];
	};

	// Table 82 grid configuration LUT indexed by (W << 4) | H for W, H in [0..12].
	// Bit layout per entry:
	//   [10:0] base 11-bit block mode bits (without p and without Dp/P)
	//   [11]   p_type (0 = rows 1..5, 1 = rows 6..10)
	//   [12]   valid flag
	//   [13]   forbid_dp_p flag (Row 10: W, H in [6..9], valid only when dual_plane == 0 && P == 0)
	static constexpr astc_pack_grid_cfg_table_t astc_pack_build_grid_cfg_table()
	{
		astc_pack_grid_cfg_table_t t{};
		for (uint32_t i = 0; i < 256U; i++)
			t.m_entries[i] = 0;

		for (int W = 0; W <= 12; W++)
		{
			for (int H = 0; H <= 12; H++)
			{
				uint16_t entry = 0;
				if ((W >= 4 && W <= 7) && (H >= 2 && H <= 5))
					entry = (uint16_t)(0x1000U | ((W - 4) << 7) | ((H - 2) << 5));
				else if ((W >= 8 && W <= 11) && (H >= 2 && H <= 5))
					entry = (uint16_t)(0x1000U | ((W - 8) << 7) | ((H - 2) << 5) | 4U);
				else if ((W >= 2 && W <= 5) && (H >= 8 && H <= 11))
					entry = (uint16_t)(0x1000U | ((H - 8) << 7) | ((W - 2) << 5) | 8U);
				else if ((W >= 2 && W <= 5) && (H >= 6 && H <= 7))
					entry = (uint16_t)(0x1000U | ((H - 6) << 7) | ((W - 2) << 5) | 12U);
				else if ((W >= 2 && W <= 3) && (H >= 2 && H <= 5))
					entry = (uint16_t)(0x1000U | (W << 7) | ((H - 2) << 5) | 12U);
				else if ((W == 12) && (H >= 2 && H <= 5))
					entry = (uint16_t)(0x1800U | ((H - 2) << 5));
				else if ((H == 12) && (W >= 2 && W <= 5))
					entry = (uint16_t)(0x1800U | (1U << 7) | ((W - 2) << 5));
				else if ((W == 6) && (H == 10))
					entry = (uint16_t)(0x1800U | (3U << 7));
				else if ((W == 10) && (H == 6))
					entry = (uint16_t)(0x1800U | (13U << 5));
				else if ((W >= 6 && W <= 9) && (H >= 6 && H <= 9))
					entry = (uint16_t)(0x3800U | ((H - 6) << 9) | 256U | ((W - 6) << 5));

				t.m_entries[(W << 4) | H] = entry;
			}
		}
		return t;
	}

	static constexpr astc_pack_grid_cfg_table_t g_astc_pack_grid_cfg = astc_pack_build_grid_cfg_table();

	struct astc_pack_p_bits_table_t
	{
		uint16_t m_bits[2][12];
	};

	static constexpr astc_pack_p_bits_table_t astc_pack_build_p_bits_table()
	{
		astc_pack_p_bits_table_t t{};
		for (uint32_t r = 0; r < 12U; r++)
		{
			const uint32_t P = (r >= 6U) ? 1U : 0U;
			uint32_t p = 2U + r - (P ? 6U : 0U);
			p = (p >> 1) + ((p & 1U) << 2);
			t.m_bits[0][r] = (uint16_t)((P << 9) | ((p & 4U) << 2) | (p & 3U));
			t.m_bits[1][r] = (uint16_t)((P << 9) | (p << 2));
		}
		return t;
	}

	static constexpr astc_pack_p_bits_table_t g_astc_pack_p_bits = astc_pack_build_p_bits_table();

	struct astc_pack_weight_ise_bits_table_t
	{
		uint8_t m_bits[12][65];
	};

	static constexpr astc_pack_weight_ise_bits_table_t astc_pack_build_weight_ise_bits_table()
	{
		astc_pack_weight_ise_bits_table_t t{};
		constexpr uint8_t k_b[12] = { 1, 0, 2, 0, 1, 3, 1, 2, 4, 2, 3, 5 };
		constexpr uint8_t k_t[12] = { 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
		constexpr uint8_t k_q[12] = { 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0 };

		for (uint32_t r = 0; r < 12U; r++)
		{
			for (uint32_t c = 0; c <= 64U; c++)
			{
				uint32_t bits = k_b[r] * c;
				bits += (k_t[r] * 8U * c + 4U) / 5U;
				bits += (k_q[r] * 7U * c + 2U) / 3U;
				t.m_bits[r][c] = (uint8_t)((bits > 255U) ? 255U : bits);
			}
		}
		return t;
	}

	static constexpr astc_pack_weight_ise_bits_table_t g_astc_pack_weight_ise_bits = astc_pack_build_weight_ise_bits_table();

	struct astc_pack_ep_ise_bits_table_t
	{
		uint8_t m_bits[17][19];
	};

	static constexpr astc_pack_ep_ise_bits_table_t astc_pack_build_ep_ise_bits_table()
	{
		astc_pack_ep_ise_bits_table_t t{};
		// Ranges 4..20 (matching astc_helpers::g_ise_range_table[4..20])
		constexpr uint8_t k_b[17] = { 1, 3, 1, 2, 4, 2, 3, 5, 3, 4, 6, 4, 5, 7, 5, 6, 8 };
		constexpr uint8_t k_t[17] = { 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
		constexpr uint8_t k_q[17] = { 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0 };

		for (uint32_t i = 0; i < 17U; i++)
		{
			for (uint32_t c = 0; c <= 18U; c++)
			{
				uint32_t bits = k_b[i] * c;
				bits += (k_t[i] * 8U * c + 4U) / 5U;
				bits += (k_q[i] * 7U * c + 2U) / 3U;
				t.m_bits[i][c] = (uint8_t)((bits > 255U) ? 255U : bits);
			}
		}
		return t;
	}

	static constexpr astc_pack_ep_ise_bits_table_t g_astc_pack_ep_ise_bits = astc_pack_build_ep_ise_bits_table();

	// ASTC Data Format Specification BISE 5-trit -> 8-bit and 3-quint -> 7-bit encoding tables
	// (matching astc_helpers::g_astc_trit_encode / g_astc_quint_encode bit-for-bit).
	static constexpr uint8_t g_astc_pack_trit_n0[243] = {
		0, 1, 2, 4, 5, 6, 8, 9, 10, 16, 17, 18, 20, 21, 22, 24, 25, 26, 3, 7, 11, 19, 23, 27, 12, 13, 14, 32, 33, 34, 36, 37, 38, 40, 41, 42, 48, 49, 50, 52, 53, 54, 56, 57, 58, 35, 39,
		43, 51, 55, 59, 44, 45, 46, 64, 65, 66, 68, 69, 70, 72, 73, 74, 80, 81, 82, 84, 85, 86, 88, 89, 90, 67, 71, 75, 83, 87, 91, 76, 77, 78, 128, 129, 130, 132, 133, 134, 136, 137, 138, 144, 145, 146, 148, 149, 150, 152, 153, 154,
		131, 135, 139, 147, 151, 155, 140, 141, 142, 160, 161, 162, 164, 165, 166, 168, 169, 170, 176, 177, 178, 180, 181, 182, 184, 185, 186, 163, 167, 171, 179, 183, 187, 172, 173, 174, 192, 193, 194, 196, 197, 198, 200, 201, 202,
		208, 209, 210, 212, 213, 214, 216, 217, 218, 195, 199, 203, 211, 215, 219, 204, 205, 206, 96, 97, 98, 100, 101, 102, 104, 105, 106, 112, 113, 114, 116, 117, 118, 120, 121, 122, 99, 103, 107, 115, 119, 123, 108, 109, 110, 224,
		225, 226, 228, 229, 230, 232, 233, 234, 240, 241, 242, 244, 245, 246, 248, 249, 250, 227, 231, 235, 243, 247, 251, 236, 237, 238, 28, 29, 30, 60, 61, 62, 92, 93, 94, 156, 157, 158, 188, 189, 190, 220, 221, 222, 31, 63, 95, 159,
		191, 223, 124, 125, 126
	};

	static constexpr uint8_t g_astc_pack_quint_n0[125] = {
		0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 16, 17, 18, 19, 20, 24, 25, 26, 27, 28, 5, 13, 21, 29, 6, 32, 33, 34, 35, 36, 40, 41, 42, 43, 44, 48, 49, 50, 51, 52, 56, 57,
		58, 59, 60, 37, 45, 53, 61, 14, 64, 65, 66, 67, 68, 72, 73, 74, 75, 76, 80, 81, 82, 83, 84, 88, 89, 90, 91, 92, 69, 77, 85, 93, 22, 96, 97, 98, 99, 100, 104,
		105, 106, 107, 108, 112, 113, 114, 115, 116, 120, 121, 122, 123, 124, 101, 109, 117, 125, 30, 102, 103, 70, 71, 38, 110, 111, 78, 79, 46, 118, 119, 86, 87, 54,
		126, 127, 94, 95, 62, 39, 47, 55, 63, 7
	};

	template<uint32_t N>
	static constexpr uint64_t astc_pack_scatter_trit(uint8_t T)
	{
		const uint64_t t = T;
		return ((t & 3ull) << N) |
			(((t >> 2) & 3ull) << (2U * N + 2U)) |
			(((t >> 4) & 1ull) << (3U * N + 4U)) |
			(((t >> 5) & 3ull) << (4U * N + 5U)) |
			(((t >> 7) & 1ull) << (5U * N + 7U));
	}

	template<uint32_t N>
	static constexpr uint32_t astc_pack_scatter_quint(uint8_t T)
	{
		const uint32_t t = T;
		return ((t & 7U) << N) |
			(((t >> 3) & 3U) << (2U * N + 3U)) |
			(((t >> 5) & 3U) << (3U * N + 5U));
	}

	template<typename T, uint32_t N>
	struct astc_pack_trit_lut_t
	{
		T m_vals[243];
	};

	template<typename T, uint32_t N>
	static constexpr astc_pack_trit_lut_t<T, N> astc_pack_build_trit_lut()
	{
		astc_pack_trit_lut_t<T, N> lut{};
		for (uint32_t i = 0; i < 243U; i++)
			lut.m_vals[i] = (T)astc_pack_scatter_trit<N>(g_astc_pack_trit_n0[i]);
		return lut;
	}

	template<typename T, uint32_t N>
	struct astc_pack_quint_lut_t
	{
		T m_vals[125];
	};

	template<typename T, uint32_t N>
	static constexpr astc_pack_quint_lut_t<T, N> astc_pack_build_quint_lut()
	{
		astc_pack_quint_lut_t<T, N> lut{};
		for (uint32_t i = 0; i < 125U; i++)
			lut.m_vals[i] = (T)astc_pack_scatter_quint<N>(g_astc_pack_quint_n0[i]);
		return lut;
	}

	// Pre-scattered trit & quint LUTs for all hot weight (and lower endpoint) ranges (~2.9 KB total).
	static constexpr astc_pack_trit_lut_t<uint16_t, 1> g_astc_pack_trit_n1 = astc_pack_build_trit_lut<uint16_t, 1>();
	static constexpr astc_pack_trit_lut_t<uint32_t, 2> g_astc_pack_trit_n2 = astc_pack_build_trit_lut<uint32_t, 2>();
	static constexpr astc_pack_trit_lut_t<uint32_t, 3> g_astc_pack_trit_n3 = astc_pack_build_trit_lut<uint32_t, 3>();
	static constexpr astc_pack_quint_lut_t<uint16_t, 1> g_astc_pack_quint_n1 = astc_pack_build_quint_lut<uint16_t, 1>();
	static constexpr astc_pack_quint_lut_t<uint16_t, 2> g_astc_pack_quint_n2 = astc_pack_build_quint_lut<uint16_t, 2>();

	// ------------------------------------------------------------------------------------------------
	// Low-level bit helpers (portable, alignment-safe, zero shift-by-64 UB)

#if !BASISD_ASTC_PACK_HAS_BITREVERSE64
	static BASISU_FORCE_INLINE uint64_t astc_pack_bswap64(uint64_t v)
	{
#if defined(_MSC_VER)
		return _byteswap_uint64(v);
#elif defined(__GNUC__) || defined(__clang__)
		return __builtin_bswap64(v);
#else
		v = ((v & 0x00000000FFFFFFFFull) << 32) | ((v & 0xFFFFFFFF00000000ull) >> 32);
		v = ((v & 0x0000FFFF0000FFFFull) << 16) | ((v & 0xFFFF0000FFFF0000ull) >> 16);
		return ((v & 0x00FF00FF00FF00FFull) << 8) | ((v & 0xFF00FF00FF00FF00ull) >> 8);
#endif
	}
#endif

	static BASISU_FORCE_INLINE uint64_t astc_pack_rev64(uint64_t v)
	{
#if BASISD_ASTC_PACK_HAS_BITREVERSE64
		return __builtin_bitreverse64(v);
#else
		v = astc_pack_bswap64(v);
		v = ((v & 0x0F0F0F0F0F0F0F0Full) << 4) | ((v & 0xF0F0F0F0F0F0F0F0ull) >> 4);
		v = ((v & 0x3333333333333333ull) << 2) | ((v & 0xCCCCCCCCCCCCCCCCull) >> 2);
		v = ((v & 0x5555555555555555ull) << 1) | ((v & 0xAAAAAAAAAAAAAAAAull) >> 1);
		return v;
#endif
	}

	static BASISU_FORCE_INLINE void astc_pack_store_le128(astc_helpers::astc_block& phys_block, uint64_t lo, uint64_t hi)
	{
		uint8_t* pDst = reinterpret_cast<uint8_t*>(&phys_block);
		memcpy(pDst, &lo, 8);
		memcpy(pDst + 8, &hi, 8);
	}

	static BASISU_FORCE_INLINE void astc_pack_acc128_or(uint64_t& lo, uint64_t& hi, uint32_t bit_pos, uint64_t v, uint32_t group_bits)
	{
		if (bit_pos < 64U)
		{
			lo |= v << bit_pos;
			if (bit_pos + group_bits > 64U)
				hi |= v >> (64U - bit_pos);
		}
		else if (bit_pos < 128U)
		{
			hi |= v << (bit_pos - 64U);
		}
	}

	// ------------------------------------------------------------------------------------------------
	// Compile-time specialized BISE trit & quint group encoders (pack from bit_pos == 0)

	template<uint32_t N>
	static BASISU_FORCE_INLINE uint64_t astc_pack_trit_group_vals(uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3, uint32_t v4)
	{
		uint32_t trits = (v0 >> N) + (v1 >> N) * 3U + (v2 >> N) * 9U + (v3 >> N) * 27U + (v4 >> N) * 81U;
		BASIST_ASSERT(trits < 243U);
		if (trits >= 243U)
			trits = 0U;

		if constexpr (N == 0U)
		{
			return (uint64_t)g_astc_pack_trit_n0[trits];
		}
		else
		{
			uint64_t scattered_T;
			if constexpr (N == 1U)
				scattered_T = g_astc_pack_trit_n1.m_vals[trits];
			else if constexpr (N == 2U)
				scattered_T = g_astc_pack_trit_n2.m_vals[trits];
			else if constexpr (N == 3U)
				scattered_T = g_astc_pack_trit_n3.m_vals[trits];
			else
				scattered_T = astc_pack_scatter_trit<N>(g_astc_pack_trit_n0[trits]);

			constexpr uint32_t k_mask = (1U << N) - 1U;
			if constexpr (N <= 4U)
			{
				const uint32_t g = (uint32_t)scattered_T |
					(v0 & k_mask) |
					((v1 & k_mask) << (N + 2U)) |
					((v2 & k_mask) << (2U * N + 4U)) |
					((v3 & k_mask) << (3U * N + 5U)) |
					((v4 & k_mask) << (4U * N + 7U));
				return (uint64_t)g;
			}
			else
			{
				return scattered_T |
					(uint64_t)(v0 & k_mask) |
					((uint64_t)(v1 & k_mask) << (N + 2U)) |
					((uint64_t)(v2 & k_mask) << (2U * N + 4U)) |
					((uint64_t)(v3 & k_mask) << (3U * N + 5U)) |
					((uint64_t)(v4 & k_mask) << (4U * N + 7U));
			}
		}
	}

	template<uint32_t N>
	static BASISU_FORCE_INLINE void astc_pack_encode_bise_trits(uint64_t& lo, uint64_t& hi, const uint8_t* pVals, uint32_t count)
	{
		constexpr uint32_t G = 5U * N + 8U;
		constexpr uint32_t k_max_lo = 64U / G;

		const uint32_t num_full = count / 5U;
		const uint32_t rem = count - num_full * 5U;
		const uint32_t lo_full = (num_full < k_max_lo) ? num_full : k_max_lo;

		uint64_t l = 0, h = 0;
		uint32_t bit_pos = 0;
		uint32_t idx = 0;

		for (uint32_t g = 0; g < lo_full; g++, idx += 5U, bit_pos += G)
		{
			l |= astc_pack_trit_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2], pVals[idx + 3], pVals[idx + 4]) << bit_pos;
		}

		if (lo_full < num_full)
		{
			if constexpr ((64U % G) != 0U)
			{
				constexpr uint32_t k_straddle = k_max_lo * G;
				const uint64_t v = astc_pack_trit_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2], pVals[idx + 3], pVals[idx + 4]);
				l |= v << k_straddle;
				h |= v >> (64U - k_straddle);
				idx += 5U;
				bit_pos = k_straddle + G;
				for (uint32_t g = k_max_lo + 1U; g < num_full; g++, idx += 5U, bit_pos += G)
				{
					if (bit_pos < 128U)
						h |= astc_pack_trit_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2], pVals[idx + 3], pVals[idx + 4]) << (bit_pos - 64U);
				}
			}
			else
			{
				for (uint32_t g = k_max_lo; g < num_full; g++, idx += 5U, bit_pos += G)
				{
					if (bit_pos < 128U)
						h |= astc_pack_trit_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2], pVals[idx + 3], pVals[idx + 4]) << (bit_pos - 64U);
				}
			}
		}

		// Partial last group: read ONLY exact rem bytes (never OOB or stale tail!)
		if (rem)
		{
			const uint32_t v0 = pVals[idx];
			const uint32_t v1 = (rem > 1U) ? pVals[idx + 1] : 0U;
			const uint32_t v2 = (rem > 2U) ? pVals[idx + 2] : 0U;
			const uint32_t v3 = (rem > 3U) ? pVals[idx + 3] : 0U;
			const uint64_t v = astc_pack_trit_group_vals<N>(v0, v1, v2, v3, 0U);
			astc_pack_acc128_or(l, h, bit_pos, v, G);
		}

		lo = l;
		hi = h;
	}

	template<uint32_t N>
	static BASISU_FORCE_INLINE uint64_t astc_pack_quint_group_vals(uint32_t v0, uint32_t v1, uint32_t v2)
	{
		uint32_t quints = (v0 >> N) + (v1 >> N) * 5U + (v2 >> N) * 25U;
		BASIST_ASSERT(quints < 125U);
		if (quints >= 125U)
			quints = 0U;

		if constexpr (N == 0U)
		{
			return (uint64_t)g_astc_pack_quint_n0[quints];
		}
		else
		{
			uint32_t scattered_T;
			if constexpr (N == 1U)
				scattered_T = g_astc_pack_quint_n1.m_vals[quints];
			else if constexpr (N == 2U)
				scattered_T = g_astc_pack_quint_n2.m_vals[quints];
			else
				scattered_T = astc_pack_scatter_quint<N>(g_astc_pack_quint_n0[quints]);

			constexpr uint32_t k_mask = (1U << N) - 1U;
			const uint32_t g = scattered_T |
				(v0 & k_mask) |
				((v1 & k_mask) << (N + 3U)) |
				((v2 & k_mask) << (2U * N + 5U));
			return (uint64_t)g;
		}
	}

	template<uint32_t N>
	static BASISU_FORCE_INLINE void astc_pack_encode_bise_quints(uint64_t& lo, uint64_t& hi, const uint8_t* pVals, uint32_t count)
	{
		constexpr uint32_t G = 3U * N + 7U;
		constexpr uint32_t k_max_lo = 64U / G;

		const uint32_t num_full = count / 3U;
		const uint32_t rem = count - num_full * 3U;
		const uint32_t lo_full = (num_full < k_max_lo) ? num_full : k_max_lo;

		uint64_t l = 0, h = 0;
		uint32_t bit_pos = 0;
		uint32_t idx = 0;

		for (uint32_t g = 0; g < lo_full; g++, idx += 3U, bit_pos += G)
		{
			l |= astc_pack_quint_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2]) << bit_pos;
		}

		if (lo_full < num_full)
		{
			if constexpr ((64U % G) != 0U)
			{
				constexpr uint32_t k_straddle = k_max_lo * G;
				const uint64_t v = astc_pack_quint_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2]);
				l |= v << k_straddle;
				h |= v >> (64U - k_straddle);
				idx += 3U;
				bit_pos = k_straddle + G;
				for (uint32_t g = k_max_lo + 1U; g < num_full; g++, idx += 3U, bit_pos += G)
				{
					if (bit_pos < 128U)
						h |= astc_pack_quint_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2]) << (bit_pos - 64U);
				}
			}
			else
			{
				for (uint32_t g = k_max_lo; g < num_full; g++, idx += 3U, bit_pos += G)
				{
					if (bit_pos < 128U)
						h |= astc_pack_quint_group_vals<N>(pVals[idx], pVals[idx + 1], pVals[idx + 2]) << (bit_pos - 64U);
				}
			}
		}

		// Partial last group: read ONLY exact rem bytes (never OOB or stale tail!)
		if (rem)
		{
			const uint32_t v0 = pVals[idx];
			const uint32_t v1 = (rem > 1U) ? pVals[idx + 1] : 0U;
			const uint64_t v = astc_pack_quint_group_vals<N>(v0, v1, 0U);
			astc_pack_acc128_or(l, h, bit_pos, v, G);
		}

		lo = l;
		hi = h;
	}

	// Unrolled 4-at-a-time pure-bits packer (compile-time N in {3, 5, 6, 7}; strictly reads pVals[0..count-1]).
	template<uint32_t N>
	static BASISU_FORCE_INLINE void astc_pack_encode_bise_bits_4x(uint64_t& lo, uint64_t& hi, const uint8_t* pVals, uint32_t count)
	{
		constexpr uint32_t G = 4U * N;
		constexpr uint32_t k_max_lo = 64U / G;
		constexpr uint32_t k_mask = (1U << N) - 1U;

		const uint32_t num_full = count >> 2;
		const uint32_t lo_full = (num_full < k_max_lo) ? num_full : k_max_lo;

		uint64_t l = 0, h = 0;
		uint32_t bit_pos = 0;
		uint32_t idx = 0;

		for (uint32_t g = 0; g < lo_full; g++, idx += 4U, bit_pos += G)
		{
			const uint64_t v = (uint64_t)(pVals[idx] & k_mask) | ((uint64_t)(pVals[idx + 1] & k_mask) << N) |
				((uint64_t)(pVals[idx + 2] & k_mask) << (2U * N)) | ((uint64_t)(pVals[idx + 3] & k_mask) << (3U * N));
			l |= v << bit_pos;
		}

		if (lo_full < num_full)
		{
			if constexpr ((64U % G) != 0U)
			{
				constexpr uint32_t k_straddle = k_max_lo * G;
				const uint64_t v = (uint64_t)(pVals[idx] & k_mask) | ((uint64_t)(pVals[idx + 1] & k_mask) << N) |
					((uint64_t)(pVals[idx + 2] & k_mask) << (2U * N)) | ((uint64_t)(pVals[idx + 3] & k_mask) << (3U * N));
				l |= v << k_straddle;
				h |= v >> (64U - k_straddle);
				idx += 4U;
				bit_pos = k_straddle + G;
				for (uint32_t g = k_max_lo + 1U; g < num_full; g++, idx += 4U, bit_pos += G)
				{
					if (bit_pos < 128U)
					{
						const uint64_t v2 = (uint64_t)(pVals[idx] & k_mask) | ((uint64_t)(pVals[idx + 1] & k_mask) << N) |
							((uint64_t)(pVals[idx + 2] & k_mask) << (2U * N)) | ((uint64_t)(pVals[idx + 3] & k_mask) << (3U * N));
						h |= v2 << (bit_pos - 64U);
					}
				}
			}
			else
			{
				for (uint32_t g = k_max_lo; g < num_full; g++, idx += 4U, bit_pos += G)
				{
					if (bit_pos < 128U)
					{
						const uint64_t v2 = (uint64_t)(pVals[idx] & k_mask) | ((uint64_t)(pVals[idx + 1] & k_mask) << N) |
							((uint64_t)(pVals[idx + 2] & k_mask) << (2U * N)) | ((uint64_t)(pVals[idx + 3] & k_mask) << (3U * N));
						h |= v2 << (bit_pos - 64U);
					}
				}
			}
		}

		for (uint32_t i = idx; i < count; i++, bit_pos += N)
		{
			astc_pack_acc128_or(l, h, bit_pos, (uint64_t)(pVals[i] & k_mask), N);
		}

		lo = l;
		hi = h;
	}

	// ------------------------------------------------------------------------------------------------
	// SWAR pure-bits weight packers (n = 1, 2, 4; pWeights is log_astc_block::m_weights[64], count <= 64/48/24)

	static BASISU_FORCE_INLINE void astc_pack_weights_n1_swar(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASSERT((count >= 1U) && (count <= 64U));
		uint64_t lo = 0;
		for (uint32_t i = 0; i < count; i += 8U)
		{
			uint64_t x;
			memcpy(&x, pWeights + i, 8);
			const uint32_t rem = count - i;
			const uint64_t mask = (rem < 8U) ? (0x0101010101010101ull >> ((8U - rem) * 8U)) : 0x0101010101010101ull;
			x &= mask;
			const uint64_t byte_bits = (x * 0x0102040810204080ull) >> 56;
			lo |= byte_bits << i;
		}
		weight_lo = lo;
		weight_hi = 0;
	}

	static BASISU_FORCE_INLINE uint64_t astc_pack_swar8_n2(uint64_t x)
	{
		x = (x | (x >> 6)) & 0x000F000F000F000Full;
		x = (x | (x >> 12)) & 0x000000FF000000FFull;
		return (x | (x >> 24)) & 0xFFFFull;
	}

	static BASISU_FORCE_INLINE void astc_pack_weights_n2_swar(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASSERT((count >= 1U) && (count <= 48U));
		uint64_t lo = 0, hi = 0;
		for (uint32_t i = 0; i < count; i += 8U)
		{
			uint64_t x;
			memcpy(&x, pWeights + i, 8);
			const uint32_t rem = count - i;
			const uint64_t mask = (rem < 8U) ? (0x0303030303030303ull >> ((8U - rem) * 8U)) : 0x0303030303030303ull;
			const uint64_t packed16 = astc_pack_swar8_n2(x & mask);
			const uint32_t bit_pos = i * 2U;
			if (bit_pos < 64U)
				lo |= packed16 << bit_pos;
			else
				hi |= packed16 << (bit_pos - 64U);
		}
		weight_lo = lo;
		weight_hi = hi;
	}

	static BASISU_FORCE_INLINE uint64_t astc_pack_swar8_n4(uint64_t x)
	{
		x = (x | (x >> 4)) & 0x00FF00FF00FF00FFull;
		x = (x | (x >> 8)) & 0x0000FFFF0000FFFFull;
		return (x | (x >> 16)) & 0xFFFFFFFFull;
	}

	static BASISU_FORCE_INLINE void astc_pack_weights_n4_swar(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASSERT((count >= 1U) && (count <= 24U));
		uint64_t lo = 0, hi = 0;
		for (uint32_t i = 0; i < count; i += 8U)
		{
			uint64_t x;
			memcpy(&x, pWeights + i, 8);
			const uint32_t rem = count - i;
			const uint64_t mask = (rem < 8U) ? (0x0F0F0F0F0F0F0F0Full >> ((8U - rem) * 8U)) : 0x0F0F0F0F0F0F0F0Full;
			const uint64_t packed32 = astc_pack_swar8_n4(x & mask);
			const uint32_t bit_pos = i * 4U;
			if (bit_pos < 64U)
				lo |= packed32 << bit_pos;
			else
				hi |= packed32 << (bit_pos - 64U);
		}
		weight_lo = lo;
		weight_hi = hi;
	}

	// Endpoint pure-bits n=4 (strictly respects m_endpoints[18] buffer bound: never reads past pVals[count - 1]!)
	static BASISU_FORCE_INLINE void astc_pack_endpoints_n4(uint64_t& ep_lo, uint64_t& ep_hi, const uint8_t* pVals, uint32_t count)
	{
		uint64_t lo = 0, hi = 0;
		if (count >= 8U)
		{
			uint64_t x0;
			memcpy(&x0, pVals, 8);
			lo = astc_pack_swar8_n4(x0 & 0x0F0F0F0F0F0F0F0Full);
			if (count >= 16U)
			{
				uint64_t x1;
				memcpy(&x1, pVals + 8, 8);
				lo |= astc_pack_swar8_n4(x1 & 0x0F0F0F0F0F0F0F0Full) << 32;
				for (uint32_t i = 16U; i < count; i++)
					hi |= (uint64_t)(pVals[i] & 0x0FU) << ((i - 16U) * 4U);
			}
			else
			{
				for (uint32_t i = 8U; i < count; i++)
					lo |= (uint64_t)(pVals[i] & 0x0FU) << (i * 4U);
			}
		}
		else
		{
			for (uint32_t i = 0; i < count; i++)
				lo |= (uint64_t)(pVals[i] & 0x0FU) << (i * 4U);
		}
		ep_lo = lo;
		ep_hi = hi;
	}

	// Endpoint pure-bits n=8 (strictly respects m_endpoints[18] buffer bound)
	static BASISU_FORCE_INLINE void astc_pack_endpoints_n8(uint64_t& ep_lo, uint64_t& ep_hi, const uint8_t* pVals, uint32_t count)
	{
		uint64_t lo = 0, hi = 0;
		const uint32_t n = (count <= 16U) ? count : 16U;
		if (n >= 8U)
		{
			memcpy(&lo, pVals, 8);
			const uint32_t hi_bytes = n - 8U;
			if (hi_bytes > 0U)
				memcpy(&hi, pVals + 8, hi_bytes);
		}
		else if (n > 0U)
		{
			memcpy(&lo, pVals, n);
		}
		ep_lo = lo;
		ep_hi = hi;
	}

	// ------------------------------------------------------------------------------------------------
	// Shared endpoint & header packing (used by both scalar and SIMD block packers)

	static BASISU_FORCE_INLINE void astc_pack_endpoints(uint64_t& ep_lo, uint64_t& ep_hi, const uint8_t* pEndpoints, uint32_t count, uint32_t range)
	{
		switch (range)
		{
		case 4:  astc_pack_encode_bise_trits<1>(ep_lo, ep_hi, pEndpoints, count); break;
		case 5:  astc_pack_encode_bise_bits_4x<3>(ep_lo, ep_hi, pEndpoints, count); break;
		case 6:  astc_pack_encode_bise_quints<1>(ep_lo, ep_hi, pEndpoints, count); break;
		case 7:  astc_pack_encode_bise_trits<2>(ep_lo, ep_hi, pEndpoints, count); break;
		case 8:  astc_pack_endpoints_n4(ep_lo, ep_hi, pEndpoints, count); break;
		case 9:  astc_pack_encode_bise_quints<2>(ep_lo, ep_hi, pEndpoints, count); break;
		case 10: astc_pack_encode_bise_trits<3>(ep_lo, ep_hi, pEndpoints, count); break;
		case 11: astc_pack_encode_bise_bits_4x<5>(ep_lo, ep_hi, pEndpoints, count); break;
		case 12: astc_pack_encode_bise_quints<3>(ep_lo, ep_hi, pEndpoints, count); break;
		case 13: astc_pack_encode_bise_trits<4>(ep_lo, ep_hi, pEndpoints, count); break;
		case 14: astc_pack_encode_bise_bits_4x<6>(ep_lo, ep_hi, pEndpoints, count); break;
		case 15: astc_pack_encode_bise_quints<4>(ep_lo, ep_hi, pEndpoints, count); break;
		case 16: astc_pack_encode_bise_trits<5>(ep_lo, ep_hi, pEndpoints, count); break;
		case 17: astc_pack_encode_bise_bits_4x<7>(ep_lo, ep_hi, pEndpoints, count); break;
		case 18: astc_pack_encode_bise_quints<5>(ep_lo, ep_hi, pEndpoints, count); break;
		case 19: astc_pack_encode_bise_trits<6>(ep_lo, ep_hi, pEndpoints, count); break;
		case 20: astc_pack_endpoints_n8(ep_lo, ep_hi, pEndpoints, count); break;
		default: ep_lo = 0; ep_hi = 0; break;
		}
	}

	// Validates config + builds header, dual-plane CCS, and packed endpoints in (lo, hi).
	// Returns false (after zeroing phys_block) if the block config is invalid.
	static BASISU_FORCE_INLINE bool astc_pack_header_and_endpoints(
		astc_helpers::astc_block& phys_block,
		const astc_helpers::log_astc_block& log_block,
		uint64_t& out_lo,
		uint64_t& out_hi,
		uint32_t& out_total_grid_weights,
		uint32_t& out_weight_range)
	{
		const uint32_t W = log_block.m_grid_width;
		const uint32_t H = log_block.m_grid_height;
		const uint32_t weight_range = log_block.m_weight_ise_range;
		const uint32_t dual_plane = log_block.m_dual_plane ? 1U : 0U;

		if ((W > 12U) || (H > 12U) || (weight_range > astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		const uint32_t entry = g_astc_pack_grid_cfg.m_entries[(W << 4) | H];
		const uint32_t P = (weight_range >= 6U) ? 1U : 0U;
		const uint32_t Dp_P = (dual_plane << 1) | P;
		if (!(entry & 0x1000U) || ((entry & 0x2000U) && (Dp_P != 0U)))
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		const uint32_t total_grid_weights = (W * H) << dual_plane;
		if ((total_grid_weights == 0U) || (total_grid_weights > astc_helpers::MAX_GRID_WEIGHTS))
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		const uint32_t total_weight_bits = g_astc_pack_weight_ise_bits.m_bits[weight_range][total_grid_weights];
		if ((total_weight_bits < 24U) || (total_weight_bits > 96U))
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		const uint32_t num_parts = log_block.m_num_partitions;
		const uint32_t cem = log_block.m_color_endpoint_modes[0];
		const uint32_t ep_range = log_block.m_endpoint_ise_range;
		const uint32_t total_cem_vals = num_parts * (2U + 2U * (cem >> 2));

		if ((num_parts < 1U) || (num_parts > astc_helpers::MAX_PARTITIONS) ||
			(dual_plane && (num_parts > astc_helpers::MAX_DUAL_PLANE_PARTITIONS)) ||
			(cem > 15U) || (total_cem_vals > astc_helpers::MAX_ENDPOINT_VALS) ||
			(ep_range < astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE) ||
			(ep_range > astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE) ||
			(log_block.m_color_component_selector > 3U))
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		const uint32_t p_type = (entry >> 11) & 1U;
		const uint32_t config_bits = (entry & 0x7FFU) | g_astc_pack_p_bits.m_bits[p_type][weight_range] | (dual_plane << 10);

		uint64_t lo = (uint64_t)config_bits | ((uint64_t)(num_parts - 1U) << 11);
		uint64_t hi = 0;

		uint32_t ep_bit_pos;
		if (num_parts > 1U)
		{
			if (log_block.m_partition_id >= astc_helpers::NUM_PARTITION_PATTERNS)
			{
				memset(&phys_block, 0, sizeof(phys_block));
				return false;
			}
			lo |= ((uint64_t)log_block.m_partition_id << 13) | ((uint64_t)cem << 25);
			ep_bit_pos = 29U;
		}
		else
		{
			if (log_block.m_partition_id != 0U)
			{
				memset(&phys_block, 0, sizeof(phys_block));
				return false;
			}
			lo |= (uint64_t)cem << 13;
			ep_bit_pos = 17U;
		}

		// Verify 128-bit budget & exact ASTC-inferred maximum endpoint ISE range in O(1) (matches pack_astc_block).
		const int32_t num_remaining_bits = 128 - (int32_t)ep_bit_pos - (int32_t)(dual_plane << 1) - (int32_t)total_weight_bits;
		if (num_remaining_bits < 0)
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		const uint32_t ep_bits = g_astc_pack_ep_ise_bits.m_bits[ep_range - 4U][total_cem_vals];
		if ((ep_bits > (uint32_t)num_remaining_bits) ||
			((ep_range < 20U) && (g_astc_pack_ep_ise_bits.m_bits[ep_range - 3U][total_cem_vals] <= (uint32_t)num_remaining_bits)))
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

		if (dual_plane)
		{
			// total_weight_bits is in [24..96], so ccs_pos is in [30..102].
			// Explicitly handle ccs_pos == 63 (total_weight_bits == 63) straddling bit 63/64.
			const uint32_t ccs_pos = 126U - total_weight_bits;
			const uint64_t ccs = (uint64_t)(log_block.m_color_component_selector & 3U);
			if (ccs_pos < 64U)
			{
				lo |= ccs << ccs_pos;
				hi |= ccs >> (64U - ccs_pos);
			}
			else
			{
				hi |= ccs << (ccs_pos - 64U);
			}
		}

		uint64_t ep_lo = 0, ep_hi = 0;
		astc_pack_endpoints(ep_lo, ep_hi, log_block.m_endpoints, total_cem_vals, ep_range);

		// ep_bit_pos is always 17 or 29 (strictly in [1..63], zero shift-by-64 UB).
		lo |= ep_lo << ep_bit_pos;
		hi |= (ep_lo >> (64U - ep_bit_pos)) | (ep_hi << ep_bit_pos);

		out_lo = lo;
		out_hi = hi;
		out_total_grid_weights = total_grid_weights;
		out_weight_range = weight_range;
		return true;
	}

	// Scalar weight BISE packer (also called by SIMD paths for non-power-of-2 ranges).
	static BASISU_FORCE_INLINE void astc_pack_weights_scalar(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count, uint32_t weight_range)
	{
		switch (weight_range)
		{
		case 0:  astc_pack_weights_n1_swar(weight_lo, weight_hi, pWeights, count); break;
		case 1:  astc_pack_encode_bise_trits<0>(weight_lo, weight_hi, pWeights, count); break;
		case 2:  astc_pack_weights_n2_swar(weight_lo, weight_hi, pWeights, count); break;
		case 3:  astc_pack_encode_bise_quints<0>(weight_lo, weight_hi, pWeights, count); break;
		case 4:  astc_pack_encode_bise_trits<1>(weight_lo, weight_hi, pWeights, count); break;
		case 5:  astc_pack_encode_bise_bits_4x<3>(weight_lo, weight_hi, pWeights, count); break;
		case 6:  astc_pack_encode_bise_quints<1>(weight_lo, weight_hi, pWeights, count); break;
		case 7:  astc_pack_encode_bise_trits<2>(weight_lo, weight_hi, pWeights, count); break;
		case 8:  astc_pack_weights_n4_swar(weight_lo, weight_hi, pWeights, count); break;
		case 9:  astc_pack_encode_bise_quints<2>(weight_lo, weight_hi, pWeights, count); break;
		case 10: astc_pack_encode_bise_trits<3>(weight_lo, weight_hi, pWeights, count); break;
		case 11: astc_pack_encode_bise_bits_4x<5>(weight_lo, weight_hi, pWeights, count); break;
		default: weight_lo = 0; weight_hi = 0; break;
		}
	}

	static bool astc_pack_block_xuastc_ldr_scalar(astc_helpers::astc_block& phys_block, const astc_helpers::log_astc_block& log_block)
	{
		uint64_t lo, hi;
		uint32_t total_grid_weights, weight_range;
		if (!astc_pack_header_and_endpoints(phys_block, log_block, lo, hi, total_grid_weights, weight_range))
			return false;

		uint64_t weight_lo = 0, weight_hi = 0;
		astc_pack_weights_scalar(weight_lo, weight_hi, log_block.m_weights, total_grid_weights, weight_range);

		if (weight_hi)
			lo |= astc_pack_rev64(weight_hi);
		hi |= astc_pack_rev64(weight_lo);

		astc_pack_store_le128(phys_block, lo, hi);
		return true;
	}

	// ------------------------------------------------------------------------------------------------
	// Optional SIMD backend includes (single-inclusion safe for combine.py)

#if BASISD_TRANSCODER_SIMD
#ifndef BASISD_ASTC_PACK_NOINLINE
#if defined(_MSC_VER)
#define BASISD_ASTC_PACK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define BASISD_ASTC_PACK_NOINLINE __attribute__((noinline))
#else
#define BASISD_ASTC_PACK_NOINLINE
#endif
#endif

#if BASISD_TRANSCODER_SSE
#include "basisu_astc_pack_sse41.inl"
#elif BASISD_TRANSCODER_NEON
#include "basisu_astc_pack_neon.inl"
#endif

#undef BASISD_ASTC_PACK_NOINLINE
#endif

	// ------------------------------------------------------------------------------------------------
	// Runtime dispatcher (honors g_transcoder_use_simd; Debug cross-checks vs astc_helpers::pack_astc_block)

	bool astc_pack_block_xuastc_ldr(astc_helpers::astc_block& phys_block, const astc_helpers::log_astc_block& log_block)
	{
		if (log_block.m_error_flag)
		{
			memset(&phys_block, 0, sizeof(phys_block));
			return false;
		}

#if BASISD_IS_BIG_ENDIAN || (defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__))
		return astc_helpers::pack_astc_block(phys_block, log_block);
#else
		if (log_block.m_solid_color_flag_ldr)
		{
			const uint64_t lo = 0xFFFFFFFFFFFFFDFCull;
			const uint64_t hi = (uint64_t)log_block.m_solid_color[0] |
				((uint64_t)log_block.m_solid_color[1] << 16) |
				((uint64_t)log_block.m_solid_color[2] << 32) |
				((uint64_t)log_block.m_solid_color[3] << 48);
			astc_pack_store_le128(phys_block, lo, hi);
#if BASISU_DEBUG_CHECKS
			astc_helpers::astc_block check_block;
			const bool check_status = astc_helpers::pack_astc_block(check_block, log_block);
			BASIST_ASSERT(check_status);
			BASIST_ASSERT(memcmp(&check_block, &phys_block, sizeof(phys_block)) == 0);
			BASISU_NOTE_UNUSED(check_status);
#endif
			return true;
		}

		// Delegate non-XUASTC-LDR features (HDR void-extent, suboptimal CEM, heterogeneous partition CEMs) to reference packer
		// so direct callers/fuzzers maintain 100% Release/Debug/endian parity with astc_helpers::pack_astc_block().
		if (log_block.m_solid_color_flag_hdr || log_block.m_uses_suboptimal_cem_encoding)
		{
			if (!astc_helpers::pack_astc_block(phys_block, log_block))
			{
				memset(&phys_block, 0, sizeof(phys_block));
				return false;
			}
			return true;
		}

		if ((log_block.m_num_partitions > 1U) && (log_block.m_num_partitions <= astc_helpers::MAX_PARTITIONS))
		{
			const uint8_t cem0 = log_block.m_color_endpoint_modes[0];
			for (uint32_t i = 1U; i < log_block.m_num_partitions; i++)
			{
				if (log_block.m_color_endpoint_modes[i] != cem0)
				{
					if (!astc_helpers::pack_astc_block(phys_block, log_block))
					{
						memset(&phys_block, 0, sizeof(phys_block));
						return false;
					}
					return true;
				}
			}
		}

		bool status;
#if BASISD_TRANSCODER_SSE41
		if (g_transcoder_use_simd)
			status = astc_pack_block_xuastc_ldr_sse41(phys_block, log_block);
		else
			status = astc_pack_block_xuastc_ldr_scalar(phys_block, log_block);
#elif BASISD_TRANSCODER_WASM_SIMD
		if (g_transcoder_use_simd)
			status = astc_pack_block_xuastc_ldr_wasm_simd(phys_block, log_block);
		else
			status = astc_pack_block_xuastc_ldr_scalar(phys_block, log_block);
#elif BASISD_TRANSCODER_NEON
		if (g_transcoder_use_simd)
			status = astc_pack_block_xuastc_ldr_neon(phys_block, log_block);
		else
			status = astc_pack_block_xuastc_ldr_scalar(phys_block, log_block);
#else
		status = astc_pack_block_xuastc_ldr_scalar(phys_block, log_block);
#endif

#if BASISU_DEBUG_CHECKS
		{
			astc_helpers::astc_block check_block;
			const bool check_status = astc_helpers::pack_astc_block(check_block, log_block);
			BASIST_ASSERT(status == check_status);
			if (status && check_status)
			{
				BASIST_ASSERT(memcmp(&check_block, &phys_block, sizeof(phys_block)) == 0);
			}
			else
			{
				static const uint8_t s_zero[16] = { 0 };
				BASIST_ASSERT(memcmp(&phys_block, s_zero, sizeof(phys_block)) == 0);
				BASISU_NOTE_UNUSED(s_zero);
			}
		}
#endif

		return status;
#endif
	}

#undef BASISD_ASTC_PACK_HAS_BITREVERSE64
