// File: basisu_astc_ldr_lzrdo.inl - plain ASTC LDR output and the ASTC LDR LZ-RDO stage.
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
// Included by basisu_astc_ldr_encode.cpp (inside namespace basisu::astc_ldr, right after basisu_astc_ldr_lrdo.inl, before compress_image()).
//
// compress_image() calls compress_image_plain_astc() when astc_ldr_encode_config::m_plain_astc_output is set (plain ASTC LDR 4x4-12x12 output):
// right after the encode + SCD stage, instead of the XUASTC LDR supercompressor. The XUASTC supercompressor changes no block for plain ASTC (no DCT,
// lossless RUN/endpoint prediction), so its coded blocks were always the chosen candidates; plain ASTC now gets them
// directly, without building a XUASTC stream nobody reads.
//
// m_rdo_level > 0 (and LRDO compiled in): the LZ-RDO stage rewrites the chosen blocks so the packed ASTC level compresses smaller with Zstd (KTX2
// supercompression), reusing the shared LRDO metric code (lrdo::: tuning, colour spaces, activity lambdas, deblocking-aware distortion + seam term,
// gradient guard). Per block: candidates -> validity gate -> J = dweight * D + lambda * R -> min J (ties: today's block).
// Step 2 of the plan, mirroring XUASTC LRDO's select_block(): candidates (a) whole blocks (the encoder's candidates, copies of the left/up/up-left/
// up-right and recent emitted blocks, solid), (b) a neighbour's config+endpoints with refit weights, (c) a neighbour's config+weights with refit
// endpoints. Rate model (step 3): R2, Zstd-like (adaptive order-0 Huffman-like literal costs with a raw floor; literal-length / match-length / offset
// codes with their extra bits, code costs adapted from Zstd's predefined distributions; Zstd's three repeat offsets with its update rules; matches
// continuing across blocks; an optimal parse of each block's 16 bytes). R1 (step 2, ERT-style: flat literals, rough match costs) stays selectable
// with cRateModel for A/B. Fixed strips of block rows run on the job pool, each with its own reconstruction (lrdo::stripe_state) and LZ model; the
// strips depend only on the level size, so the output doesn't depend on the thread count.
// Step 4: the strip count mirrors XUASTC LDR's stripe count (a handful, <= 8 by default); an exact seam pass (effort 6+) re-codes each later strip's
// first rows with its predecessor's final bytes as LZ history; candidates add a neighbour's config with a fresh fit (lrdo::refit_config()), and snapping
// (endpoint / weight value prefixes copied from a neighbour or recent block, so a byte run matches it) on the best candidates.
// Full ASTC candidates (astc_ldr_encode_config::m_lz_rdo_full_cands = basis_compressor_params::m_astc_lzrdo_full_cands, default on; active only when astcg
// is among the selected encoders): astcg's full 2D ASTC LDR block for each block is offered as one more whole-block candidate (lzrdo::cFullCandsK), so
// the output can contain blocks outside the XUASTC LDR subset (e.g. 4 partitions, mixed CEMs). "Subset" here = astcg::find_xuastc_trial_mode_index()
// >= -1 plus the canonical-seed check. Full blocks are used only whole (as candidates and as whole-block copy sources for later blocks), never refit,
// snapped or config-reused. Seam rule: with no deblocking at all (no SCD pass and no transcoder deblocking filter) the seam penalty is off
// (m_seam_weight = 0); with deblocking it stays. XUASTC LDR LRDO is unchanged by both.

// Copies a vector2D without aborting on out of memory (vector2D's copy constructor/assignment call container_abort() on failure). False on failure.
template<typename T>
static bool plain_astc_try_copy(vector2D<T>& dst, const vector2D<T>& src)
{
	dst.clear();
	if (!dst.try_resize(src.get_width(), src.get_height()))
		return false;
	for (size_t i = 0; i < src.size(); i++)
		dst[i] = src[i];
	return true;
}

// The same for a basisu::vector of bytes (inline: unused when LRDO is compiled out).
static inline bool plain_astc_try_copy(basisu::vector<uint8_t>& dst, const basisu::vector<uint8_t>& src)
{
	dst.clear();
	if (!dst.try_resize(src.size()))
		return false;
	if (src.size())
		memcpy(dst.data(), src.data(), src.size());
	return true;
}

// Copies each block's chosen candidate (the one the XUASTC supercompressor would code at LRDO level 0) into coded_blocks. False on out of memory.
static bool plain_astc_copy_chosen_blocks(const ldr_astc_block_encode_image_output& enc_out, uint32_t num_blocks_x, uint32_t num_blocks_y,
	vector2D<astc_helpers::log_astc_block>& coded_blocks)
{
	if (!coded_blocks.try_resize(num_blocks_x, num_blocks_y))
		return false;

	for (uint32_t by = 0; by < num_blocks_y; by++)
	{
		for (uint32_t bx = 0; bx < num_blocks_x; bx++)
		{
			const auto& blk_info = enc_out.m_image_block_info(bx, by);
			BASISU_ASSERT(blk_info.m_packed_out_block_index < blk_info.m_out_blocks.size());

			coded_blocks(bx, by) = blk_info.m_out_blocks[blk_info.m_packed_out_block_index].m_log_blk;
		}
	}
	return true;
}

#if BASISU_SUPPORT_XUASTC_LDR_LRDO
namespace lzrdo
{
	// ------------------------------------------------------------------------------------------------------------------------
	// Constants (internal; no CLI options)
	// The Zstd level the rate model assumes (its min match and window) is astc_ldr_encode_config::m_lz_rdo_zstd_level: basis_compressor sets it to
	// basis_compressor_params::m_lz_rdo_zstd_level when that is >= 0 (basisu_pack: its own KTX2 Zstd level), else to the file's level
	// (m_ktx2_zstd_supercompression_level, -ktx2_zstandard_level) for Zstd-supercompressed KTX2, else to 6 (the default level; the stage still runs, as
	// the user may compress the output later with Zstd or Deflate). BASISU_ASTC_LZRDO_ZSTD_LEVEL overrides it at
	// build time (experiments only: a model level that differs from the file's level).
	static inline int get_model_zstd_level(const astc_ldr_encode_config& cfg)
	{
#ifdef BASISU_ASTC_LZRDO_ZSTD_LEVEL
		BASISU_NOTE_UNUSED(cfg);
		return BASISU_ASTC_LZRDO_ZSTD_LEVEL;
#else
		return cfg.m_lz_rdo_zstd_level;
#endif
	}
	// The rate model: 2 = R2 (Zstd-like, the default), 1 = R1 (step 2's ERT-style model, kept for A/B). The BASISU_ASTC_LZRDO_* macros below are
	// build-time overrides for experiments only (calibration and strip studies); they're not options.
#ifdef BASISU_ASTC_LZRDO_RATE_MODEL
	const uint32_t cRateModel = BASISU_ASTC_LZRDO_RATE_MODEL;
#else
	const uint32_t cRateModel = 2;
#endif
	static_assert((cRateModel == 1) || (cRateModel == 2), "cRateModel: 1 or 2");
	// LZ bits -> J: multiplies lrdo's per-block lambda (Q4). R1 keeps 1 (step 2's mapping). R2: 1 as calibrated in step 3 (R2's modeled bits track
	// real Zstd 6 bits: total ratio 0.97-0.99, marginal slope 1.00-1.09 modeled bits per real bit, so lambda prices real Zstd bits as LRDO's lambda
	// prices its coder's bits; multipliers 0.7/1.4 only moved along the RD curve).
	const float cLambdaMultR1 = 1.0f;
#ifdef BASISU_ASTC_LZRDO_LAMBDA_MULT
	const float cLambdaMultR2 = (float)(BASISU_ASTC_LZRDO_LAMBDA_MULT);
#else
	const float cLambdaMultR2 = 1.0f;
#endif
#ifdef BASISU_ASTC_LZRDO_MIN_STRIP_BLOCKS
	const uint32_t cMinStripBlocks = BASISU_ASTC_LZRDO_MIN_STRIP_BLOCKS;
#else
	const uint32_t cMinStripBlocks = 8192;		// strips: >= this many blocks (128 KB of ASTC) ...
#endif
	const uint32_t cMinStripRows = 8;			// ... and >= this many block rows (step 3 rule; step 3: larger strips compress better)
	// The strip rule: 1 = XUASTC LDR's stripe count (default, step 4; lz_calc_num_strips(): a handful of strips, at most m_max_stripes = 8 by default),
	// 0 = step 3's rule (strips of >= cMinStripBlocks blocks and >= cMinStripRows rows: dozens on large levels). Both depend only on the level size
	// (and the XUASTC stripe options), never on the thread count.
#ifdef BASISU_ASTC_LZRDO_STRIP_RULE
	const uint32_t cStripRule = BASISU_ASTC_LZRDO_STRIP_RULE;
#else
	const uint32_t cStripRule = 1;
#endif
	// A strip's LZ model can start with up to this many baseline (today's) bytes preceding the strip. R2: none (step 3 strip study: warming up with
	// today's bytes made later blocks match bytes the previous strip no longer emits; a cold model gave better RD points at every block size and
	// level tested). R1 keeps step 2's 128 KB.
	const uint32_t cWarmupBytesR1 = 128 * 1024;
#ifdef BASISU_ASTC_LZRDO_WARMUP_BYTES // (R2 only)
	const uint32_t cWarmupBytesR2 = BASISU_ASTC_LZRDO_WARMUP_BYTES;
#else
	const uint32_t cWarmupBytesR2 = 0;
#endif
#ifdef BASISU_ASTC_LZRDO_WARMUP_PARSE_BYTES
	const uint32_t cWarmupParseBytes = BASISU_ASTC_LZRDO_WARMUP_PARSE_BYTES;
#else
	const uint32_t cWarmupParseBytes = 16 * 1024; // R2 with a warm-up (BASISU_ASTC_LZRDO_WARMUP_BYTES): the last this-many warm-up bytes are parsed (statistics, repeat offsets); the rest is history only
#endif
	// Seam pass (step 4; effort 6+, effort_params::m_seam_pass): after the strips are coded in parallel (first pass), each strip but the first re-codes its first rows (seam pass, also in
	// parallel) with its predecessor's first-pass output as LZ history. Final history bytes: a seam pass re-codes at most cSeamMaxPct % of its strip's rows
	// (and never its last 2 rows), and reads only predecessor rows its predecessor's seam pass never re-codes (at most the Zstd window), so the predecessor
	// rows it reads are final. The model still only approximates Zstd's state: it sees a suffix of Zstd's window (from m_hist_first_row; not the
	// predecessor's seam rows before it) and starts cold there (statistics and repeat offsets primed only by parsing that suffix). It stops early once
	// cSeamConvergeRows consecutive rows come out identical to the first pass.
#ifdef BASISU_ASTC_LZRDO_SEAM_PASS
	const bool cSeamPass = (BASISU_ASTC_LZRDO_SEAM_PASS) != 0;
#else
	const bool cSeamPass = true;
#endif
#ifdef BASISU_ASTC_LZRDO_SEAM_CONVERGE_ROWS
	const uint32_t cSeamConvergeRows = BASISU_ASTC_LZRDO_SEAM_CONVERGE_ROWS;
#else
	const uint32_t cSeamConvergeRows = 1;
#endif
#ifdef BASISU_ASTC_LZRDO_SEAM_MAX_PCT
	const uint32_t cSeamMaxPct = BASISU_ASTC_LZRDO_SEAM_MAX_PCT;
#else
	const uint32_t cSeamMaxPct = 50;
#endif
	static_assert(cSeamConvergeRows >= 1, "cSeamConvergeRows >= 1");
	// Full 2D ASTC LDR (astcg) whole-block candidates (astc_ldr_encode_config::m_lz_rdo_full_cands, default on; plain ASTC + m_use_astcg only): up to
	// cFullCandsK per block (astcg's top-K, best WSSE first, one per ASTC mode), each a read-only literal candidate (cKindFull) priced on J. Blocks
	// outside the XUASTC subset (full candidates, and emitted ones) are offered as whole-block copies (neighbours, recent blocks, history) but are
	// never refit, config-reused, config-index entries, snapping bases or targets. Default K = 1 (K > 1: BASISU_ASTC_LZRDO_FULL_CANDS_K, experiments).
#ifdef BASISU_ASTC_LZRDO_FULL_CANDS_K
	const uint32_t cFullCandsK = BASISU_ASTC_LZRDO_FULL_CANDS_K;
#else
	const uint32_t cFullCandsK = 1;	// (K = 4 measured no better than K = 1: 5 images, 10x10 linear, effort 9, seam off; mean BD-rate within 0.1%)
#endif
	static_assert((cFullCandsK >= 1) && (cFullCandsK <= astcg::MAX_BLOCK_CANDIDATES), "cFullCandsK must be in [1, astcg::MAX_BLOCK_CANDIDATES]");
	// Snapping toward history blocks (step 4), on logical values (every variant is a valid block): bit 0 = endpoints (a prefix of a same-config
	// block's endpoint values: header + endpoint bytes match), bit 1 = weights (a prefix of a same-grid block's weight values: the top bytes match).
	// Applied to the cSnapBaseCands best candidates by J, toward the neighbours and the most recent distinct blocks (at most cSnapMaxTargets).
#ifdef BASISU_ASTC_LZRDO_SNAP
	const uint32_t cSnap = BASISU_ASTC_LZRDO_SNAP;
#else
	const uint32_t cSnap = 3;
#endif
	const uint32_t cMaxSnapBaseCands = 4, cMaxSnapTargets = 24;	// (array sizes; the counts used come from the effort level, effort_params)
	// Config reuse with fresh fits (step 4): each neighbour's config (block mode, partition count + id, CEM) with endpoints and weights fitted to this
	// block (lrdo::refit_config()): 1 = on, 2 = also snap its endpoints toward the neighbour's, 0 = off.
#ifdef BASISU_ASTC_LZRDO_CFG_REUSE
	const uint32_t cConfigReuse = BASISU_ASTC_LZRDO_CFG_REUSE;
#else
	const uint32_t cConfigReuse = 2;
#endif
	// History sources (step 4, owner idea): besides the 4 spatial neighbours, emitted blocks the LZ model points at are sources for whole-block copies,
	// endpoint/weight/config reuse and snapping: the blocks at the model's repeat offsets (when block-aligned) and block-aligned hash-chain hits on today's
	// block's first key-length bytes (the min match; 4 at min match 3, plus the 3-byte table's newest 3-byte hit; same header/endpoint prefix). At most cMaxHistSources distinct blocks (cMaxHistHashHits of them from the chains).
#ifdef BASISU_ASTC_LZRDO_HIST_SOURCES
	const uint32_t cHistSources = BASISU_ASTC_LZRDO_HIST_SOURCES;
#else
	const uint32_t cHistSources = 1;
#endif
	const uint32_t cMaxHistSources = 16, cMaxHistHashHits = 10;	// (array sizes; see effort_params)
	const uint32_t cMaxRecentBlocks = 64;		// G1: the most recent distinct emitted blocks of the strip tried as whole-block copies (array size; see effort_params)
	// Config index (step 4): the strip's emitted blocks (and the seam pass's history rows) indexed by their config (block mode, partitions, CEM,
	// ranges; the header + endpoint-layout bytes), newest first, so a candidate finds the closest emitted blocks sharing its config in O(1); they become
	// sources (endpoint reuse with the weights refit, weight reuse, snapping targets). Hash table size and source cap:
	const uint32_t cCfgIndexHashBits = 12, cMaxIdxSources = 16;

	// How wide LZ RDO searches, from the encoder's effort level (astc_ldr_encode_config::m_effort_level, 0-10, default 3; no new option). Effort 3 is the
	// default (retuned for speed 2026-12-09, see below; no level is byte-identical to 87e16377).
	// Index sources share the source array with history sources (at most cMaxHistSources + cMaxIdxSources together), so the largest idx_cands x idx_per
	// products don't all take effect. Deterministic: only the level, never the thread count.
	struct effort_params
	{
		uint32_t m_recent;			// recent distinct blocks tried as whole-block copies (and snapping targets)
		uint32_t m_hist_sources;	// history sources (rep-offset blocks + hash-chain hits), of which at most m_hash_hits hash hits
		uint32_t m_hash_hits;
		bool m_hist_refits;			// history sources also get endpoint/weight/config reuse (else: copies + snapping targets only). Config-index sources always get
									// the endpoint and weight reuse refits (never config reuse: they share a candidate's config), whatever this flag (effort 1 has one)
		uint32_t m_idx_cands;		// the first this many candidates (today's, then the encoder's) look up the config index ...
		uint32_t m_idx_per;			// ... for at most this many sources each
		uint32_t m_snap_bases;		// snapping: base candidates and targets
		uint32_t m_snap_targets;
		uint32_t m_enc_cands;		// the encoder's candidates evaluated (today's block is always one)
		uint32_t m_chain_probes;	// LZ model: hash-chain probes per match search (at most cMaxChainProbes)
		uint32_t m_cfg_reuse;		// config reuse: 0 = off, 1 = refit_config() candidates, 2 = also snap their endpoints (capped by cConfigReuse)
		bool m_seam_pass;			// the seam pass (capped by cSeamPass)
	};
	// Efforts 0-5 (2026-12-09 speed retune): no seam pass, fewer chain probes and encoder candidates,
	// fewer snapping bases/targets, config reuse off at 0-1 and without endpoint snapping at 2-4: much faster at a small R-D cost
	// (held-out mean BD-rate within about +-1.5%; std48 effort 3: +2.0% at 4x4, +1.0% at 6x6, ~+0.3% at 8x8/12x12). Efforts 6-10 keep their settings.
	static const effort_params g_effort_params[11] =
	{
		//  recent hist hash refits idx_c idx_per bases targets enc probes cfg_reuse seam
		{ 8,   0,  0, false, 0, 0, 0,  0,  4,  4, 0, false },	// 0
		{ 12,  2,  1, false, 1, 1, 1,  4,  4,  4, 0, false },	// 1
		{ 16,  2,  1, true,  1, 2, 1,  6,  4,  4, 1, false },	// 2
		{ 24,  4,  3, true,  2, 2, 1,  6,  4,  4, 1, false },	// 3 (default)
		{ 32,  6,  4, true,  3, 2, 2, 12,  4,  4, 1, false },	// 4
		{ 32,  8,  4, true,  4, 3, 3, 14,  8,  8, 2, false },	// 5
		{ 40,  8,  6, true,  4, 4, 3, 16, 16, 16, 2, true },	// 6
		{ 48, 10,  6, true,  6, 4, 3, 18, 16, 16, 2, true },	// 7
		{ 48, 12,  8, true,  8, 4, 4, 20, 16, 16, 2, true },	// 8
		{ 56, 14,  8, true,  8, 6, 4, 22, 16, 16, 2, true },	// 9
		{ 64, 16, 10, true, 12, 8, 4, 24, 16, 16, 2, true },	// 10
	};

	static inline uint32_t cfg_index_hash(const astc_helpers::log_astc_block& b)
	{
		uint64_t k = b.m_color_endpoint_modes[0];
		k = (k << 1) | (b.m_dual_plane ? 1 : 0);
		k = (k << 2) | b.m_color_component_selector;
		k = (k << 2) | (b.m_num_partitions & 3);
		k = (k << 10) | (b.m_partition_id & 1023);
		k = (k << 4) | (b.m_grid_width & 15);
		k = (k << 4) | (b.m_grid_height & 15);
		k = (k << 5) | (b.m_endpoint_ise_range & 31);
		k = (k << 4) | (b.m_weight_ise_range & 15);
		return (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> (64 - cCfgIndexHashBits));
	}
	const uint32_t cHashBits = 16;
	const uint32_t cMaxChainProbes = 16;
	// Min match 3 search mode: 1 = keep the main hash chains keyed on 4 bytes and use a separate recent-position 3-byte hash table
	// bounded to cHash3MaxDist bytes back (keeping long-distance 3-byte matches out of the chains); 0 = key the hash chains directly on 3 bytes (A/B only).
#ifdef BASISU_ASTC_LZRDO_HASH3
	const uint32_t cHash3 = BASISU_ASTC_LZRDO_HASH3;
#else
	const uint32_t cHash3 = 1;
#endif
	const uint32_t cHash3Bits = 16;
	const size_t cHash3MaxDist = (size_t)1 << 18;

	// R1 prices (bits). Literals are flat; matches = length cost + offset cost; rep matches get a cheap offset; a match continuing from the
	// previous block costs about one bit (the ML code grows).
	const float cLiteralBits = 8.0f;
	const float cContinueBits = 1.0f;
	const float cRep0OfsBits = 2.0f;			// the last offset used
	const float cRepStrideOfsBits = 3.0f;		// offsets 16 (left block) and num_blocks_x * 16 (upper block): usually in rep1/rep2

	// Heuristic rate-model parameters (minimum match length and sliding-window log2) derived from
	// compression level and slice byte size. RFC 8878 Section 3.1.1.3.2.1.1 permits matches >= 3 bytes;
	// lower effort levels prefer longer minimum matches, while higher effort levels search shorter matches
	// and larger windows (bounded to the input size when smaller).
	static void get_zstd_params(int zstd_level, size_t src_size, uint32_t& min_match, uint32_t& window_log)
	{
		const int eff_level = (zstd_level == 0) ? 3 : ((zstd_level < 0) ? 1 : basisu::minimum(zstd_level, 22));

		if (eff_level <= 1)
			min_match = (src_size <= 16 * 1024) ? 5U : 6U;
		else if (eff_level <= 3)
			min_match = (src_size <= 16 * 1024) ? 4U : 5U;
		else if (eff_level <= 13)
			min_match = (src_size <= 128 * 1024) ? 4U : 5U;
		else if (eff_level <= 17)
			min_match = (src_size <= 256 * 1024) ? 3U : 5U;
		else
			min_match = 3U;

		const uint32_t max_wlog = (eff_level <= 2) ? 20U : ((eff_level <= 8) ? 21U : ((eff_level <= 16) ? 22U : ((eff_level <= 19) ? 23U : 27U)));
		uint32_t wlog = 14U;
		while ((wlog < max_wlog) && (((size_t)1 << wlog) < src_size))
			wlog++;
		window_log = wlog;
	}

	static inline float len_cost(uint32_t len)
	{
		// ERT (compute_match_cost_estimate()'s length part)
		return (len >= 12) ? 9.0f : ((len >= 8) ? 8.0f : ((len >= 6) ? 7.0f : 6.0f));
	}

	static inline float ofs_cost(uint32_t dist)
	{
		// Zstd: offset code = highbit(dist + 3) extra bits, plus ~5 bits for the FSE-coded offset code
		return 5.0f + (float)floor_log2i(dist + 3);
	}

	// Per-parse statistics (where the bits go)
	struct parse_stats
	{
		uint32_t m_lit_bytes = 0, m_match_bytes = 0, m_rep_bytes = 0, m_cont_bytes = 0, m_num_matches = 0;
		uint32_t m_lit_mask = 0;			// bit i: byte i is coded as a literal
		bool m_whole_block_match = false;	// the 16 bytes are covered by a single match (or a single continuation)
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// The strip's emitted byte history and its hash chains (both rate models). Match sources: the history and the block itself (overlapping copies).
	// When min_match == 3 and cHash3 is enabled, the hash chains remain keyed on 4 bytes to avoid excessive chain collisions, while a separate
	// direct-mapped 3-byte hash table (m_head3, 2^cHash3Bits entries) tracks only the newest history position for each 3-byte key within cHash3MaxDist
	// bytes (beyond that distance a 3-byte match rarely pays for its offset cost).
	class lz_history
	{
	protected:
		uint32_t m_min_match = 4, m_window = 0;
		uint32_t m_key_len = 4;				// hash-chain key length: the min match, except 4 at min match 3 with cHash3
		basisu::vector<uint8_t> m_hist;
		basisu::vector<int32_t> m_prev;		// hash chain: previous position with the same hash (or -1), per history position
		basisu::vector<int32_t> m_head;		// hash -> most recent position
		basisu::vector<int32_t> m_head3;	// min match 3 with cHash3 (else empty): 3-byte hash -> most recent position
		size_t m_next_insert = 0;			// the next history position to insert into the hash chains
		size_t m_next_insert3 = 0;			// ... into m_head3
		uint32_t m_chain_probes = cMaxChainProbes;	// hash-chain probes per search (effort_params::m_chain_probes)

		bool init_history(uint32_t min_match, uint32_t window_log, size_t max_history_bytes)
		{
			BASISU_ASSERT((min_match >= 3) && (min_match <= 7) && (window_log >= 10) && (window_log <= 31));
			m_min_match = min_match;
			m_key_len = ((cHash3) && (min_match == 3)) ? 4 : min_match;
			m_window = 1u << window_log;
			m_hist.clear();
			m_prev.clear();
			m_head3.clear();
			if ((!m_hist.try_reserve(max_history_bytes)) || (!m_prev.try_reserve(max_history_bytes)) || (!m_head.try_resize(1u << cHashBits)))
				return false;
			for (uint32_t i = 0; i < m_head.size(); i++)
				m_head[i] = -1;
			if (m_key_len != m_min_match)
			{
				if (!m_head3.try_resize(1u << cHash3Bits))
					return false;
				for (uint32_t i = 0; i < m_head3.size(); i++)
					m_head3[i] = -1;
			}
			m_next_insert = 0;
			m_next_insert3 = 0;
			return true;
		}

		inline uint32_t hash_bytes(const uint8_t* p) const
		{
			uint64_t v = 0;
			for (uint32_t i = 0; i < m_key_len; i++)
				v |= (uint64_t)p[i] << (i * 8);
			return (uint32_t)((v * 0x9E3779B97F4A7C15ull) >> (64 - cHashBits));
		}

		static inline uint32_t hash3_bytes(const uint8_t* p)
		{
			const uint64_t v = (uint64_t)p[0] | ((uint64_t)p[1] << 8) | ((uint64_t)p[2] << 16);
			return (uint32_t)((v * 0x9E3779B97F4A7C15ull) >> (64 - cHash3Bits));
		}

		void append(const uint8_t* pBytes, size_t n)
		{
			// (capacity reserved by init_history(): the caller never exceeds max_history_bytes)
			BASISU_ASSERT(m_hist.size() + n <= m_hist.capacity());
			for (size_t i = 0; i < n; i++)
			{
				m_hist.push_back(pBytes[i]);
				m_prev.push_back(-1);
			}
			while (m_next_insert + m_key_len <= m_hist.size())
			{
				const uint32_t h = hash_bytes(&m_hist[m_next_insert]);
				m_prev[m_next_insert] = m_head[h];
				m_head[h] = (int32_t)m_next_insert;
				m_next_insert++;
			}
			if (m_head3.size())
			{
				while (m_next_insert3 + 3 <= m_hist.size())
				{
					m_head3[hash3_bytes(&m_hist[m_next_insert3])] = (int32_t)m_next_insert3;
					m_next_insert3++;
				}
			}
		}

		// Length of the match of pBlock[p..] at distance dist (source in history + the block itself; overlapping copies allowed), up to max_len.
		inline uint32_t match_len(const uint8_t* pBlock, uint32_t p, uint32_t dist, uint32_t max_len) const
		{
			const size_t H = m_hist.size();
			if ((!dist) || (dist > m_window) || (dist > H + p))
				return 0;
			const size_t s = H + p - dist;
			uint32_t l = 0;
			for (; l < max_len; l++)
			{
				const size_t si = s + l;
				const uint8_t c = (si < H) ? m_hist[si] : pBlock[si - H];
				if (c != pBlock[p + l])
					break;
			}
			return l;
		}

	public:
		// Hash-chain probes per match search (before or after init; default cMaxChainProbes)
		void set_chain_probes(uint32_t n) { BASISU_ASSERT((n >= 1) && (n <= cMaxChainProbes)); m_chain_probes = n; }

		// The 16 history bytes at distance dist back from the end of the history, if dist is a whole number of blocks inside the history.
		bool get_block_at(uint32_t dist, uint8_t* pBytes) const
		{
			const size_t H = m_hist.size();
			if ((!dist) || (dist & 15) || (dist > H) || (dist > m_window))
				return false;
			memcpy(pBytes, &m_hist[H - dist], 16);
			return true;
		}

		// Distances back to block-aligned history positions (whole blocks) whose first key-length bytes (m_key_len: the min match, 4 at min match 3) equal pBytes', newest first (hash chain).
		// Min match 3 with cHash3: first the 3-byte table's newest position (if block-aligned and inside its distance limit), then the chains' 4-byte hits.
		uint32_t find_aligned_blocks(const uint8_t* pBytes, uint32_t* pDists, uint32_t max_dists) const
		{
			const size_t H = m_hist.size();
			uint32_t n = 0;
			if ((m_head3.size()) && (max_dists))
			{
				const int32_t pos3 = m_head3[hash3_bytes(pBytes)];
				if (pos3 >= 0)
				{
					const size_t dist = H - (size_t)pos3;
					if ((!(pos3 & 15)) && ((size_t)pos3 + 16 <= H) && (dist <= m_window) && (dist < cHash3MaxDist) && (!memcmp(&m_hist[pos3], pBytes, 3)))
						pDists[n++] = (uint32_t)dist;
				}
			}
			int32_t pos = m_head[hash_bytes(pBytes)];
			for (uint32_t probes = 0; (pos >= 0) && (probes < m_chain_probes * 4) && (n < max_dists); probes++)
			{
				const size_t dist = H - (size_t)pos;
				if (dist > m_window)
					break;
				if ((!(pos & 15)) && ((size_t)pos + 16 <= H) && (!memcmp(&m_hist[pos], pBytes, m_key_len)) && ((!n) || (pDists[0] != (uint32_t)dist)))
					pDists[n++] = (uint32_t)dist;
				pos = m_prev[pos];
			}
			return n;
		}

	protected:
		// The matches (>= min match) of pBlock[p..16): fn(dist, first_len, last_len) for each source that reaches beyond the closer sources' lengths
		// (closer = cheaper offset): hash-chain sources (newest first, up to m_chain_probes, inside the window), then the sources not in the chains yet
		// (the last key length - 1 history bytes and the block itself), distance 1 up. Min match 3 with cHash3: first the 3-byte table's newest position
		// (any length >= 3; a chain or near source may repeat its distance, which the parse handles).
		template<typename F>
		void find_matches(const uint8_t* pBlock, uint32_t p, F&& fn) const
		{
			const uint32_t max_len = 16 - p;
			const size_t H = m_hist.size();
			if ((m_head3.size()) && (p + 3 <= 16))
			{
				const int32_t pos3 = m_head3[hash3_bytes(pBlock + p)];
				if (pos3 >= 0)
				{
					const uint64_t dist = (uint64_t)H + p - (uint64_t)pos3;
					if ((dist <= m_window) && (dist < cHash3MaxDist))
					{
						const uint32_t L = match_len(pBlock, p, (uint32_t)dist, max_len);
						if (L >= 3)
							fn((uint32_t)dist, 3, L);
					}
				}
			}
			if (p + m_key_len <= 16)
			{
				const uint32_t h = hash_bytes(pBlock + p);
				int32_t pos = m_head[h];
				uint32_t best_len = 0;
				for (uint32_t probes = 0; (pos >= 0) && (probes < m_chain_probes); probes++)
				{
					const uint64_t dist = (uint64_t)H + p - (uint64_t)pos;
					if (dist > m_window)
						break;
					const uint32_t L = match_len(pBlock, p, (uint32_t)dist, max_len);
					if ((L >= m_min_match) && (L > best_len))
					{
						fn((uint32_t)dist, basisu::maximum(m_min_match, best_len + 1), L);
						best_len = L;
						if (L == max_len)
							break;
					}
					pos = m_prev[pos];
				}
			}

			const size_t near_end = H + p;
			const uint32_t max_near = (near_end > m_next_insert) ? (uint32_t)(near_end - m_next_insert) : 0;
			uint32_t best_len = 0;
			for (uint32_t dist = 1; dist <= max_near; dist++)
			{
				const uint32_t L = match_len(pBlock, p, dist, max_len);
				if ((L >= m_min_match) && (L > best_len))
				{
					fn(dist, basisu::maximum(m_min_match, best_len + 1), L);
					best_len = L;
				}
			}
		}
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Rate model R1 (ERT-style, step 2; kept for A/B): prices a candidate's 16 packed bytes against the strip's emitted byte history (hash-chain
	// matches, rep offsets, continuation of the previous block's final match), parsed optimally over the 16 positions (a 17-node DP). Flat literals.
	// Interface (both models): init(), set_literal_prior(), warm(), price() (const), commit(). Deterministic.
	class lz_model_r1 : public lz_history
	{
	public:
		bool init(uint32_t min_match, uint32_t window_log, uint32_t stride_ofs, size_t max_history_bytes)
		{
			if (!init_history(min_match, window_log, max_history_bytes))
				return false;
			m_rep_min_match = basisu::minimum<uint32_t>(4, min_match); // repeat-offset matches have cheaper offset codes, so allow 4-byte repeats even when min_match >= 5 (and 3-byte repeats when min_match == 3)
			m_stride_ofs = stride_ofs;
			m_rep0 = 0;
			m_cont_ofs = 0;
			return true;
		}

		void set_literal_prior(const uint8_t* pBytes, size_t n) { BASISU_NOTE_UNUSED(pBytes); BASISU_NOTE_UNUSED(n); }

		// the repeat offsets the next block's parse uses (0 = none)
		void get_rep_offsets(uint32_t* pReps) const { pReps[0] = m_rep0; pReps[1] = 16; pReps[2] = m_stride_ofs; }

		// Appends history without pricing (warm-up with baseline bytes). Resets the rep/continuation state.
		void warm(const uint8_t* pBytes, size_t n)
		{
			append(pBytes, n);
			m_rep0 = 0;
			m_cont_ofs = 0;
		}

		float price(const uint8_t* pBlock, parse_stats* pStats = nullptr) const
		{
			uint32_t last_ofs = 0, end_ofs = 0;
			return parse(pBlock, pStats, last_ofs, end_ofs);
		}

		float commit(const uint8_t* pBlock, parse_stats* pStats = nullptr)
		{
			uint32_t last_ofs = 0, end_ofs = 0;
			const float bits = parse(pBlock, pStats, last_ofs, end_ofs);
			if (last_ofs)
				m_rep0 = last_ofs;
			m_cont_ofs = end_ofs;
			append(pBlock, 16);
			return bits;
		}

	private:
		uint32_t m_rep_min_match = 4, m_stride_ofs = 0;
		uint32_t m_rep0 = 0;				// the last match offset (0 = none)
		uint32_t m_cont_ofs = 0;			// the previous block ended inside a match with this offset (0 = no)

		enum { cEdgeLit = 0, cEdgeCont, cEdgeRep, cEdgeMatch };

		float parse(const uint8_t* pBlock, parse_stats* pStats, uint32_t& last_ofs, uint32_t& end_ofs) const
		{
			float dp[17];
			uint8_t from[17], kind[17];
			uint32_t ofs[17];
			for (uint32_t i = 0; i <= 16; i++)
			{
				dp[i] = 1e30f;
				from[i] = 0; kind[i] = cEdgeLit; ofs[i] = 0;
			}
			dp[0] = 0.0f;

			auto relax = [&](uint32_t p, uint32_t l, float cost, uint8_t k, uint32_t o)
			{
				const float c = dp[p] + cost;
				if (c < dp[p + l])
				{
					dp[p + l] = c; from[p + l] = (uint8_t)p; kind[p + l] = k; ofs[p + l] = o;
				}
			};

			for (uint32_t p = 0; p < 16; p++)
			{
				const uint32_t max_len = 16 - p;

				relax(p, 1, cLiteralBits, cEdgeLit, 0);

				// continuation of the previous block's final match
				if ((!p) && (m_cont_ofs))
				{
					const uint32_t L = match_len(pBlock, 0, m_cont_ofs, max_len);
					for (uint32_t l = 1; l <= L; l++)
						relax(p, l, cContinueBits, cEdgeCont, m_cont_ofs);
				}

				// rep offsets: the last offset, the left block, the upper block
				const uint32_t reps[3] = { m_rep0, 16, m_stride_ofs };
				for (uint32_t r = 0; r < 3; r++)
				{
					const uint32_t d = reps[r];
					if ((!d) || ((r) && (d == m_rep0)) || ((r == 2) && (d == 16)))
						continue;
					const uint32_t L = match_len(pBlock, p, d, max_len);
					const float oc = r ? cRepStrideOfsBits : cRep0OfsBits;
					for (uint32_t l = m_rep_min_match; l <= L; l++)
						relax(p, l, len_cost(l) + oc, cEdgeRep, d);
				}

				// matches in the history and the block
				find_matches(pBlock, p, [&](uint32_t dist, uint32_t first_len, uint32_t last_len)
				{
					const float oc = ofs_cost(dist);
					for (uint32_t l = first_len; l <= last_len; l++)
						relax(p, l, len_cost(l) + oc, cEdgeMatch, dist);
				});
			}

			// backtrack: the state after this block, and statistics
			last_ofs = 0;
			end_ofs = ((kind[16] != cEdgeLit)) ? ofs[16] : 0;
			parse_stats st;
			uint32_t num_edges = 0;
			for (uint32_t p = 16; p > 0; )
			{
				const uint32_t q = from[p], l = p - q;
				num_edges++;
				switch (kind[p])
				{
				case cEdgeLit: st.m_lit_bytes += l; st.m_lit_mask |= ((1u << l) - 1) << q; break;
				case cEdgeCont: st.m_cont_bytes += l; break;
				case cEdgeRep: st.m_rep_bytes += l; st.m_num_matches++; break;
				default: st.m_match_bytes += l; st.m_num_matches++; break;
				}
				if ((kind[p] != cEdgeLit) && (!last_ofs))
					last_ofs = ofs[p];
				p = q;
			}
			st.m_whole_block_match = (num_edges == 1) && (kind[16] != cEdgeLit);
			if (pStats)
				*pStats = st;
			return dp[16];
		}
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Zstandard bitstream format tables taken directly from the published IETF RFC 8878 specification (not copied from libzstd):
	//   - RFC 8878 Section 3.1.1.2:       max uncompressed block size (128 KB).
	//   - RFC 8878 Section 3.1.1.3.2.1.1: Literal Length Codes (0..35, Table 16) and Match Length Codes (0..52, Table 17) extra-bits tables.
	//   - RFC 8878 Section 3.1.1.3.2.2.1: Predefined Literal Length FSE distribution (Accuracy Log 6, -1 = "less than 1").
	//   - RFC 8878 Section 3.1.1.3.2.2.2: Predefined Match Length FSE distribution (Accuracy Log 6, -1 = "less than 1").
	//   - RFC 8878 Section 3.1.1.3.2.2.3: Predefined Offset FSE distribution (Accuracy Log 5, -1 = "less than 1").
	const uint32_t cZstdNumLLCodes = 36, cZstdNumMLCodes = 53, cZstdNumOFCodes = 32;
	const uint32_t cZstdMaxBlockBytes = 128 * 1024;
	static const uint8_t g_zstd_ll_extra_bits[cZstdNumLLCodes] = { 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 1,1,1,1,2,2,3,3, 4,6,7,8,9,10,11,12, 13,14,15,16 }; // RFC 8878 Section 3.1.1.3.2.1.1 (Table 16)
	static const uint8_t g_zstd_ml_extra_bits[cZstdNumMLCodes] = { 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
		1,1,1,1,2,2,3,3, 4,4,5,7,8,9,10,11, 12,13,14,15,16 }; // RFC 8878 Section 3.1.1.3.2.1.1 (Table 17)
	static const int8_t g_zstd_ll_default_norm[cZstdNumLLCodes] = { 4,3,2,2,2,2,2,2, 2,2,2,2,2,1,1,1, 2,2,2,2,2,2,2,2, 2,3,2,1,1,1,1,1, -1,-1,-1,-1 }; // RFC 8878 Section 3.1.1.3.2.2.1
	static const int8_t g_zstd_ml_default_norm[cZstdNumMLCodes] = { 1,4,3,2,2,2,2,2, 2,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
		1,1,1,1,1,1,1,1, 1,1,1,1,1,1,-1,-1, -1,-1,-1,-1,-1 }; // RFC 8878 Section 3.1.1.3.2.2.2
	static const int8_t g_zstd_of_default_norm[29] = { 1,1,1,1,1,1,2,2, 2,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1, -1,-1,-1,-1,-1 }; // RFC 8878 Section 3.1.1.3.2.2.3

	// Literal-length code of a literal run
	static inline uint32_t zstd_ll_code(uint32_t ll)
	{
		if (ll < 16)
			return ll;
		if (ll >= 64)
			return basisu::minimum<uint32_t>(floor_log2i(ll) + 19, cZstdNumLLCodes - 1); // (runs beyond Zstd's 128 KB block limit: the last code)
		static const uint8_t s_base[9] = { 16, 18, 20, 22, 24, 28, 32, 40, 48 }; // codes 16..24
		uint32_t c = 16;
		while ((c < 24) && (ll >= s_base[c - 16 + 1]))
			c++;
		return c;
	}

	// Match-length code of a match length (>= 3)
	static inline uint32_t zstd_ml_code(uint32_t ml)
	{
		BASISU_ASSERT(ml >= 3);
		const uint32_t b = ml - 3;
		if (b < 32)
			return b;
		if (b >= 128)
			return basisu::minimum<uint32_t>(floor_log2i(b) + 36, cZstdNumMLCodes - 1); // (backstop: commit() ends sequences at Zstd's 128 KB block limit)
		static const uint8_t s_base[11] = { 32, 34, 36, 38, 40, 44, 48, 56, 64, 80, 96 }; // codes 32..42
		uint32_t c = 32;
		while ((c < 42) && (b >= s_base[c - 32 + 1]))
			c++;
		return c;
	}

	// Offset code of an Offset_Value (RFC 8878 Section 3.1.1.3.2.1.1 & Section 3.1.1.4/3.1.1.5: 1..3 = repeat codes, else offset + 3);
	// the code equals floor(log2(offset_value)), which is also the number of extra bits.
	static inline uint32_t zstd_of_code(uint32_t offset_value)
	{
		return floor_log2i(offset_value);
	}

	// Adaptive order-0 symbol statistics: cost(s) = log2(total / count(s)). Counts start from a prior, are halved when the total exceeds a cap (so they
	// follow the recent data, as Zstd's per-block tables do) and keep sum(count * log2(count)) for the entropy.
	template<uint32_t N>
	struct adaptive_costs
	{
		uint32_t m_count[N];
		float m_log2_count[N];
		uint32_t m_total = 0;
		float m_log2_total = 0.0f;
		double m_sum_clog2c = 0.0;

		void init(const uint32_t* pPrior)
		{
			for (uint32_t i = 0; i < N; i++)
				m_count[i] = basisu::maximum<uint32_t>(1, pPrior[i]);
			recompute();
		}

		// NOTE(perf): replacing det_log2f((float)c) with a 16 KB init-time LUT[4097] (initialized in basisu_encoder_init()) gave a 1.6x-3.4x microbench speedup with 0-ULP parity; deferred to determinism_todo.md.
		void recompute()
		{
			m_total = 0;
			m_sum_clog2c = 0.0;
			for (uint32_t i = 0; i < N; i++)
			{
				m_total += m_count[i];
				m_log2_count[i] = basisu::det_log2f((float)m_count[i]);
				m_sum_clog2c += (double)m_count[i] * m_log2_count[i];
			}
			m_log2_total = basisu::det_log2f((float)m_total);
		}

		void add(uint32_t s, uint32_t max_total)
		{
			BASISU_ASSERT(s < N);
			const uint32_t c = m_count[s] + 1;
			m_sum_clog2c -= (double)m_count[s] * m_log2_count[s];
			m_count[s] = c;
			m_log2_count[s] = basisu::det_log2f((float)c);
			m_sum_clog2c += (double)c * m_log2_count[s];
			m_total++;
			if (m_total > max_total)
			{
				for (uint32_t i = 0; i < N; i++)
					m_count[i] = (m_count[i] + 1) >> 1;
				recompute();
			}
			else
				m_log2_total = basisu::det_log2f((float)m_total);
		}

		inline float cost(uint32_t s, float lo, float hi) const
		{
			BASISU_ASSERT(s < N);
			return basisu::clamp(m_log2_total - m_log2_count[s], lo, hi);
		}

		// Shannon entropy of the counts (bits per symbol)
		float entropy() const
		{
			return m_log2_total - (float)(m_sum_clog2c / (double)m_total);
		}
	};

	// R2 constants
	const uint32_t cR2LitPriorTotal = 4096;		// literal prior: the byte histogram of the warm-up (or the strip's first baseline) bytes, scaled to this total
	const uint32_t cR2LitPriorSampleBytes = 64 * 1024; // ... sampling at most this many bytes
	const uint32_t cR2LitMaxTotal = 1u << 16;	// literal statistics follow roughly the last 32-64K literals (RFC 8878 blocks are at most 128 KB)
	const uint32_t cR2SeqPriorMul = 4;			// sequence code priors: RFC 8878 predefined FSE distributions (normalized counts; -1 -> 1) scaled by this
	const uint32_t cR2SeqMaxTotal = 1u << 13;
	const float cR2LitMinBits = 1.0f, cR2LitMaxBits = 11.0f; // RFC 8878 Section 4.2.1 limits Huffman code lengths to 1..11 bits
	const float cR2LitRawEntropy = 7.85f;		// literal entropy above this: model literals as raw 8-bit bytes (RFC 8878 Raw_Literals_Block fallback when entropy coding does not save enough to cover header overhead)
	const float cR2LLMaxBits = 9.0f, cR2MLMaxBits = 9.0f, cR2OFMaxBits = 8.0f; // RFC 8878 max FSE accuracy logs (9/9/8 bits)
	const uint32_t cR2NumCachedLL = 64, cR2NumCachedML = 64;

	// ------------------------------------------------------------------------------------------------------------------------
	// Rate model R2 (RFC 8878 Zstandard bitstream model): prices a candidate's 16 bytes against the strip's emitted history:
	// - literals: -log2 p from adaptive order-0 counts of the literals emitted so far (clamped to RFC 8878's 1..11-bit Huffman range),
	//   or 8 bits flat when literal entropy approaches 8 bits/byte (Raw_Literals_Block);
	// - sequences: literal-length + match-length + offset codes (costs from adaptive code counts initialized from RFC 8878's predefined FSE
	//   distributions) plus their extra bits; a sequence's literal-length cost is amortized incrementally as literals arrive (charging LL(0)
	//   at sequence start and LL(n + 1) - LL(n) on each literal), so literal runs spanning block boundaries are priced accurately;
	// - RFC 8878 Section 3.1.1.5 three repeat offsets (initially 1, 4, 8) and their transition rules, including the zero-literal-length shift
	//   (Offset_Value 1..3 selecting rep2, rep3, rep1 - 1); matches matching an available repeat offset are priced with the repeat code;
	// - a match running out of the previous block may continue into this one: cost = the match-length code delta only;
	// - min_match and window_log from get_zstd_params(); repeat matches are allowed from min(4, min_match) bytes since repeat codes are short.
	// Uses a 17-node dynamic program over the 16 byte positions, carrying each node's best-path literal run and repeat-offset state.
	class lz_model_r2 : public lz_history
	{
	public:
		bool init(uint32_t min_match, uint32_t window_log, uint32_t stride_ofs, size_t max_history_bytes)
		{
			BASISU_NOTE_UNUSED(stride_ofs);
			if (!init_history(min_match, window_log, max_history_bytes))
				return false;
			m_rep_min_match = basisu::minimum<uint32_t>(4, min_match);
			m_rep[0] = 1; m_rep[1] = 4; m_rep[2] = 8;
			m_lit_run = 0;
			m_cont_ofs = 0;
			m_cont_len = 0;

			uint32_t prior[256];
			for (uint32_t i = 0; i < 256; i++)
				prior[i] = 1;
			m_lit.init(prior);

			uint32_t ll[cZstdNumLLCodes], ml[cZstdNumMLCodes], of[cZstdNumOFCodes];
			for (uint32_t i = 0; i < cZstdNumLLCodes; i++)
				ll[i] = (uint32_t)basisu::maximum<int>(1, g_zstd_ll_default_norm[i]) * cR2SeqPriorMul;
			for (uint32_t i = 0; i < cZstdNumMLCodes; i++)
				ml[i] = (uint32_t)basisu::maximum<int>(1, g_zstd_ml_default_norm[i]) * cR2SeqPriorMul;
			for (uint32_t i = 0; i < cZstdNumOFCodes; i++)
				of[i] = (uint32_t)basisu::maximum<int>(1, (i < 29) ? g_zstd_of_default_norm[i] : 1) * cR2SeqPriorMul;
			m_ll.init(ll);
			m_ml.init(ml);
			m_of.init(of);

			update_prices();
			return true;
		}

		// The literal statistics' prior: the byte histogram of up to cR2LitPriorSampleBytes of pBytes, scaled to cR2LitPriorTotal (+1 per byte value).
		void set_literal_prior(const uint8_t* pBytes, size_t n)
		{
			n = basisu::minimum<size_t>(n, cR2LitPriorSampleBytes);
			if (!n)
				return;
			uint32_t hist[256] = { };
			for (size_t i = 0; i < n; i++)
				hist[pBytes[i]]++;
			uint32_t prior[256];
			for (uint32_t i = 0; i < 256; i++)
				prior[i] = 1 + (uint32_t)(((uint64_t)hist[i] * cR2LitPriorTotal) / n);
			m_lit.init(prior);
			update_prices();
		}

		// the repeat offsets the next block's parse starts from
		void get_rep_offsets(uint32_t* pReps) const { memcpy(pReps, m_rep, sizeof(m_rep)); }

		// Warm-up with baseline bytes (n: a multiple of 16): history only, except the last cWarmupParseBytes, which are parsed and committed block by
		// block (statistics, repeat offsets). The continuation state is dropped (the strip's real predecessor may differ).
		void warm(const uint8_t* pBytes, size_t n)
		{
			BASISU_ASSERT((n & 15) == 0);
			const size_t n_parse = basisu::minimum<size_t>(n, cWarmupParseBytes) & ~(size_t)15;
			append(pBytes, n - n_parse);
			for (size_t i = n - n_parse; i < n; i += 16)
				commit(pBytes + i);
			m_cont_ofs = 0;
			m_cont_len = 0;
		}

		float price(const uint8_t* pBlock, parse_stats* pStats = nullptr) const
		{
			node nodes[17];
			parse(pBlock, nodes);
			if (pStats)
				get_stats(nodes, *pStats);
			return nodes[16].m_cost;
		}

		float commit(const uint8_t* pBlock, parse_stats* pStats = nullptr)
		{
			node nodes[17];
			parse(pBlock, nodes);
			if (pStats)
				get_stats(nodes, *pStats);

			// the path, first edge first
			uint32_t path[17], num_edges = 0;
			for (uint32_t p = 16; p > 0; p = nodes[p].m_from)
				path[num_edges++] = p;

			// statistics of what the path codes: literals, and each new sequence's codes (a continuation extends the previous block's sequence; its
			// longer match-length code isn't counted: the ML statistics see each sequence's first part, <= 16 bytes)
			for (uint32_t e = num_edges; e-- > 0; )
			{
				const node& to = nodes[path[e]];
				const node& from = nodes[to.m_from];
				switch (to.m_kind)
				{
				case cEdgeLit:
					m_lit.add(pBlock[to.m_from], cR2LitMaxTotal);
					break;
				case cEdgeRep:
				case cEdgeMatch:
					m_ll.add(zstd_ll_code(from.m_lit_run), cR2SeqMaxTotal);
					m_ml.add(zstd_ml_code(to.m_seq_len), cR2SeqMaxTotal);
					m_of.add(zstd_of_code(to.m_offset_value), cR2SeqMaxTotal);
					break;
				default:
					break;
				}
			}

			const node& end = nodes[16];
			m_lit_run = end.m_lit_run;
			memcpy(m_rep, end.m_rep, sizeof(m_rep));
			// A match can't continue past Zstd's 128 KB block size: a run of whole-block continuations (solid areas) starts a new sequence there.
			// (Known approximation: Zstd's 128 KB blocks are modelled only as this sequence-length cap. Real Zstd splits at fixed 128 KB input boundaries,
			// ending matches there and starting new Huffman/FSE tables per block; the model's statistics just adapt continuously.)
			if ((end.m_kind != cEdgeLit) && (end.m_seq_len + 32 <= cZstdMaxBlockBytes))
			{
				m_cont_ofs = end.m_ofs;
				m_cont_len = end.m_seq_len;
			}
			else
			{
				m_cont_ofs = 0;
				m_cont_len = 0;
			}

			append(pBlock, 16);
			update_prices();
			return end.m_cost;
		}

	private:
		enum { cEdgeLit = 0, cEdgeCont, cEdgeRep, cEdgeMatch };

		struct node
		{
			float m_cost;
			uint32_t m_lit_run;		// literals since the last sequence (incl. earlier blocks)
			uint32_t m_rep[3];		// repeat offsets after the path to this node
			uint32_t m_seq_len;		// non-literal edge: the match length of its sequence (continuation: incl. the earlier blocks' part)
			uint32_t m_ofs;			// non-literal edge: the match offset
			uint32_t m_offset_value;	// rep/match edge: RFC 8878 Offset_Value (1..3 = repeat code, else offset + 3)
			uint8_t m_from, m_kind;
		};

		uint32_t m_rep_min_match = 4;
		uint32_t m_rep[3] = { 1, 4, 8 };
		uint32_t m_lit_run = 0;
		uint32_t m_cont_ofs = 0, m_cont_len = 0;	// the previous block ended inside a match (offset, its sequence's length so far); 0 = no

		adaptive_costs<256> m_lit;
		adaptive_costs<cZstdNumLLCodes> m_ll;
		adaptive_costs<cZstdNumMLCodes> m_ml;
		adaptive_costs<cZstdNumOFCodes> m_of;

		// prices (bits) derived from the statistics after each commit
		float m_lit_price[256];
		float m_ll_price[cR2NumCachedLL];
		float m_ml_price[cR2NumCachedML];
		float m_of_price[cZstdNumOFCodes];
		bool m_lit_raw = true;

		inline float ll_price(uint32_t ll) const
		{
			if (ll < cR2NumCachedLL)
				return m_ll_price[ll];
			const uint32_t c = zstd_ll_code(ll);
			return m_ll.cost(c, 0.0f, cR2LLMaxBits) + (float)g_zstd_ll_extra_bits[c];
		}

		inline float ml_price(uint32_t ml) const
		{
			if (ml < cR2NumCachedML)
				return m_ml_price[ml];
			const uint32_t c = zstd_ml_code(ml);
			return m_ml.cost(c, 0.0f, cR2MLMaxBits) + (float)g_zstd_ml_extra_bits[c];
		}

		inline float of_price(uint32_t offset_value) const
		{
			const uint32_t c = zstd_of_code(offset_value);
			BASISU_ASSERT(c < cZstdNumOFCodes);
			return m_of_price[c];
		}

		void update_prices()
		{
			m_lit_raw = m_lit.entropy() > cR2LitRawEntropy;
			for (uint32_t i = 0; i < 256; i++)
				m_lit_price[i] = m_lit_raw ? 8.0f : m_lit.cost(i, cR2LitMinBits, cR2LitMaxBits);
			for (uint32_t i = 0; i < cR2NumCachedLL; i++)
			{
				const uint32_t c = zstd_ll_code(i);
				m_ll_price[i] = m_ll.cost(c, 0.0f, cR2LLMaxBits) + (float)g_zstd_ll_extra_bits[c];
			}
			m_ml_price[0] = m_ml_price[1] = m_ml_price[2] = 0.0f; // (unused: Zstd matches are >= 3 bytes)
			for (uint32_t i = 3; i < cR2NumCachedML; i++)
			{
				const uint32_t c = zstd_ml_code(i);
				m_ml_price[i] = m_ml.cost(c, 0.0f, cR2MLMaxBits) + (float)g_zstd_ml_extra_bits[c];
			}
			for (uint32_t c = 0; c < cZstdNumOFCodes; c++)
				m_of_price[c] = m_of.cost(c, 0.0f, cR2OFMaxBits) + (float)c;
		}

		void parse(const uint8_t* pBlock, node* n) const
		{
			for (uint32_t i = 0; i <= 16; i++)
			{
				n[i].m_cost = 1e30f;
				n[i].m_from = 0;
				n[i].m_kind = cEdgeLit;
				n[i].m_lit_run = 0;
				n[i].m_seq_len = 0;
				n[i].m_ofs = 0;
				n[i].m_offset_value = 0;
				n[i].m_rep[0] = n[i].m_rep[1] = n[i].m_rep[2] = 0;
			}
			n[0].m_cost = 0.0f;
			n[0].m_lit_run = m_lit_run;
			memcpy(n[0].m_rep, m_rep, sizeof(m_rep));

			const float ll0_price = ll_price(0); // charged when a sequence ends: the next sequence's literal-length code at 0 literals

			for (uint32_t p = 0; p < 16; p++)
			{
				const node& s = n[p];
				const uint32_t max_len = 16 - p;

				// literal
				{
					node& t = n[p + 1];
					const float c = s.m_cost + m_lit_price[pBlock[p]] + ll_price(s.m_lit_run + 1) - ll_price(s.m_lit_run);
					if (c < t.m_cost)
					{
						t.m_cost = c; t.m_from = (uint8_t)p; t.m_kind = cEdgeLit;
						t.m_lit_run = s.m_lit_run + 1; memcpy(t.m_rep, s.m_rep, sizeof(t.m_rep));
						t.m_seq_len = 0; t.m_ofs = 0; t.m_offset_value = 0;
					}
				}

				// continuation of the previous block's final match (same sequence: no literal-length / offset code, the match-length code grows)
				if ((!p) && (m_cont_ofs))
				{
					const uint32_t L = match_len(pBlock, 0, m_cont_ofs, max_len);
					const float base = ml_price(m_cont_len);
					for (uint32_t l = 1; l <= L; l++)
					{
						node& t = n[l];
						const float c = s.m_cost + ml_price(m_cont_len + l) - base;
						if (c < t.m_cost)
						{
							t.m_cost = c; t.m_from = 0; t.m_kind = cEdgeCont;
							t.m_lit_run = 0; memcpy(t.m_rep, s.m_rep, sizeof(t.m_rep));
							t.m_seq_len = m_cont_len + l; t.m_ofs = m_cont_ofs; t.m_offset_value = 0;
						}
					}
				}

				// Repeat-offset candidates per RFC 8878 Section 3.1.1.5:
				// Offset_Value 1..3 select (rep1, rep2, rep3) when literals_length > 0,
				// or (rep2, rep3, rep1 - 1) when literals_length == 0.
				const bool zero_lit = (s.m_lit_run == 0);
				uint32_t rep_ofs[3];
				if (!zero_lit)
				{
					rep_ofs[0] = s.m_rep[0];
					rep_ofs[1] = s.m_rep[1];
					rep_ofs[2] = s.m_rep[2];
				}
				else
				{
					rep_ofs[0] = s.m_rep[1];
					rep_ofs[1] = s.m_rep[2];
					rep_ofs[2] = s.m_rep[0] - 1;
				}

				for (uint32_t r = 0; r < 3; r++)
				{
					const uint32_t d = rep_ofs[r];
					if ((!d) || ((r >= 1) && (d == rep_ofs[0])) || ((r == 2) && (d == rep_ofs[1])))
						continue;
					const uint32_t L = match_len(pBlock, p, d, max_len);
					if (L < m_rep_min_match)
						continue;

					const uint32_t offset_value = r + 1;

					// Update the 3 repeat offsets per RFC 8878 Section 3.1.1.5.
					uint32_t new_rep[3];
					if (!zero_lit)
					{
						if (offset_value == 1)
						{
							new_rep[0] = s.m_rep[0];
							new_rep[1] = s.m_rep[1];
							new_rep[2] = s.m_rep[2];
						}
						else if (offset_value == 2)
						{
							new_rep[0] = s.m_rep[1];
							new_rep[1] = s.m_rep[0];
							new_rep[2] = s.m_rep[2];
						}
						else // offset_value == 3
						{
							new_rep[0] = s.m_rep[2];
							new_rep[1] = s.m_rep[0];
							new_rep[2] = s.m_rep[1];
						}
					}
					else
					{
						if (offset_value == 1)
						{
							new_rep[0] = s.m_rep[1];
							new_rep[1] = s.m_rep[0];
							new_rep[2] = s.m_rep[2];
						}
						else if (offset_value == 2)
						{
							new_rep[0] = s.m_rep[2];
							new_rep[1] = s.m_rep[0];
							new_rep[2] = s.m_rep[1];
						}
						else // offset_value == 3 (d == s.m_rep[0] - 1)
						{
							new_rep[0] = d;
							new_rep[1] = s.m_rep[0];
							new_rep[2] = s.m_rep[1];
						}
					}

					const float base = s.m_cost + of_price(offset_value) + ll0_price;
					for (uint32_t l = m_rep_min_match; l <= L; l++)
					{
						node& t = n[p + l];
						const float c = base + ml_price(l);
						if (c < t.m_cost)
						{
							t.m_cost = c; t.m_from = (uint8_t)p; t.m_kind = cEdgeRep;
							t.m_lit_run = 0; memcpy(t.m_rep, new_rep, sizeof(t.m_rep));
							t.m_seq_len = l; t.m_ofs = d; t.m_offset_value = offset_value;
						}
					}
				}

				// new offsets (a distance equal to an available repeat offset is covered by the repeat edges above)
				find_matches(pBlock, p, [&](uint32_t dist, uint32_t first_len, uint32_t last_len)
				{
					if ((dist == rep_ofs[0]) || (dist == rep_ofs[1]) || (dist == rep_ofs[2]))
						return;
					const float base = s.m_cost + of_price(dist + 3) + ll0_price;
					for (uint32_t l = first_len; l <= last_len; l++)
					{
						node& t = n[p + l];
						const float c = base + ml_price(l);
						if (c < t.m_cost)
						{
							t.m_cost = c; t.m_from = (uint8_t)p; t.m_kind = cEdgeMatch;
							t.m_lit_run = 0;
							t.m_rep[0] = dist; t.m_rep[1] = s.m_rep[0]; t.m_rep[2] = s.m_rep[1];
							t.m_seq_len = l; t.m_ofs = dist; t.m_offset_value = dist + 3;
						}
					}
				});
			}
		}

		static void get_stats(const node* n, parse_stats& st)
		{
			st = parse_stats();
			uint32_t num_edges = 0;
			for (uint32_t p = 16; p > 0; p = n[p].m_from)
			{
				const uint32_t l = p - n[p].m_from;
				num_edges++;
				switch (n[p].m_kind)
				{
				case cEdgeLit: st.m_lit_bytes += l; st.m_lit_mask |= ((1u << l) - 1) << n[p].m_from; break;
				case cEdgeCont: st.m_cont_bytes += l; break;
				case cEdgeRep: st.m_rep_bytes += l; st.m_num_matches++; break;
				default: st.m_match_bytes += l; st.m_num_matches++; break;
				}
			}
			st.m_whole_block_match = (num_edges == 1) && (n[16].m_kind != cEdgeLit);
		}
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Debug builds: the invariant lrdo::get_pat() relies on (blocks are refit through it): a 2-3 subset block's partition seed is canonical, i.e.
	// has a unique pattern index in enc_out's partition tables (m_part_seed_to_unique_index[] is -1 for duplicate or degenerate seeds). Every
	// candidate descends from encoder output, whose seeds are canonical. Checked on every encoder block before any strip runs (plain_astc_lz_rdo()'s
	// baseline pack loop: neighbours are refit before they are gated, e.g. a strip's first row reads the previous strip's baseline blocks), and on
	// every gated block (a new block source that breaks the invariant fails there).
	// All built-in block encoders (basisu, astcf, astcg) emit canonical partition seeds.
	static void debug_check_canonical_seed(const ldr_astc_block_encode_image_output& enc_out, const astc_helpers::log_astc_block& blk)
	{
		BASISU_NOTE_UNUSED(enc_out); BASISU_NOTE_UNUSED(blk);
#if BASISU_DEBUG_CHECKS
		if ((!blk.m_error_flag) && (!blk.m_solid_color_flag_ldr) && (!blk.m_solid_color_flag_hdr) && (blk.m_num_partitions >= 2))
		{
			const astc_ldr::partitions_data& pd = (blk.m_num_partitions == 2) ? enc_out.m_part_data_p2 : enc_out.m_part_data_p3;
			BASISU_ASSERT((blk.m_num_partitions <= 3) && (blk.m_partition_id < astc_helpers::NUM_PARTITION_PATTERNS) && (pd.m_part_seed_to_unique_index[blk.m_partition_id] >= 0));
			BASISU_NOTE_UNUSED(pd);
		}
#endif
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// A block outside what the LZ-RDO machinery handles (a full ASTC candidate outside the strict subset): !is_full_block() is exactly the strict
	// gate. Subset = astcg::find_xuastc_trial_mode_index() >= -1 (LDR solid, or a config in XUASTC LDR's encoder trial-mode table: CEM incl. the
	// dual-plane CCS rules, partitions with a unique seed, grid, endpoint and weight ranges, no suboptimal CEM encoding; astc_helpers::
	// is_block_xuastc_ldr() is looser, e.g. it accepts luminance dual plane, which the refits (astc_ldr::cem_encode_pixels()) can't fit), plus
	// a canonical seed in enc_out's partition tables (what lrdo::get_pat() looks up). The block size comes from enc_out's partition tables.
	static bool is_full_block(const ldr_astc_block_encode_image_output& enc_out, const astc_helpers::log_astc_block& blk)
	{
		if (astcg::find_xuastc_trial_mode_index(enc_out.m_part_data_p2.m_width, enc_out.m_part_data_p2.m_height, blk) < -1)
			return true;
		if ((!blk.m_solid_color_flag_ldr) && (blk.m_num_partitions >= 2))
		{
			const astc_ldr::partitions_data& pd = (blk.m_num_partitions == 2) ? enc_out.m_part_data_p2 : enc_out.m_part_data_p3;
			if ((blk.m_partition_id >= astc_helpers::NUM_PARTITION_PATTERNS) || (pd.m_part_seed_to_unique_index[blk.m_partition_id] < 0))
				return true;
		}
		return false;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// Validity gate: LDR, inside the XUASTC LDR block subset (!is_full_block()), packed by pack_astc_block. allow_full: also any valid LDR block
	// (full ASTC candidates). Only these bytes are ever emitted (basisu_comp packs coded_blocks with the same packer). Debug builds also run
	// debug_check_canonical_seed() on every subset block that passes.
	static bool gate_and_pack(const ldr_astc_block_encode_image_output& enc_out, const astc_helpers::log_astc_block& blk, uint8_t* pBytes, bool allow_full = false,
		bool* pOut_full = nullptr)
	{
		if ((blk.m_error_flag) || (blk.m_solid_color_flag_hdr))
			return false;
		if (!blk.m_solid_color_flag_ldr)
		{
			if ((blk.m_num_partitions < 1) || (blk.m_num_partitions > astc_helpers::MAX_PARTITIONS))
				return false;
			for (uint32_t i = 0; i < blk.m_num_partitions; i++)
				if (!astc_helpers::is_cem_ldr(blk.m_color_endpoint_modes[i]))
					return false;
		}
		const bool full = is_full_block(enc_out, blk);
		if ((full) && (!allow_full))
			return false;
		astc_helpers::astc_block pb;
		if (!astc_helpers::pack_astc_block(pb, blk))
			return false;
		if (!full)
			debug_check_canonical_seed(enc_out, blk);
		memcpy(pBytes, &pb, 16);
		if (pOut_full)
			*pOut_full = full;
		return true;
	}

	// Decodes any candidate: subset blocks with the shared LRDO decode (lrdo::decode_cand()), full ASTC blocks with the standard decoder.
	// full: is_full_block(blk) (candidates cache it in cand::m_full)
	static bool decode_any(const lrdo::block_ctx& bc, const astc_helpers::log_astc_block& blk, color_rgba* pPixels, bool full)
	{
		if (full)
			return astc_helpers::decode_block(blk, pPixels, bc.m_pLd->m_block_width, bc.m_pLd->m_block_height, bc.m_dec_mode);
		return lrdo::decode_cand(bc, blk, pPixels);
	}

	// Debug builds: an emitted block's bytes unpack, repack to the identical bytes, and decode with the standard decoder (decode_block() on the
	// unpacked bytes). Subset blocks: also logically the selected block, in the XUASTC subset, and the standard decode gives exactly the pixels of the
	// encoder's own decode (decode_block_xuastc_ldr(), what lrdo::decode_cand() uses) in the file's decode profile (dec_mode: sRGB8 for sRGB files, LDR8
	// for linear). Full ASTC blocks: the standard decode of the unpacked bytes equals the decode of the selected block.
	static bool debug_check_emitted(const ldr_astc_block_encode_image_output& enc_out, const astc_helpers::log_astc_block& blk, bool full, const uint8_t* pBytes,
		uint32_t bw, uint32_t bh, astc_helpers::decode_mode dec_mode)
	{
		astc_helpers::log_astc_block u;
		if (!astc_helpers::unpack_block(pBytes, u, bw, bh))
			return false;
		astc_helpers::astc_block rp;
		if (!astc_helpers::pack_astc_block(rp, u))
			return false;
		if (memcmp(&rp, pBytes, 16) != 0)
			return false;
		BASISU_NOTE_UNUSED(enc_out);
		BASISU_ASSERT(full == is_full_block(enc_out, blk));
		if (full)
		{
			color_rgba std_pixels[astc_helpers::MAX_BLOCK_PIXELS], enc_pixels[astc_helpers::MAX_BLOCK_PIXELS];
			if ((!astc_helpers::decode_block(u, std_pixels, bw, bh, dec_mode)) || (!astc_helpers::decode_block(blk, enc_pixels, bw, bh, dec_mode)))
				return false;
			return memcmp(std_pixels, enc_pixels, sizeof(color_rgba) * bw * bh) == 0;
		}
		if (!astc_helpers::is_block_xuastc_ldr(u))
			return false;
		if (!compare_log_blocks_for_equality(u, blk))
			return false;
		color_rgba std_pixels[astc_helpers::MAX_BLOCK_PIXELS], enc_pixels[astc_helpers::MAX_BLOCK_PIXELS];
		if (!astc_helpers::decode_block(u, std_pixels, bw, bh, dec_mode))
			return false;
		if (!astc_helpers::decode_block_xuastc_ldr(blk, enc_pixels, bw, bh, dec_mode))
			return false;
		return memcmp(std_pixels, enc_pixels, sizeof(color_rgba) * bw * bh) == 0;
	}

	enum
	{
		cKindToday = 0, cKindEncoder, cKindLeft, cKindUp, cKindUpLeft, cKindUpRight, cKindRecent, cKindSolid, cKindReuseEndpoints, cKindReuseWeights,
		cKindReuseConfig, cKindSnapEndpoints, cKindSnapWeights, cKindReuseConfigSnapped, cKindHistCopy, cKindFull, cKindTotal
	};
	static const char* g_kind_names[cKindTotal] = { "today's block", "other encoder cand", "copy left", "copy up", "copy up-left", "copy up-right", "copy recent", "solid",
		"neighbour cfg+endpoints, weights refit", "neighbour cfg+weights, endpoints refit", "neighbour cfg, fresh fit", "endpoints snapped", "weights snapped",
		"neighbour cfg, fresh fit, endpoints snapped", "copy of a history / config-index source", "full ASTC cand" };

	// The strip count, mirroring XUASTC LDR's xuastc_ldr_calc_num_stripes() (basisu_astc_ldr_encode.cpp; a read-only copy, as that function is defined
	// after this file is included): levels with <= 64 blocks: 1; max_stripes < 2: 1; force_stripes: that many; else min(max_stripes, ceil(blocks / 2048),
	// rows / 16); clamped to 16 and to the stripe row granularity. XUASTC's constants: XUASTC_LDR_MIN_STRIPED_LEVEL_BLOCKS 64,
	// XUASTC_LDR_MIN_BLOCKS_PER_STRIPE 2048, XUASTC_LDR_MIN_STRIPE_ROWS 16.
	static uint32_t lz_calc_num_strips(uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t block_height, uint32_t max_stripes, uint32_t force_stripes)
	{
		const uint64_t total_blocks = (uint64_t)num_blocks_x * num_blocks_y;
		if ((total_blocks <= 64) || (max_stripes < 2))
			return 1;
		uint32_t n;
		if (force_stripes)
			n = force_stripes;
		else
			n = (uint32_t)basisu::minimum<uint64_t>(max_stripes, (total_blocks + 2048 - 1) / 2048, num_blocks_y / 16);
		const uint32_t R = basist::astc_ldr_t::xuastc_ldr_stripe_row_granularity(block_height);
		n = basisu::minimum<uint32_t>(n, (num_blocks_y + R - 1) / R, basist::astc_ldr_t::XUASTC_LDR_MAX_STRIPES);
		return (n < 2) ? 1 : n;
	}

	// The strips' first rows (pFirst_row[num_strips + 1], the last entry = num_blocks_y), split as XUASTC LDR's xuastc_ldr_calc_stripe_rows() does
	// (as evenly as possible in units of the stripe row granularity).
	static void lz_calc_strip_rows(uint32_t num_blocks_y, uint32_t block_height, uint32_t num_strips, uint32_t* pFirst_row)
	{
		const uint32_t R = basist::astc_ldr_t::xuastc_ldr_stripe_row_granularity(block_height);
		const uint32_t total_units = (num_blocks_y + R - 1) / R;
		BASISU_ASSERT((num_strips >= 1) && (num_strips <= total_units));
		pFirst_row[0] = 0;
		for (uint32_t i = 0; i < num_strips; i++)
			pFirst_row[i + 1] = (i == (num_strips - 1)) ? num_blocks_y : ((((i + 1) * total_units) / num_strips) * R);
	}

	// Byte ranges of a non-solid block's fields in pack_astc_block()'s layout (design doc 5.3): endpoints [ep_first, ep_end) (from bit 17 for 1 partition,
	// 29 for more), weights [w_first, 16) (written from bit 127 down). XUASTC subset: all CEMs equal.
	static void get_field_bytes(const astc_helpers::log_astc_block& blk, uint32_t& ep_first, uint32_t& ep_end, uint32_t& w_first)
	{
		const uint32_t P = (blk.m_num_partitions == 1) ? 17 : 29;
		const uint32_t nv = blk.m_num_partitions * astc_helpers::get_num_cem_values(blk.m_color_endpoint_modes[0]);
		const uint32_t E = astc_helpers::get_ise_sequence_bits(nv, blk.m_endpoint_ise_range);
		const uint32_t W = astc_helpers::get_ise_sequence_bits(blk.m_grid_width * blk.m_grid_height * (blk.m_dual_plane ? 2 : 1), blk.m_weight_ise_range);
		ep_first = P / 8;
		ep_end = basisu::minimum<uint32_t>(16, (P + E + 7) / 8);
		w_first = (W >= 128) ? 0 : ((128 - W) / 8);
	}

	static inline uint32_t common_prefix_len(const uint8_t* a, const uint8_t* b)
	{
		uint32_t l = 0;
		while ((l < 16) && (a[l] == b[l]))
			l++;
		return l;
	}

	static inline uint32_t common_suffix_len(const uint8_t* a, const uint8_t* b)
	{
		uint32_t l = 0;
		while ((l < 16) && (a[15 - l] == b[15 - l]))
			l++;
		return l;
	}

	// Candidate generator (c): a neighbour's config and weights, with new endpoints fitted to this block's pixels for those (fixed) weights
	// (astc_ldr::cem_encode_pixels() with forced weights, as lrdo::refit_endpoints() does). 1 partition only. Returns false if it doesn't apply.
	static bool fit_endpoints_for_weights(const xuastc_ldr_level_ctx& ctx, const astc_ldr::pixel_stats_t& pixel_stats, astc_helpers::log_astc_block& blk)
	{
		if ((blk.m_solid_color_flag_ldr) || (blk.m_num_partitions != 1))
			return false;
		const uint32_t bw = ctx.m_block_width, bh = ctx.m_block_height, gw = blk.m_grid_width, gh = blk.m_grid_height;
		const uint32_t num_planes = blk.m_dual_plane ? 2 : 1;
		if (((gw * gh * num_planes) > astc_helpers::MAX_GRID_WEIGHTS) || ((bw * bh) > astc_helpers::MAX_BLOCK_PIXELS))
			return false;

		const auto& dequant_tab = astc_helpers::g_dequant_tables.get_weight_tab(blk.m_weight_ise_range).m_ISE_to_val;
		uint8_t g0[astc_helpers::MAX_GRID_WEIGHTS] = { }, g1[astc_helpers::MAX_GRID_WEIGHTS] = { };
		uint8_t up0[astc_helpers::MAX_BLOCK_PIXELS] = { }, up1[astc_helpers::MAX_BLOCK_PIXELS] = { };
		for (uint32_t i = 0; i < gw * gh; i++)
		{
			g0[i] = (uint8_t)dequant_tab[blk.m_weights[i * num_planes]];
			if (num_planes > 1)
				g1[i] = (uint8_t)dequant_tab[blk.m_weights[i * 2 + 1]];
		}
		astc_helpers::upsample_weight_grid(bw, bh, gw, gh, g0, up0);
		if (num_planes > 1)
			astc_helpers::upsample_weight_grid(bw, bh, gw, gh, g1, up1);

		astc_ldr::cem_encode_params p(ctx.m_enc_cfg.m_cem_enc_params);
		p.m_pForced_weight_vals0 = up0;
		if (num_planes > 1)
			p.m_pForced_weight_vals1 = up1;
		uint8_t ep[astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
		uint8_t w0[astc_helpers::MAX_BLOCK_PIXELS], w1[astc_helpers::MAX_BLOCK_PIXELS];
		bool try_direct = false;
		const int ccs = blk.m_dual_plane ? (int)blk.m_color_component_selector : -1;
		if (astc_ldr::cem_encode_pixels(blk.m_color_endpoint_modes[0], ccs, pixel_stats, p, blk.m_endpoint_ise_range, astc_helpers::BISE_64_LEVELS, ep, w0, w1, UINT64_MAX,
			ctx.m_enc_cfg.m_use_blue_contraction, &try_direct) == UINT64_MAX)
			return false;
		memcpy(blk.m_endpoints, ep, astc_helpers::get_num_cem_values(blk.m_color_endpoint_modes[0]));
		return true;
	}


	struct cand
	{
		astc_helpers::log_astc_block m_blk;
		uint8_t m_bytes[16];
		uint32_t m_kind = 0;
		uint64_t m_dist = 0;
		float m_bits = 0.0f;
		double m_j = 0.0;
		bool m_valid = false;		// evaluated (decoded)
		int m_src = -1;				// cKindReuseConfig: the source (index into the source list) whose config it reuses
		bool m_hist = false;		// made from a history source or a config index source (statistics)
		bool m_idx = false;			// made from a config index source (statistics)
		bool m_full = false;		// outside the strict subset (is_full_block()): a full ASTC candidate or a whole-block copy of an emitted one; never refit or snapped
		uint8_t m_full_rank = 0xFF;	// full ASTC candidates (cKindFull, subset or not): astcg rank (0 = best WSSE); 0xFF = not from the full encoder (statistics)
	};

	// Selection statistics of one block row. A strip pass writes only its rows; the seam pass replaces the rows it re-codes; the level's
	// statistics are the sum over the rows (so they describe the emitted blocks, whichever pass chose them).
	struct row_stats
	{
		uint64_t m_blocks = 0, m_changed = 0, m_cands = 0, m_gate_fail = 0, m_today_gate_fail = 0, m_decode_fail = 0, m_gradient = 0;
		uint64_t m_kind[cKindTotal] = { };
		uint64_t m_bits_today_x1000 = 0, m_bits_sel_x1000 = 0, m_bits_today_stream_x1000 = 0;
		uint64_t m_lit_bytes = 0, m_match_bytes = 0, m_rep_bytes = 0, m_cont_bytes = 0, m_matches = 0, m_whole_block = 0;
		uint64_t m_seam_recoded = 0, m_seam_diff = 0;	// seam pass: blocks re-coded, and of those, blocks that differ from the first pass
		uint64_t m_snap_tries = 0, m_snap_variants = 0;	// snapping: variants evaluated, variants kept as candidates
		uint64_t m_hist_srcs = 0, m_hist_sel = 0;		// history sources found; blocks whose selection was made from one (or from an index source)
		uint64_t m_idx_srcs = 0, m_idx_sel = 0;			// config index sources found; blocks whose selection was made from one
		// full ASTC candidates: blocks offered one (rank 0), of those outside the subset, gate failures (expected 0), selected blocks outside the subset,
		// extras dropped as byte-identical to an earlier candidate; per rank: offered (after dedup) and selected, [0] outside the subset, [1] in it
		uint64_t m_full_offered = 0, m_full_non_subset_offered = 0, m_full_gate_fail = 0, m_full_non_subset_sel = 0, m_full_extra_dedup = 0;
		uint64_t m_full_copy_sel = 0;	// selected blocks outside the subset that are whole-block copies (neighbour, recent, history; not cKindFull)
		uint64_t m_full_offered_rank[2][cFullCandsK] = { }, m_full_sel_rank[2][cFullCandsK] = { };

		void add(const row_stats& o)
		{
			m_blocks += o.m_blocks; m_changed += o.m_changed; m_cands += o.m_cands; m_gate_fail += o.m_gate_fail; m_today_gate_fail += o.m_today_gate_fail;
			m_decode_fail += o.m_decode_fail; m_gradient += o.m_gradient;
			for (uint32_t k = 0; k < cKindTotal; k++)
				m_kind[k] += o.m_kind[k];
			m_bits_today_x1000 += o.m_bits_today_x1000; m_bits_sel_x1000 += o.m_bits_sel_x1000; m_bits_today_stream_x1000 += o.m_bits_today_stream_x1000;
			m_lit_bytes += o.m_lit_bytes; m_match_bytes += o.m_match_bytes; m_rep_bytes += o.m_rep_bytes; m_cont_bytes += o.m_cont_bytes; m_matches += o.m_matches;
			m_whole_block += o.m_whole_block;
			m_seam_recoded += o.m_seam_recoded; m_seam_diff += o.m_seam_diff;
			m_snap_tries += o.m_snap_tries; m_snap_variants += o.m_snap_variants;
			m_hist_srcs += o.m_hist_srcs; m_hist_sel += o.m_hist_sel;
			m_idx_srcs += o.m_idx_srcs; m_idx_sel += o.m_idx_sel;
			m_full_offered += o.m_full_offered; m_full_non_subset_offered += o.m_full_non_subset_offered; m_full_gate_fail += o.m_full_gate_fail;
			m_full_non_subset_sel += o.m_full_non_subset_sel; m_full_extra_dedup += o.m_full_extra_dedup; m_full_copy_sel += o.m_full_copy_sel;
			for (uint32_t t = 0; t < 2; t++)
			{
				for (uint32_t k = 0; k < cFullCandsK; k++)
				{
					m_full_offered_rank[t][k] += o.m_full_offered_rank[t][k];
					m_full_sel_rank[t][k] += o.m_full_sel_rank[t][k];
				}
			}
		}
	};

	// Debug checks and seam pass counters (summed over every strip pass)
	struct level_stats
	{
		std::atomic<uint64_t> m_dbg_checked{ 0 }, m_dbg_failed{ 0 }, m_dbg_recon_checked{ 0 }, m_dbg_recon_failed{ 0 };
		std::atomic<uint64_t> m_seam_strips{ 0 }, m_seam_converged{ 0 }, m_seam_rows{ 0 };
	};

	// The rate model's parameters (the same for every strip of a level)
	struct model_params
	{
		uint32_t m_min_match = 4, m_window_log = 17;
		float m_lambda_mult = 1.0f;
		uint32_t m_warmup_bytes = 0;
		bool m_model_today_stream = false;	// -debug statistics: also model today's blocks as a stream (a second model fed with the baseline bytes)
		effort_params m_ep = g_effort_params[3];
	};

	// One strip pass over block rows [m_first_row, m_end_row).
	// First pass (m_pPass1_blocks == nullptr): a cold LZ model (or a warm-up with today's bytes, R1); the rows above the strip are today's blocks.
	// Seam pass: re-codes at most the strip's first m_seam_max_rows rows after its predecessor's output. It reads only predecessor rows
	// [m_hist_first_row, m_first_row), which the predecessor's own seam pass never re-codes (plain_astc_lz_rdo() caps every seam pass below the rows its
	// successor reads), so those predecessor rows are final: the LZ model is primed by parsing their bytes (statistics, repeat offsets and a match continuing into the
	// strip; final bytes, but only a suffix of Zstd's window, parsed from a cold model at m_hist_first_row), the rows above the strip and the recent blocks come from them, and the strip's first-pass blocks are
	// candidates. It stops once cSeamConvergeRows consecutive rows come out identical to the first pass (the rest of the strip keeps its first-pass
	// blocks). Every seam pass reads only first-pass output (copies), so the result doesn't depend on the order or thread the strips run on.
	struct strip_job
	{
		uint32_t m_first_row = 0, m_end_row = 0;
		const vector2D<astc_helpers::log_astc_block>* m_pPass1_blocks = nullptr;
		const basisu::vector<uint8_t>* m_pPass1_bytes = nullptr;
		const basisu::vector<uint8_t>* m_pPass1_kinds = nullptr;
		const vector2D<astc_helpers::log_astc_block>* m_pFull_blocks = nullptr;	// full ASTC candidates (rank 0), or nullptr
		const full_cand_extras* m_pFull_extras = nullptr;							// full ASTC candidates ranks 1.., or nullptr
		uint32_t m_hist_first_row = 0;
		uint32_t m_seam_max_rows = 0;	// seam pass: re-code at most this many rows
	};

	// Codes one strip pass. Writes only its rows of coded_blocks / coded_bytes / sel_kinds / rstats.
	// MODEL: lz_model_r1 or lz_model_r2.
	template<typename MODEL>
	static bool code_strip(const lrdo::level_data& ld, const xuastc_ldr_level_ctx& ctx, const ldr_astc_block_encode_image_output& enc_out,
		const vector2D<astc_helpers::log_astc_block>& baseline_blocks, const basisu::vector<uint8_t>& baseline_bytes, const strip_job& job, const model_params& mp,
		vector2D<astc_helpers::log_astc_block>& coded_blocks, basisu::vector<uint8_t>& coded_bytes, basisu::vector<uint8_t>& sel_kinds,
		basisu::vector<row_stats>& rstats, level_stats& stats)
	{
		const uint32_t bw = ld.m_block_width, bh = ld.m_block_height, nbx = ld.m_num_blocks_x;
		const uint32_t first_row = job.m_first_row, end_row = job.m_end_row;
		const bool seam = (job.m_pPass1_blocks != nullptr);
		BASISU_ASSERT((!seam) || ((job.m_pPass1_bytes) && (job.m_pPass1_kinds) && (first_row) && (job.m_hist_first_row < first_row)));
		if ((seam) && (!job.m_seam_max_rows))
			return true;
		const vector2D<astc_helpers::log_astc_block>& above_blocks = seam ? *job.m_pPass1_blocks : baseline_blocks; // the blocks above the strip
		const basisu::vector<uint8_t>& above_bytes = seam ? *job.m_pPass1_bytes : baseline_bytes; // (their bytes)
		const bool dbg_checks =
#if BASISU_DEBUG_CHECKS
			true;
#else
			false;
#endif

		lrdo::stripe_state st;
		if (!st.init(ld, first_row, end_row))
			return false;

		lrdo::block_ctx bc;
		bc.m_pCtx = &ctx;
		bc.m_pLd = &ld;
		bc.m_pSt = &st;
		bc.m_stripe_first_row = first_row;
		bc.m_dec_mode = ctx.m_enc_cfg.m_cem_enc_params.m_decode_mode_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;

		// LZ model
		const size_t strip_first_block = (size_t)first_row * nbx;
		const size_t strip_blocks = (size_t)(end_row - first_row) * nbx;
		std::unique_ptr<MODEL> pModel(new (std::nothrow) MODEL), pToday_model;
		if (!pModel)
			return false;
		pModel->set_chain_probes(mp.m_ep.m_chain_probes);
		if (seam)
		{
			// primed with the predecessor's first-pass bytes, parsed block by block
			const size_t hist_first_block = (size_t)job.m_hist_first_row * nbx;
			const size_t hist_blocks = strip_first_block - hist_first_block;
			const uint8_t* pHist = &(*job.m_pPass1_bytes)[hist_first_block * 16];
			if (!pModel->init(mp.m_min_match, mp.m_window_log, nbx * 16, (hist_blocks + strip_blocks) * 16))
				return false;
			pModel->set_literal_prior(pHist, hist_blocks * 16);
			for (size_t i = 0; i < hist_blocks; i++)
				pModel->commit(pHist + i * 16);
		}
		else
		{
			// warmed with up to m_warmup_bytes of today's bytes before the strip (R2: none by default; deterministic; the real previous strip may differ)
			const size_t warm_blocks = basisu::minimum<size_t>(strip_first_block, mp.m_warmup_bytes / 16);
			// The literal prior (R2): the warm-up bytes, or the strip's own first baseline bytes when there's no warm-up (both are today's bytes)
			const uint8_t* pPrior = warm_blocks ? &baseline_bytes[(strip_first_block - warm_blocks) * 16] : &baseline_bytes[strip_first_block * 16];
			const size_t prior_bytes = (warm_blocks ? warm_blocks : strip_blocks) * 16;
			if (!pModel->init(mp.m_min_match, mp.m_window_log, nbx * 16, (warm_blocks + strip_blocks) * 16))
				return false;
			if (mp.m_model_today_stream)
			{
				pToday_model.reset(new (std::nothrow) MODEL);
				if (!pToday_model)
					return false;
				pToday_model->set_chain_probes(mp.m_ep.m_chain_probes);
				if (!pToday_model->init(mp.m_min_match, mp.m_window_log, nbx * 16, (warm_blocks + strip_blocks) * 16))
					return false;
			}
			for (MODEL* pM : { pModel.get(), pToday_model.get() })
			{
				if (!pM)
					continue;
				pM->set_literal_prior(pPrior, prior_bytes);
				if (warm_blocks)
					pM->warm(&baseline_bytes[(strip_first_block - warm_blocks) * 16], warm_blocks * 16);
			}
		}
		MODEL& model = *pModel;

		// the most recent distinct emitted blocks (ring, newest at recent_next - 1)
		// (full blocks outside the subset too: whole-block copy candidates only, never snapping targets; recent_full[] caches is_full_block())
		astc_helpers::log_astc_block recent[cMaxRecentBlocks];
		uint8_t recent_bytes[cMaxRecentBlocks][16];
		bool recent_full[cMaxRecentBlocks];
		const uint32_t max_recent = basisu::clamp<uint32_t>(mp.m_ep.m_recent, 1, cMaxRecentBlocks);
		uint32_t num_recent = 0, recent_next = 0;
		auto push_recent = [&](const astc_helpers::log_astc_block& blk, const uint8_t* pBytes, bool full)
		{
			for (uint32_t i = 0; i < num_recent; i++)
				if (memcmp(recent_bytes[i], pBytes, 16) == 0)
					return;
			recent[recent_next] = blk;
			memcpy(recent_bytes[recent_next], pBytes, 16);
			recent_full[recent_next] = full;
			recent_next = (recent_next + 1) % max_recent;
			num_recent = basisu::minimum(num_recent + 1, max_recent);
		};
		// is_full_block() of this pass's emitted blocks (rows [first_row, end_row)), for the neighbour sources
		basisu::vector<uint8_t> strip_full;
		if (!strip_full.try_resize((size_t)(end_row - first_row) * nbx))
			return false;

		// The config index (newest first): the seam pass's history rows, then every block this pass emits
		basisu::vector<int32_t> cfg_head, cfg_prev;
		basisu::vector<const astc_helpers::log_astc_block*> cfg_blk;
		const size_t cfg_cap = ((size_t)(end_row - (seam ? job.m_hist_first_row : first_row)) + 1) * nbx;
		if ((!cfg_head.try_resize(1u << cCfgIndexHashBits)) || (!cfg_prev.try_reserve(cfg_cap)) || (!cfg_blk.try_reserve(cfg_cap)))
			return false;
		for (uint32_t i = 0; i < cfg_head.size(); i++)
			cfg_head[i] = -1;
		auto cfg_insert = [&](const astc_helpers::log_astc_block* pB, bool full)
		{
			if (full)	// (the config index is subset only)
				return;
			const uint32_t h = cfg_index_hash(*pB);
			cfg_prev.push_back(cfg_head[h]);
			cfg_head[h] = (int32_t)cfg_blk.size();
			cfg_blk.push_back(pB);
		};
		if (seam)
		{
			for (uint32_t by = job.m_hist_first_row; by < first_row; by++)
				for (uint32_t bx = 0; bx < nbx; bx++)
					if (!above_blocks(bx, by).m_solid_color_flag_ldr)
						cfg_insert(&above_blocks(bx, by), is_full_block(ctx.m_enc_out, above_blocks(bx, by)));
		}

		if (seam)
		{
			// The predecessor's last row(s): the recent blocks, and the reconstruction above the strip (the apron row: the first pass, not today's blocks)
			for (uint32_t by = basisu::maximum<uint32_t>(job.m_hist_first_row, (first_row >= 2) ? (first_row - 2) : 0); by < first_row; by++)
				for (uint32_t bx = 0; bx < nbx; bx++)
					push_recent(above_blocks(bx, by), &above_bytes[((size_t)bx + (size_t)by * nbx) * 16], is_full_block(ctx.m_enc_out, above_blocks(bx, by)));
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
				if (!decode_any(bc, above_blocks(bx, first_row - 1), pixels, is_full_block(ctx.m_enc_out, above_blocks(bx, first_row - 1))))
					return false;
				st.m_recon.set_block_clipped(pixels, bx * bw, (first_row - 1) * bh - st.m_recon_y0, bw, bh);
			}
			// (the strip's own rows below keep today's decode, as in the first pass: measured better than the first pass's blocks, which the seam pass
			// re-codes anyway; step 4 final.md)
		}

		// (cands is reused by every block. 128 covers most blocks; effort 3's worst case is about 134, more at effort 10. Every push is a
		// try_push_back(): growth that fails ends the job cleanly (cand_alloc_failed) instead of aborting.)
		basisu::vector<cand> cands;
		if (!cands.try_reserve(128))
			return false;
		bool cand_alloc_failed = false;

		uint64_t s_dbg_checked = 0, s_dbg_failed = 0, s_dbg_recon_checked = 0, s_dbg_recon_failed = 0;
		const uint32_t max_rows = seam ? basisu::minimum<uint32_t>(job.m_seam_max_rows, end_row - first_row) : (end_row - first_row);
		uint32_t rows_coded = 0, same_rows = 0;
		bool converged = false;

		for (uint32_t by = first_row; by < first_row + max_rows; by++)
		{
			row_stats rs;
			bool row_same = true;

			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				bc.m_bx = bx;
				bc.m_by = by;
				const uint32_t bi = bx + by * nbx;
				bc.m_lambda = ld.m_block_lambda[bi] * mp.m_lambda_mult;
				bc.m_dweight = ld.m_block_dweight[bi];

				const auto& blk_info = enc_out.m_image_block_info(bx, by);

				// The original around the block (seam term)
				if (ld.m_t.m_seam_weight > 0.0f)
					st.m_orig_staging.blit_clamped(*ld.m_pOrig_img, (int)(bx * bw) - (int)bw, (int)(by * bh) - (int)bh, bw * 3, bh * 3, 0, 0);

				// Gradient guard, exactly as select_block() (weight DCT is always off for plain ASTC): on a gradient block no solid candidate is made, and the
				// pick ignores solid candidates and copies of the previous block (LRDO's RUN: left, or up in column 0) other than today's block, except a copy
				// that dominates the pick (lower J, no higher D; see the pick below and select_block()).
				const bool gradient_block = (!ctx.m_enc_cfg.m_use_dct) && lrdo::is_gradient_block(ld, bx, by);
				if (gradient_block)
					rs.m_gradient++;

				cands.resize(0);

				auto add_cand = [&](const astc_helpers::log_astc_block& blk, uint32_t kind, bool allow_full = false) -> bool
				{
					cand c;
					bool full = false;
					if (!gate_and_pack(ctx.m_enc_out, blk, c.m_bytes, allow_full, &full))
					{
						if (kind == cKindFull)
						{
							rs.m_full_gate_fail++;	// (counted here only, not in m_gate_fail)
							return true;
						}
						if ((kind == cKindToday) && (cands.empty()))
						{
							// Never expected: today's block is the encoder's chosen block, which is always in the XUASTC LDR subset (init_level() already
							// decoded it with decode_block_xuastc_ldr()). It must pass the strict gate: it is the strip's baseline (a neighbour, refit source and the
							// fallback pick), which the subset-only machinery needs, so fail.
							rs.m_today_gate_fail++;
							BASISU_ASSERT(0);
							fmt_error_printf("ASTC LDR LZ-RDO: the encoder's block ({}, {}) fails the validity gate\n", bx, by);
							return false;
						}
						rs.m_gate_fail++;
						return true;
					}
					// (dedup on the packed bytes alone: the same bytes are the same block)
					for (uint32_t i = 0; i < cands.size(); i++)
						if (memcmp(cands[i].m_bytes, c.m_bytes, 16) == 0)
							return true;
					c.m_blk = blk;
					c.m_kind = kind;
					c.m_full = full;
					if (!cands.try_push_back(c))
					{
						if (!cand_alloc_failed)
							fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
						cand_alloc_failed = true;
						return false;
					}
					return true;
				};

				// G0: today's block (index 0); seam pass: the first pass's block (with the kind that chose it); the encoder's other candidates
				const astc_helpers::log_astc_block& today = baseline_blocks(bx, by);
				if (!add_cand(today, cKindToday))
					return false;
				if (seam)
				{
					if (!add_cand((*job.m_pPass1_blocks)(bx, by), (*job.m_pPass1_kinds)[bi], true))
						return false;
				}
				for (uint32_t i = 0; i < basisu::minimum<uint32_t>((uint32_t)blk_info.m_out_blocks.size(), mp.m_ep.m_enc_cands); i++)
					if (!add_cand(blk_info.m_out_blocks[i].m_log_blk, cKindEncoder))
						return false;
				// full ASTC candidates (rank 0, then the extras): read-only literal candidates, deduped against every earlier candidate
				if (job.m_pFull_blocks)
				{
					uint32_t num_extras = 0;
					const astc_helpers::log_astc_block* pExtras = job.m_pFull_extras ? job.m_pFull_extras->get(bi, num_extras) : nullptr;
					for (uint32_t r = 0; r <= num_extras; r++)
					{
						const astc_helpers::log_astc_block& fb = r ? pExtras[r - 1] : (*job.m_pFull_blocks)(bx, by);
						const bool fb_full = is_full_block(ctx.m_enc_out, fb);
						if (!r)
						{
							rs.m_full_offered++;
							if (fb_full)
								rs.m_full_non_subset_offered++;
						}
						const size_t num = cands.size();
						if (!add_cand(fb, cKindFull, true))
							return false;
						if (cands.size() > num)
						{
							cands.back().m_full_rank = (uint8_t)r;
							rs.m_full_offered_rank[fb_full ? 0 : 1][basisu::minimum<uint32_t>(r, cFullCandsK - 1)]++;
						}
						else
						{
							// already a candidate: the seam pass's first-pass block (a full ASTC candidate it chose) takes the rank; else a dropped duplicate
							astc_helpers::astc_block pb;
							int dup_i = -1;
							if (astc_helpers::pack_astc_block(pb, fb))
							{
								for (uint32_t i = 0; (i < cands.size()) && (dup_i < 0); i++)
									if (memcmp(cands[i].m_bytes, &pb, 16) == 0)
										dup_i = (int)i;
							}
							if ((dup_i >= 0) && (cands[dup_i].m_kind == cKindFull) && (cands[dup_i].m_full_rank == 0xFF))
							{
								cands[dup_i].m_full_rank = (uint8_t)r;
								rs.m_full_offered_rank[fb_full ? 0 : 1][basisu::minimum<uint32_t>(r, cFullCandsK - 1)]++;
							}
							else if ((r) && (dup_i >= 0))	// (an extra that failed the gate isn't a duplicate)
								rs.m_full_extra_dedup++;
						}
					}
				}

				// The block's pixel statistics (the image the encoders fitted), as select_block()
				{
					color_rgba block_pixels[astc_ldr::ASTC_LDR_MAX_BLOCK_PIXELS];
					ld.m_pOrig_img->extract_block_clamped(block_pixels, bx * bw, by * bh, bw, bh);
					st.m_pixel_stats.clear();
					st.m_pixel_stats.init(bw * bh, block_pixels);
				}
				const astc_ldr::pixel_stats_t& pixel_stats = st.m_pixel_stats;

				// Neighbours (emitted blocks; rows above the strip: today's blocks, or the first pass's in the seam pass): left, up, up-left, up-right
				auto nb = [&](int x, int y) -> const astc_helpers::log_astc_block*
				{
					if ((x < 0) || (y < 0) || (x >= (int)nbx))
						return nullptr;
					return ((uint32_t)y < first_row) ? &above_blocks(x, y) : &coded_blocks(x, y);
				};
				const astc_helpers::log_astc_block* pNbs[4] = { nb((int)bx - 1, (int)by), nb((int)bx, (int)by - 1), nb((int)bx - 1, (int)by - 1), nb((int)bx + 1, (int)by - 1) };
				const astc_helpers::log_astc_block* pPrev = bx ? pNbs[0] : pNbs[1]; // select_block()'s RUN reference (lrdo::eval_cand(): left, or up in column 0)
				auto nb_bytes_of = [&](int x, int y) -> const uint8_t*
				{
					if ((x < 0) || (y < 0) || (x >= (int)nbx))
						return nullptr;
					const size_t i = ((size_t)x + (size_t)y * nbx) * 16;
					return ((uint32_t)y < first_row) ? &above_bytes[i] : &coded_bytes[i];
				};
				const uint8_t* pPrev_bytes = bx ? nb_bytes_of((int)bx - 1, (int)by) : nb_bytes_of((int)bx, (int)by - 1); // (pPrev's bytes)
				// the sources: the 4 neighbours (may be nullptr), the history sources, then the config index's sources. srcs_full[]: outside the subset
				// (emitted full ASTC blocks): whole-block copies only, never refit, config reuse or snapping
				const astc_helpers::log_astc_block* srcs[4 + cMaxHistSources + cMaxIdxSources];
				bool srcs_full[4 + cMaxHistSources + cMaxIdxSources];
				const uint8_t* nbs_bytes[4] = { nb_bytes_of((int)bx - 1, (int)by), nb_bytes_of((int)bx, (int)by - 1), nb_bytes_of((int)bx - 1, (int)by - 1), nb_bytes_of((int)bx + 1, (int)by - 1) };
				{
					const int nxy[4][2] = { { (int)bx - 1, (int)by }, { (int)bx, (int)by - 1 }, { (int)bx - 1, (int)by - 1 }, { (int)bx + 1, (int)by - 1 } };
					for (uint32_t n = 0; n < 4; n++)
					{
						srcs[n] = pNbs[n];
						srcs_full[n] = false;
						if (pNbs[n])
							srcs_full[n] = ((uint32_t)nxy[n][1] < first_row) ? is_full_block(ctx.m_enc_out, *pNbs[n]) : (strip_full[(size_t)(nxy[n][1] - (int)first_row) * nbx + nxy[n][0]] != 0);
					}
				}

				// (step 4) history sources: the blocks at the model's block-aligned repeat offsets and block-aligned hash-chain hits on today's block's
				// prefix (emitted bytes, unpacked; kept only if they repack to the same bytes), distinct from the neighbours and each other
				astc_helpers::log_astc_block hist_src[cMaxHistSources];
				uint8_t hist_bytes[cMaxHistSources][16];
				bool hist_full[cMaxHistSources];
				uint32_t num_hist = 0;
				if ((cHistSources) && (mp.m_ep.m_hist_sources))
				{
					uint32_t dists[3 + cMaxHistHashHits];
					const uint32_t max_hist = basisu::minimum<uint32_t>(mp.m_ep.m_hist_sources, cMaxHistSources);
					uint32_t nd = 0, reps[3] = { 0, 0, 0 };
					model.get_rep_offsets(reps);
					for (uint32_t r = 0; r < 3; r++)
						if ((reps[r]) && (!(reps[r] & 15)))
							dists[nd++] = reps[r];
					nd += model.find_aligned_blocks(&baseline_bytes[(size_t)bi * 16], dists + nd, basisu::minimum<uint32_t>(mp.m_ep.m_hash_hits, cMaxHistHashHits));
					for (uint32_t d = 0; (d < nd) && (num_hist < max_hist); d++)
					{
						uint8_t hb[16], rb[16];
						astc_helpers::log_astc_block u;
						bool u_full = false;
						if ((!model.get_block_at(dists[d], hb)) || (!astc_helpers::unpack_block(hb, u, bw, bh)) || (!gate_and_pack(ctx.m_enc_out, u, rb, true, &u_full)) ||
							(memcmp(hb, rb, 16) != 0))
							continue;
						bool dup = false;
						for (uint32_t n = 0; (n < 4) && (!dup); n++)
							if ((srcs[n]) && (memcmp(nbs_bytes[n], hb, 16) == 0))
								dup = true;
						for (uint32_t h = 0; (h < num_hist) && (!dup); h++)
							if (memcmp(hist_bytes[h], hb, 16) == 0)
								dup = true;
						if (!dup)
						{
							hist_full[num_hist] = u_full;
							memcpy(hist_bytes[num_hist], hb, 16);
							hist_src[num_hist++] = u;
						}
					}
					rs.m_hist_srcs += num_hist;
				}
				uint32_t num_srcs = 4 + num_hist;
				for (uint32_t h = 0; h < num_hist; h++)
				{
					srcs[4 + h] = &hist_src[h];
					srcs_full[4 + h] = hist_full[h];
				}
				const uint32_t first_idx_src = num_srcs;
				{
					// the first m_idx_cands candidates (today's, then the encoder's): the closest emitted blocks with the same config, other endpoints
					const uint32_t num_look = basisu::minimum<uint32_t>(mp.m_ep.m_idx_cands, (uint32_t)blk_info.m_out_blocks.size() + 1);
					for (uint32_t c = 0; (c < num_look) && (num_srcs < 4 + cMaxHistSources + cMaxIdxSources); c++)
					{
						const astc_helpers::log_astc_block& cb = c ? blk_info.m_out_blocks[c - 1].m_log_blk : today;
						if (cb.m_solid_color_flag_ldr)
							continue;
						uint32_t found = 0;
						for (int32_t e = cfg_head[cfg_index_hash(cb)], steps = 0; (e >= 0) && (steps < 32) && (found < mp.m_ep.m_idx_per) &&
							(num_srcs < 4 + cMaxHistSources + cMaxIdxSources); e = cfg_prev[e], steps++)
						{
							const astc_helpers::log_astc_block* pT = cfg_blk[e];
							if ((!compare_log_block_configs(cb, *pT)) || (compare_log_block_configs_and_endpoints(cb, *pT)))
								continue;
							bool dup = false;
							for (uint32_t n = 0; (n < num_srcs) && (!dup); n++)
								if ((srcs[n]) && (!srcs_full[n]) && (compare_log_blocks_for_equality(*srcs[n], *pT)))
									dup = true;
							if (dup)
								continue;
							srcs_full[num_srcs] = false;
							srcs[num_srcs++] = pT;
							found++;
						}
					}
					rs.m_idx_srcs += num_srcs - first_idx_src;
				}
				auto add_src_cand = [&](const astc_helpers::log_astc_block& blk, uint32_t kind, uint32_t src, bool allow_full = false) -> bool
				{
					const size_t num = cands.size();
					if (!add_cand(blk, kind, allow_full))
						return false;
					if (cands.size() > num)
					{
						cands.back().m_src = (int)src;
						cands.back().m_hist = (src >= 4);
						cands.back().m_idx = (src >= first_idx_src);
					}
					return true;
				};

				// (a) whole-block copies of the sources and of the recent distinct blocks
				// (LRDO's m_run_cands switch: its RUN / REUSE_UP candidates)
				if (ld.m_t.m_run_cands)
				{
					for (uint32_t n = 0; n < num_srcs; n++)
						if (srcs[n])
							add_src_cand(*srcs[n], (n < 4) ? (cKindLeft + n) : (uint32_t)cKindHistCopy, n, srcs_full[n]);
					for (uint32_t i = 0; i < num_recent; i++)
					{
						const uint32_t ri = (recent_next + max_recent - 1 - i) % max_recent;
						add_cand(recent[ri], cKindRecent, recent_full[ri]);
					}
				}

				// (a) solid (block mean), unless a candidate offered above (the encoder's chosen block, cands[0], or one of the first m_enc_cands encoder
				// candidates) is solid already, never on gradient blocks (as select_block()). An encoder solid beyond m_enc_cands isn't offered, so it must not suppress this one.
				if ((ld.m_t.m_solid_cand) && (!gradient_block))
				{
					bool have_solid = today.m_solid_color_flag_ldr;
					for (uint32_t i = 0; (!have_solid) && (i < basisu::minimum<uint32_t>((uint32_t)blk_info.m_out_blocks.size(), mp.m_ep.m_enc_cands)); i++)
						if (blk_info.m_out_blocks[i].m_log_blk.m_solid_color_flag_ldr) { have_solid = true; break; }
					if (!have_solid)
					{
						astc_helpers::log_astc_block s;
						s.clear();
						s.m_solid_color_flag_ldr = true;
						// 8-bit block mean expanded to 16 bits, as the encoders' solid candidates
						for (uint32_t i = 0; i < 4; i++)
						{
							const uint32_t v = (!ld.m_has_alpha && (i == 3)) ? 255 : (uint32_t)clamp((int)std::round(pixel_stats.m_mean_f[i] * 255.0f), 0, 255);
							s.m_solid_color[i] = (uint16_t)(v | (v << 8));
						}
						add_cand(s, cKindSolid);
					}
				}

				// (b) a source's config+endpoints with the weights refit (lrdo::refit_weights(), shared); (c) a source's config+weights with the endpoints refit.
				// Neighbours and config-index sources always; history sources only when m_hist_refits (off at effort 0-1; effort 1's index source still gets both)
				uint32_t refit_srcs[4 + cMaxHistSources + cMaxIdxSources], num_refit_srcs = 0;
				for (uint32_t n = 0; (ld.m_t.m_neighbor_refits) && (n < num_srcs); n++)
				{
					const astc_helpers::log_astc_block* pNb = srcs[n];
					if ((!pNb) || (srcs_full[n]) || (pNb->m_solid_color_flag_ldr) || ((n >= 4) && (n < first_idx_src) && (!mp.m_ep.m_hist_refits)))
						continue;
					// (an earlier refit source with the same config + endpoints (weights refit) or config + weights (endpoints refit) gave the same block,
					// which add_cand() would drop as a duplicate: skip the refit)
					bool dup_ep = false, dup_w = false;
					for (uint32_t m = 0; m < num_refit_srcs; m++)
					{
						const astc_helpers::log_astc_block& o = *srcs[refit_srcs[m]];
						if (!compare_log_block_configs(*pNb, o))
							continue;
						const uint32_t nv = pNb->m_num_partitions * astc_helpers::get_num_cem_values(pNb->m_color_endpoint_modes[0]);
						const uint32_t nw = (pNb->m_dual_plane ? 2 : 1) * pNb->m_grid_width * pNb->m_grid_height;
						if (!memcmp(pNb->m_endpoints, o.m_endpoints, nv))
							dup_ep = true;
						if (!memcmp(pNb->m_weights, o.m_weights, nw))
							dup_w = true;
					}
					refit_srcs[num_refit_srcs++] = n;
					astc_helpers::log_astc_block b = *pNb;
					BASISU_ASSERT(!is_full_block(ctx.m_enc_out, *pNb)); // (refits: subset sources only)
					if (!dup_ep)
					{
						if (lrdo::refit_weights(bc, pixel_stats, b))
							add_src_cand(b, cKindReuseEndpoints, n);
					}
					if (!dup_w)
					{
						b = *pNb;
						if (fit_endpoints_for_weights(ctx, pixel_stats, b))
							add_src_cand(b, cKindReuseWeights, n);
					}
				}

				// (step 4) a neighbour's config with endpoints + weights fitted to this block (lrdo::refit_config(), shared): the header bytes match
				uint32_t cfg_srcs[4 + cMaxHistSources + cMaxIdxSources], num_cfg_srcs = 0;
				for (uint32_t n = 0; (cConfigReuse) && (mp.m_ep.m_cfg_reuse) && (n < num_srcs); n++)
				{
					const astc_helpers::log_astc_block* pNb = srcs[n];
					// (index sources share a candidate's config: a fresh fit of it is that candidate again)
					if ((!pNb) || (srcs_full[n]) || (pNb->m_solid_color_flag_ldr) || (n >= first_idx_src) || ((n >= 4) && (!mp.m_ep.m_hist_refits)))
						continue;
					// (an earlier source with the same config gave the same fresh fit: skip)
					bool dup_cfg = false;
					for (uint32_t m = 0; (m < num_cfg_srcs) && (!dup_cfg); m++)
						dup_cfg = compare_log_block_configs(*pNb, *srcs[cfg_srcs[m]]);
					if (dup_cfg)
						continue;
					cfg_srcs[num_cfg_srcs++] = n;
					astc_helpers::log_astc_block b;
					BASISU_ASSERT(!is_full_block(ctx.m_enc_out, *pNb)); // (refits: subset sources only)
					if (lrdo::refit_config(bc, pixel_stats, *pNb, b))
						add_src_cand(b, cKindReuseConfig, n);
				}

				// Evaluate: D (shared LRDO distortion of the decoded candidate), R (LZ model), J
				// bound_j: the caller only uses the candidate if its J < bound_j. Exact pruning: R first, then D accumulated row by row; once J can no
				// longer go below bound_j (J only grows with D), stop and return false (c.m_valid stays false). 1e300 = no bound (always fully evaluated).
				auto eval = [&](cand& c, double bound_j = 1e300) -> bool
				{
					color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
					c.m_bits = model.price(c.m_bytes);
					const double rate_j = (double)bc.m_lambda * (double)c.m_bits;	// (J below keeps the original expression, so its rounding is unchanged; rate_j <= J as D >= 0)
					uint64_t stop_err = UINT64_MAX;
					if (bound_j < 1e300)
					{
						if (rate_j >= bound_j)
							return false;	// (D >= 0)
						if (bc.m_dweight > 0.0)
						{
							// a conservative (late) stop: rounding can only delay the stop, never make it early; the exact test is redone below
							const double d = (bound_j - rate_j) / bc.m_dweight;
							if (d < 1.8e19)
								stop_err = (uint64_t)d + 2;
						}
					}
					if (!decode_any(bc, c.m_blk, pixels, c.m_full))
						return false;
					c.m_dist = lrdo::eval_distortion(bc, pixels, stop_err);
					c.m_j = bc.m_dweight * (double)c.m_dist + (double)bc.m_lambda * (double)c.m_bits;
					if (c.m_dist >= stop_err)
					{
						if (c.m_j >= bound_j)
							return false;	// (a partial D: J >= bound_j already, and the full J is no lower)
						// (never expected: the stop was conservative) the full distortion
						c.m_dist = lrdo::eval_distortion(bc, pixels);
						c.m_j = bc.m_dweight * (double)c.m_dist + (double)bc.m_lambda * (double)c.m_bits;
					}
					c.m_valid = true;
					return true;
				};
				for (uint32_t i = 0; i < cands.size(); i++)
				{
					if (!eval(cands[i]))
					{
						if (!i)
							return false;
						rs.m_decode_fail++;
					}
				}

				// (step 4) Snapping toward history blocks: variants of the best candidates whose endpoint values (a prefix, same config) or weight values
				// (a prefix in ISE order, same grid/range/planes) are copied from a neighbour or a recent block, so a byte run of the candidate matches that
				// block's bytes; steered by the candidate's parse (only fields with literal bytes). Each variant is a logical block, packed + gated + evaluated;
				// per (candidate, target, field) the lowest-J variant is kept if it beats the candidate.
				if ((cSnap) || (cConfigReuse >= 2))
				{
					// targets: the sources (neighbours, history sources, config-index sources), then the most recent distinct blocks, up to the effort's cap
					// (so many sources can leave no slot for recent blocks); all emitted, so in the LZ history (rows above a first-pass strip: not)
					const astc_helpers::log_astc_block* targets[cMaxSnapTargets];
					uint8_t target_bytes[cMaxSnapTargets][16];
					const uint32_t max_targets = basisu::minimum<uint32_t>(mp.m_ep.m_snap_targets, cMaxSnapTargets);
					uint32_t num_targets = 0;
					auto add_target = [&](const astc_helpers::log_astc_block* pT)
					{
						if ((!pT) || (pT->m_solid_color_flag_ldr) || (num_targets >= max_targets))
							return;
						for (uint32_t i = 0; i < num_targets; i++)
							if (compare_log_blocks_for_equality(*targets[i], *pT))
								return;
						if (!gate_and_pack(ctx.m_enc_out, *pT, target_bytes[num_targets]))
							return;
						targets[num_targets++] = pT;
					};
					for (uint32_t n = 0; n < num_srcs; n++)
						if (!srcs_full[n])
							add_target(srcs[n]);
					for (uint32_t i = 0; i < num_recent; i++)
					{
						const uint32_t ri = (recent_next + max_recent - 1 - i) % max_recent;
						if (!recent_full[ri])
							add_target(&recent[ri]);
					}

					// a variant: gate + pack + evaluate
					auto make_variant = [&](const astc_helpers::log_astc_block& blk, uint32_t kind, cand& c, double bound_j) -> bool
					{
						c = cand();
						if (!gate_and_pack(ctx.m_enc_out, blk, c.m_bytes))
						{
							rs.m_gate_fail++;
							return false;
						}
						c.m_blk = blk;
						c.m_kind = kind;
						return eval(c, bound_j);
					};
					auto push_variant = [&](const cand& c)
					{
						for (uint32_t i = 0; i < cands.size(); i++)
							if (memcmp(cands[i].m_bytes, c.m_bytes, 16) == 0)
								return;
						if (!cands.try_push_back(c))
						{
							if (!cand_alloc_failed)
								fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
							cand_alloc_failed = true;
							return;
						}
						rs.m_snap_variants++;
					};

					// Endpoint prefix snap toward T (same config): endpoint values [0, k) from T, weights kept; at each k where the matching byte prefix grows
					// (>= min match). The best k is then also tried with the weights refit (lrdo::refit_weights()).
					auto snap_endpoints = [&](const cand& base, const astc_helpers::log_astc_block& T, const uint8_t* pT_bytes, uint32_t kind)
					{
						const astc_helpers::log_astc_block& b = base.m_blk;
						BASISU_ASSERT((!base.m_full) && (!is_full_block(ctx.m_enc_out, T))); // (refits/snaps: subset blocks only)
						if ((b.m_solid_color_flag_ldr) || (!compare_log_block_configs(b, T)))
							return;
						const uint32_t nv = b.m_num_partitions * astc_helpers::get_num_cem_values(b.m_color_endpoint_modes[0]);
						if (!memcmp(b.m_endpoints, T.m_endpoints, nv))
							return;
						astc_helpers::log_astc_block x = b;
						cand best, c;
						best.m_j = 1e300;
						uint32_t last_len = 0;
						for (uint32_t k = 0; k < nv; k++)
						{
							if (x.m_endpoints[k] == T.m_endpoints[k])
								continue;
							x.m_endpoints[k] = T.m_endpoints[k];
							uint8_t xb[16];
							if (!gate_and_pack(ctx.m_enc_out, x, xb))
								continue;
							const uint32_t len = common_prefix_len(xb, pT_bytes);
							if ((len < mp.m_min_match) || (len <= last_len))
								continue;
							last_len = len;
							rs.m_snap_tries++;
							if ((make_variant(x, kind, c, best.m_j)) && (c.m_j < best.m_j))
								best = c;
						}
						if (best.m_j >= 1e300)
							return;
						astc_helpers::log_astc_block r = best.m_blk;
						rs.m_snap_tries++;
						if ((lrdo::refit_weights(bc, pixel_stats, r)) && (make_variant(r, kind, c, best.m_j)) && (c.m_j < best.m_j))
							best = c;
						if (best.m_j < base.m_j)
							push_variant(best);
					};

					// Weight prefix snap toward T (same grid, weight range, planes): weight values [0, m) (ISE order: the top bytes) from T, endpoints kept; at
					// each m where the matching byte suffix grows (>= min match). The best m is then also tried with the endpoints refit (1 partition).
					auto snap_weights = [&](const cand& base, const astc_helpers::log_astc_block& T, const uint8_t* pT_bytes)
					{
						const astc_helpers::log_astc_block& b = base.m_blk;
						BASISU_ASSERT((!base.m_full) && (!is_full_block(ctx.m_enc_out, T))); // (refits/snaps: subset blocks only)
						if ((b.m_solid_color_flag_ldr) || (b.m_grid_width != T.m_grid_width) || (b.m_grid_height != T.m_grid_height) ||
							(b.m_weight_ise_range != T.m_weight_ise_range) || (b.m_dual_plane != T.m_dual_plane))
							return;
						const uint32_t nw = b.m_grid_width * b.m_grid_height * (b.m_dual_plane ? 2 : 1);
						if (!memcmp(b.m_weights, T.m_weights, nw))
							return;
						astc_helpers::log_astc_block x = b;
						cand best, c;
						best.m_j = 1e300;
						uint32_t last_len = 0;
						for (uint32_t m = 0; m < nw; m++)
						{
							if (x.m_weights[m] == T.m_weights[m])
								continue;
							x.m_weights[m] = T.m_weights[m];
							uint8_t xb[16];
							if (!gate_and_pack(ctx.m_enc_out, x, xb))
								continue;
							const uint32_t len = common_suffix_len(xb, pT_bytes);
							if ((len < mp.m_min_match) || (len <= last_len))
								continue;
							last_len = len;
							rs.m_snap_tries++;
							if ((make_variant(x, cKindSnapWeights, c, best.m_j)) && (c.m_j < best.m_j))
								best = c;
						}
						if (best.m_j >= 1e300)
							return;
						astc_helpers::log_astc_block r = best.m_blk;
						rs.m_snap_tries++;
						if ((fit_endpoints_for_weights(ctx, pixel_stats, r)) && (make_variant(r, cKindSnapWeights, c, best.m_j)) && (c.m_j < best.m_j))
							best = c;
						if (best.m_j < base.m_j)
							push_variant(best);
					};

					const uint32_t num_base = (uint32_t)cands.size();

					// the best m_snap_bases candidates by J (non-solid, evaluated)
					uint32_t base_idx[cMaxSnapBaseCands];
					uint32_t num_bases = 0;
					const uint32_t max_bases = basisu::minimum<uint32_t>(mp.m_ep.m_snap_bases, cMaxSnapBaseCands);
					while ((cSnap) && (num_bases < max_bases))
					{
						int best_bi = -1;
						for (uint32_t i = 0; i < num_base; i++)
						{
							const cand& c = cands[i];
							if ((!c.m_valid) || (c.m_full) || (c.m_blk.m_solid_color_flag_ldr))
								continue;
							bool used = false;
							for (uint32_t j = 0; j < num_bases; j++)
								if (base_idx[j] == i) used = true;
							if ((!used) && ((best_bi < 0) || (c.m_j < cands[best_bi].m_j)))
								best_bi = (int)i;
						}
						if (best_bi < 0)
							break;
						base_idx[num_bases++] = (uint32_t)best_bi;
					}

					for (uint32_t bn = 0; bn < num_bases; bn++)
					{
						const cand base = cands[base_idx[bn]]; // (a copy: variants are appended to cands)
						parse_stats ps;
						model.price(base.m_bytes, &ps);
						uint32_t ep_first = 0, ep_end = 0, w_first = 16;
						get_field_bytes(base.m_blk, ep_first, ep_end, w_first);
						const uint32_t ep_mask = ((1u << ep_end) - 1) & ~((1u << ep_first) - 1), w_mask = 0xFFFFu & ~((1u << w_first) - 1);
						const bool want_ep = (cSnap & 1) && (ps.m_lit_mask & ep_mask);
						const bool want_w = (cSnap & 2) && (ps.m_lit_mask & w_mask);
						for (uint32_t t = 0; t < num_targets; t++)
						{
							if (want_ep)
								snap_endpoints(base, *targets[t], target_bytes[t], cKindSnapEndpoints);
							if (want_w)
								snap_weights(base, *targets[t], target_bytes[t]);
						}
					}

					// config reuse candidates: endpoints snapped toward the neighbour whose config they reuse
					for (uint32_t i = 0; (cConfigReuse >= 2) && (mp.m_ep.m_cfg_reuse >= 2) && (i < num_base); i++)
					{
						if ((cands[i].m_kind != cKindReuseConfig) || (cands[i].m_src < 0) || (!cands[i].m_valid))
							continue;
						const cand base = cands[i];
						uint8_t nb_bytes[16];
						if (gate_and_pack(ctx.m_enc_out, *srcs[base.m_src], nb_bytes))
							snap_endpoints(base, *srcs[base.m_src], nb_bytes, cKindReuseConfigSnapped);
					}
				}

				// (some add_cand() / push_variant() failures aren't returned above: a failed push (already reported) is caught here)
				if (cand_alloc_failed)
					return false;

				// Pick: min J (ties: the lower index; index 0 = today's block)
				int best_i = -1;
				double best_j = 1e300;
				for (uint32_t i = 0; i < cands.size(); i++)
				{
					const cand& c = cands[i];
					if (!c.m_valid)
						continue;
					if ((gradient_block) && (i) && ((c.m_blk.m_solid_color_flag_ldr) || ((pPrev_bytes) && (memcmp(c.m_bytes, pPrev_bytes, 16) == 0))))
						continue;
					if (c.m_j < best_j)
					{
						best_j = c.m_j;
						best_i = (int)i;
					}
				}
				// Gradient block: a copy of the previous block (never of a solid one: it decodes flat) replaces the pick only if it dominates it, lower J
				// and no higher D, as select_block()'s RUN exception
				if ((gradient_block) && (pPrev) && (!pPrev->m_solid_color_flag_ldr) && (best_i >= 0))
				{
					int run_i = -1;
					for (uint32_t i = 1; i < cands.size(); i++)
						if ((cands[i].m_valid) && (pPrev_bytes) && (memcmp(cands[i].m_bytes, pPrev_bytes, 16) == 0) && ((run_i < 0) || (cands[i].m_j < cands[run_i].m_j)))
							run_i = (int)i;
					if ((run_i >= 0) && (cands[run_i].m_j < best_j) && (cands[run_i].m_dist <= cands[best_i].m_dist))
						best_i = run_i;
				}
				BASISU_ASSERT(best_i >= 0);
				if (best_i < 0)
					best_i = 0;

				const cand& sel = cands[best_i];
				coded_blocks(bx, by) = sel.m_blk;
				memcpy(&coded_bytes[(size_t)bi * 16], sel.m_bytes, 16);
				sel_kinds[bi] = (uint8_t)sel.m_kind;

				if (dbg_checks)
				{
					s_dbg_checked++;
					const bool ok = debug_check_emitted(ctx.m_enc_out, sel.m_blk, sel.m_full, sel.m_bytes, bw, bh, bc.m_dec_mode);
					if (!ok)
						s_dbg_failed++;
					BASISU_ASSERT(ok);
				}

				// reconstruction
				{
					color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
					if (!decode_any(bc, sel.m_blk, pixels, sel.m_full))
						return false;
					st.m_recon.set_block_clipped(pixels, bx * bw, by * bh - st.m_recon_y0, bw, bh);
				}

				// LZ model + statistics
				parse_stats ps;
				model.commit(sel.m_bytes, &ps);
				if (pToday_model)
					rs.m_bits_today_stream_x1000 += (uint64_t)(basisu::maximum(0.0f, pToday_model->commit(&baseline_bytes[(size_t)bi * 16])) * 1000.0f);

				push_recent(sel.m_blk, sel.m_bytes, sel.m_full);
				strip_full[(size_t)(by - first_row) * nbx + bx] = sel.m_full;

				rs.m_blocks++;
				rs.m_cands += cands.size();
				if (best_i) rs.m_changed++;
				if (sel.m_hist) rs.m_hist_sel++;
				if (sel.m_idx) rs.m_idx_sel++;
				if (!sel.m_blk.m_solid_color_flag_ldr)
					cfg_insert(&coded_blocks(bx, by), sel.m_full);
				rs.m_kind[sel.m_kind]++;
				if (sel.m_full)
				{
					rs.m_full_non_subset_sel++;
					if (sel.m_kind != cKindFull)
						rs.m_full_copy_sel++;
				}
				if (sel.m_full_rank != 0xFF)
					rs.m_full_sel_rank[sel.m_full ? 0 : 1][basisu::minimum<uint32_t>(sel.m_full_rank, cFullCandsK - 1)]++;
				rs.m_bits_today_x1000 += (uint64_t)(basisu::maximum(0.0f, cands[0].m_bits) * 1000.0f); // (R2 prices can be slightly negative: adaptive code-cost deltas)
				rs.m_bits_sel_x1000 += (uint64_t)(basisu::maximum(0.0f, sel.m_bits) * 1000.0f);
				rs.m_lit_bytes += ps.m_lit_bytes; rs.m_match_bytes += ps.m_match_bytes; rs.m_rep_bytes += ps.m_rep_bytes; rs.m_cont_bytes += ps.m_cont_bytes; rs.m_matches += ps.m_num_matches;
				if (ps.m_whole_block_match) rs.m_whole_block++;
				if (seam)
				{
					rs.m_seam_recoded++;
					if (memcmp(sel.m_bytes, &(*job.m_pPass1_bytes)[(size_t)bi * 16], 16) != 0)
					{
						rs.m_seam_diff++;
						row_same = false;
					}
				}
			} // bx

			if (seam)
				rs.m_bits_today_stream_x1000 = rstats[by].m_bits_today_stream_x1000; // (statistics: today's stream stays the first pass's model)
			rstats[by] = rs;
			rows_coded++;

			if (seam)
			{
				same_rows = row_same ? (same_rows + 1) : 0;
				if (same_rows >= cSeamConvergeRows)
				{
					converged = true;
					break;
				}
			}
		} // by

		// Debug builds: the strip's reconstruction (what the distortion of later blocks saw as their neighbours) is exactly the decode of the emitted blocks
		if (dbg_checks)
		{
			for (uint32_t by = first_row; by < first_row + rows_coded; by++)
			{
				for (uint32_t bx = 0; bx < nbx; bx++)
				{
					color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
					bool ok = decode_any(bc, coded_blocks(bx, by), pixels, is_full_block(ctx.m_enc_out, coded_blocks(bx, by)));
					for (uint32_t y = 0; ok && (y < bh); y++)
					{
						const uint32_t py = by * bh + y;
						if (py >= ld.m_height) break;
						for (uint32_t x = 0; x < bw; x++)
						{
							const uint32_t px = bx * bw + x;
							if (px >= ld.m_width) break;
							if (!(st.m_recon(px, py - st.m_recon_y0) == pixels[x + y * bw])) { ok = false; break; }
						}
					}
					s_dbg_recon_checked++;
					if (!ok)
						s_dbg_recon_failed++;
					BASISU_ASSERT(ok);
				}
			}
		}

		stats.m_dbg_checked += s_dbg_checked; stats.m_dbg_failed += s_dbg_failed;
		stats.m_dbg_recon_checked += s_dbg_recon_checked; stats.m_dbg_recon_failed += s_dbg_recon_failed;
		if (seam)
		{
			stats.m_seam_strips++;
			stats.m_seam_rows += rows_coded;
			if (converged)
				stats.m_seam_converged++;
		}
		return true;
	}
} // namespace lzrdo

// The ASTC LDR LZ-RDO stage (m_rdo_level > 0): rewrites coded_blocks (today's chosen blocks on entry).
static bool plain_astc_lz_rdo(const image& orig_img, const astc_ldr_encode_config& global_cfg, const ldr_astc_block_encode_image_high_level_config& enc_cfg,
	const ldr_astc_block_encode_image_output& enc_out, uint32_t block_width, uint32_t block_height, uint32_t num_blocks_x, uint32_t num_blocks_y, bool has_alpha,
	vector2D<astc_helpers::log_astc_block>& coded_blocks, job_pool& jp, const vector2D<astc_helpers::log_astc_block>* pFull_blocks, const full_cand_extras* pFull_extras)
{
	interval_timer itm;
	itm.start();

	std::unique_ptr<lrdo::level_data> pLd(new (std::nothrow) lrdo::level_data);
	if (!pLd)
	{
		fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
		return false;
	}

	// Same arguments as XUASTC LRDO (compress_image()): the deblocking, colour space (Oklab/YCbCr, or weighted RGB for linear input) and lambdas follow it.
	if (!lrdo::init_level(*pLd, orig_img, global_cfg, enc_cfg, enc_out, block_width, block_height, num_blocks_x, num_blocks_y, has_alpha, global_cfg.m_scd_will_postfilter, jp))
	{
		fmt_error_printf("ASTC LDR LZ-RDO: init_level() failed (out of memory or an invalid pre-pass block)\n");
		return false;
	}

	// No deblocking at all (no SCD pass and no transcoder deblocking filter): no seam penalty. Without deblocking it trades distortion for
	// block-edge continuity even at the lowest levels, where it buys no rate (owner decision 2026-12-07). With deblocking (SCD and/or the
	// filter) the seam penalty stays. Plain ASTC LZ-RDO only; XUASTC LRDO is unchanged.
	if ((!global_cfg.m_scd_enabled) && (!global_cfg.m_scd_will_postfilter))
		pLd->m_t.m_seam_weight = 0.0f;

	const lrdo::level_data& ld = *pLd;

	// full ASTC candidates (m_lz_rdo_full_cands): one rank-0 block per block, extras optional
	if ((pFull_blocks) && ((pFull_blocks->get_width() != num_blocks_x) || (pFull_blocks->get_height() != num_blocks_y)))
	{
		BASISU_ASSERT(0);
		fmt_error_printf("ASTC LDR LZ-RDO: full ASTC candidate dimensions mismatch\n");
		return false;
	}
	if ((pFull_extras) && ((!pFull_blocks) || (pFull_extras->m_counts.size() != (size_t)num_blocks_x * num_blocks_y) ||
		(pFull_extras->m_blocks.size() != (size_t)num_blocks_x * num_blocks_y * pFull_extras->m_stride)))
	{
		BASISU_ASSERT(0);
		fmt_error_printf("ASTC LDR LZ-RDO: full ASTC candidate extras size mismatch\n");
		return false;
	}

	// The level context the shared LRDO code reads (only m_enc_cfg and the dimensions); the arrays are unused
	vector2D<basist::astc_ldr_t::prev_block_state> unused_prev_block_states;
	vector2D<astc_helpers::log_astc_block> unused_input_blocks;
	image unused_vis_img;
	xuastc_ldr_level_ctx ctx(global_cfg, enc_cfg, enc_out, coded_blocks, unused_prev_block_states, unused_input_blocks, unused_vis_img);
	ctx.m_width = orig_img.get_width();
	ctx.m_height = orig_img.get_height();
	ctx.m_block_width = block_width;
	ctx.m_block_height = block_height;
	ctx.m_total_block_pixels = block_width * block_height;
	ctx.m_num_blocks_x = num_blocks_x;
	ctx.m_num_blocks_y = num_blocks_y;
	ctx.m_has_alpha = has_alpha;
	ctx.m_pOrig_img = &orig_img;

	// Today's blocks and bytes: the reference for neighbours above a strip and for the strips' LZ warm-up
	const size_t total_blocks = (size_t)num_blocks_x * num_blocks_y;
	vector2D<astc_helpers::log_astc_block> baseline_blocks;
	basisu::vector<uint8_t> baseline_bytes;
	if ((!plain_astc_try_copy(baseline_blocks, coded_blocks)) || (!baseline_bytes.try_resize(total_blocks * 16)))
	{
		fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
		return false;
	}
	for (uint32_t by = 0; by < num_blocks_y; by++)
	{
		for (uint32_t bx = 0; bx < num_blocks_x; bx++)
		{
			lzrdo::debug_check_canonical_seed(enc_out, baseline_blocks(bx, by)); // (Debug only: before any strip refits a neighbour)
			astc_helpers::astc_block pb;
			if (!astc_helpers::pack_astc_block(pb, baseline_blocks(bx, by)))
			{
				fmt_error_printf("ASTC LDR LZ-RDO: pack_astc_block() failed\n");
				return false;
			}
			memcpy(&baseline_bytes[((size_t)bx + (size_t)by * num_blocks_x) * 16], &pb, 16);
		}
	}

	// Heuristic LZ rate-model parameters (min_match and window_log) for the target compression level and slice byte size
	// (known approximation: KTX2 compresses one Zstd frame per mip level holding all layers/faces, so for arrays/cubemaps
	// the real frame can be larger than a single slice, and each slice starts with a fresh LZ model here).
	uint32_t min_match = 0, window_log = 0;
	const int model_zstd_level = lzrdo::get_model_zstd_level(global_cfg);
	lzrdo::get_zstd_params(model_zstd_level, total_blocks * 16, min_match, window_log);

	// Fixed strips (depend only on the level size)
	uint32_t num_strips = 0;
	basisu::vector<uint32_t> strip_first_row;
	if (lzrdo::cStripRule == 1)
		num_strips = lzrdo::lz_calc_num_strips(num_blocks_x, num_blocks_y, block_height, global_cfg.m_max_stripes, global_cfg.m_force_stripes);
	else
	{
		const uint32_t rows_per_strip = basisu::maximum<uint32_t>(lzrdo::cMinStripRows, (lzrdo::cMinStripBlocks + num_blocks_x - 1) / num_blocks_x);
		num_strips = (num_blocks_y + rows_per_strip - 1) / rows_per_strip;
	}
	if (!strip_first_row.try_resize(num_strips + 1))
	{
		fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
		return false;
	}
	if (lzrdo::cStripRule == 1)
		lzrdo::lz_calc_strip_rows(num_blocks_y, block_height, num_strips, strip_first_row.data());
	else
	{
		const uint32_t rows_per_strip = basisu::maximum<uint32_t>(lzrdo::cMinStripRows, (lzrdo::cMinStripBlocks + num_blocks_x - 1) / num_blocks_x);
		for (uint32_t i = 0; i <= num_strips; i++)
			strip_first_row[i] = basisu::minimum(num_blocks_y, i * rows_per_strip);
	}
	const uint32_t rows_per_strip = strip_first_row[1]; // (statistics: the first strip's rows)

	// Seam pass extent per strip (strip 0: none): at most cSeamMaxPct % of the strip's rows, never its last 2 rows (its successor reads them)
	basisu::vector<uint32_t> seam_max_rows;
	if (!seam_max_rows.try_resize(num_strips))
	{
		fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
		return false;
	}
	for (uint32_t i = 0; i < num_strips; i++)
	{
		const uint32_t rows = strip_first_row[i + 1] - strip_first_row[i];
		seam_max_rows[i] = ((!i) || (rows < 3)) ? 0 : basisu::minimum<uint32_t>(rows - 2, (rows * lzrdo::cSeamMaxPct + 99) / 100);
	}

	const float lambda_mult = (lzrdo::cRateModel == 1) ? lzrdo::cLambdaMultR1 : lzrdo::cLambdaMultR2;
	const uint32_t warmup_bytes = (lzrdo::cRateModel == 1) ? lzrdo::cWarmupBytesR1 : lzrdo::cWarmupBytesR2;
	const bool model_today_stream = global_cfg.m_debug_output; // (statistics only: a second model per strip fed with today's bytes)

	lzrdo::model_params mp;
	mp.m_min_match = min_match;
	mp.m_window_log = window_log;
	mp.m_lambda_mult = lambda_mult;
	mp.m_warmup_bytes = warmup_bytes;
	mp.m_model_today_stream = model_today_stream;
	mp.m_ep = lzrdo::g_effort_params[basisu::minimum<uint32_t>(global_cfg.m_effort_level, 10)];

	// The emitted bytes and the kind that chose each block (both written by the strip passes), per block row statistics
	basisu::vector<uint8_t> coded_bytes, sel_kinds;
	basisu::vector<lzrdo::row_stats> rstats;
	if ((!coded_bytes.try_resize(total_blocks * 16)) || (!sel_kinds.try_resize(total_blocks)) || (!rstats.try_resize(num_blocks_y)))
	{
		fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
		return false;
	}

	lzrdo::level_stats stats;
	auto run_pass = [&](uint32_t first_strip, const vector2D<astc_helpers::log_astc_block>* pPass1_blocks, const basisu::vector<uint8_t>* pPass1_bytes,
		const basisu::vector<uint8_t>* pPass1_kinds) -> bool
	{
		std::atomic<bool> any_failed(false);
		// (strips in parallel unless m_parallel_stripes is off, -xuastc_serial_stripes; every strip writes only its own rows, so the output is the same)
		xuastc_ldr_run_jobs(jp, num_strips - first_strip, nullptr, global_cfg.m_parallel_stripes, [&](uint32_t job_index, const std::atomic<bool>* pStop) -> bool
		{
			if ((pStop) && (pStop->load()))
				return false;
			const uint32_t strip_index = first_strip + job_index;
			lzrdo::strip_job job;
			job.m_first_row = strip_first_row[strip_index];
			job.m_end_row = strip_first_row[strip_index + 1];
			job.m_pPass1_blocks = pPass1_blocks;
			job.m_pPass1_bytes = pPass1_bytes;
			job.m_pPass1_kinds = pPass1_kinds;
			job.m_pFull_blocks = pFull_blocks;
			job.m_pFull_extras = pFull_extras;
			job.m_hist_first_row = 0;
			job.m_seam_max_rows = seam_max_rows[strip_index];
			if (strip_index)
			{
				// the predecessor's rows its own seam pass never re-codes, at most the Zstd window
				const uint32_t window_rows = basisu::maximum<uint32_t>(1, (uint32_t)(((size_t)1 << window_log) / 16 / num_blocks_x));
				job.m_hist_first_row = basisu::maximum<uint32_t>(strip_first_row[strip_index - 1] + seam_max_rows[strip_index - 1],
					(job.m_first_row > window_rows) ? (job.m_first_row - window_rows) : 0);
				BASISU_ASSERT(job.m_hist_first_row < job.m_first_row);
			}
			const bool ok = (lzrdo::cRateModel == 1) ?
				lzrdo::code_strip<lzrdo::lz_model_r1>(ld, ctx, enc_out, baseline_blocks, baseline_bytes, job, mp, coded_blocks, coded_bytes, sel_kinds, rstats, stats) :
				lzrdo::code_strip<lzrdo::lz_model_r2>(ld, ctx, enc_out, baseline_blocks, baseline_bytes, job, mp, coded_blocks, coded_bytes, sel_kinds, rstats, stats);
			if (!ok)
			{
				any_failed.store(true);
				return false;
			}
			return true;
		});
		return !any_failed.load();
	};

	// First pass: every strip (in parallel unless m_parallel_stripes is off)
	if (!run_pass(0, nullptr, nullptr, nullptr))
	{
		fmt_error_printf("ASTC LDR LZ-RDO: failed (out of memory or a decode failure)\n");
		return false;
	}
	const double pass1_secs = itm.get_elapsed_secs();

	// Seam pass: strips 1.. (in parallel unless m_parallel_stripes is off), each reading only the first pass's output (a copy: the seam passes write coded_blocks)
	if ((lzrdo::cSeamPass) && (mp.m_ep.m_seam_pass) && (num_strips > 1))
	{
		vector2D<astc_helpers::log_astc_block> pass1_blocks;
		basisu::vector<uint8_t> pass1_bytes, pass1_kinds;
		if ((!plain_astc_try_copy(pass1_blocks, coded_blocks)) || (!plain_astc_try_copy(pass1_bytes, coded_bytes)) || (!plain_astc_try_copy(pass1_kinds, sel_kinds)))
		{
			fmt_error_printf("ASTC LDR LZ-RDO: out of memory\n");
			return false;
		}
		if (!run_pass(1, &pass1_blocks, &pass1_bytes, &pass1_kinds))
		{
			fmt_error_printf("ASTC LDR LZ-RDO: seam pass failed (out of memory or a decode failure)\n");
			return false;
		}
	}

	// the level's selection statistics
	lzrdo::row_stats tot;
	for (uint32_t by = 0; by < num_blocks_y; by++)
		tot.add(rstats[by]);

#if !defined(__EMSCRIPTEN__)
	// -debug_images: the encoder's simulation of the final decode (the emitted blocks, deblocked tile by tile exactly as the distortion evaluates them
	// when the file will be deblocked) as <prefix>lzrdo_sim.png, to compare against the real decode (basisu_unpack applies the filter per the file's key).
	if (global_cfg.m_debug_images)
	{
		image recon(ld.m_width, ld.m_height), sim(ld.m_width, ld.m_height);
		const astc_helpers::decode_mode dec_mode = enc_cfg.m_cem_enc_params.m_decode_mode_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;
		for (uint32_t by = 0; by < num_blocks_y; by++)
		{
			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
				if (!astc_helpers::decode_block(coded_blocks(bx, by), pixels, block_width, block_height, dec_mode))
				{
					fmt_error_printf("ASTC LDR LZ-RDO: decode_block() failed (debug image)\n");
					return false;
				}
				recon.set_block_clipped(pixels, bx * block_width, by * block_height, block_width, block_height);
			}
		}
		if (ld.m_deblock)
		{
			image staging(block_width * 3, block_height * 3), tile(block_width + 2, block_height + 2);
			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				for (uint32_t bx = 0; bx < num_blocks_x; bx++)
				{
					staging.blit_clamped(recon, (int)(bx * block_width) - (int)block_width, (int)(by * block_height) - (int)block_height, block_width * 3, block_height * 3, 0, 0);
					deblock_block_region((int)block_width, (int)block_height, staging, (int)block_width, (int)block_height, tile);
					for (uint32_t y = 0; y < block_height; y++)
						for (uint32_t x = 0; x < block_width; x++)
							sim.set_clipped(bx * block_width + x, by * block_height + y, tile(x + 1, y + 1));
				}
			}
		}
		else
			sim = recon;
		save_png(global_cfg.m_debug_file_prefix + "lzrdo_sim.png", sim);
		fmt_debug_printf("ASTC LDR LZ-RDO: wrote {}lzrdo_sim.png (simulated final decode, deblocked: {})\n", global_cfg.m_debug_file_prefix, ld.m_deblock);
	}
#endif

	if (global_cfg.m_debug_output)
	{
		const double nb = (double)basisu::maximum<uint64_t>(1, tot.m_blocks);
		const double bytes = nb * 16.0;
		fmt_debug_printf("ASTC LDR LZ-RDO: level {}, {}x{} blocks of {}x{}, {} strips (the first of {} rows) (warm-up {} bytes), rate model R{}, Zstd level {}: min match {}, window log {}, lambda mult {}, deblock-aware {}, seam weight {}, color space {}, {} secs\n",
			ld.m_t.m_level, num_blocks_x, num_blocks_y, block_width, block_height, num_strips, rows_per_strip, warmup_bytes, lzrdo::cRateModel, model_zstd_level, min_match, window_log, lambda_mult, ld.m_deblock,
			ld.m_t.m_seam_weight, ld.m_t.m_color_space, itm.get_elapsed_secs());
		fmt_debug_printf("ASTC LDR LZ-RDO: seam pass {}: {} strips, {} converged (cSeamConvergeRows {}), rows re-coded {3.1}/strip, blocks re-coded {3.2}% of which differ from the first pass {3.2}%; first pass {3.3} secs, seam pass {3.3} secs\n",
			(lzrdo::cSeamPass) && (mp.m_ep.m_seam_pass), stats.m_seam_strips.load(), stats.m_seam_converged.load(), lzrdo::cSeamConvergeRows,
			stats.m_seam_strips.load() ? (double)stats.m_seam_rows.load() / (double)stats.m_seam_strips.load() : 0.0,
			tot.m_seam_recoded * 100.0 / nb, tot.m_seam_recoded ? tot.m_seam_diff * 100.0 / (double)tot.m_seam_recoded : 0.0, pass1_secs, itm.get_elapsed_secs() - pass1_secs);
		fmt_debug_printf("ASTC LDR LZ-RDO: snapping {} (config reuse {}): variants evaluated/block {3.2}, kept/block {3.2}\n", lzrdo::cSnap, basisu::minimum(lzrdo::cConfigReuse, mp.m_ep.m_cfg_reuse),
			tot.m_snap_tries / nb, tot.m_snap_variants / nb);
		fmt_debug_printf("ASTC LDR LZ-RDO: history sources {}: {3.2}/block, selected blocks made from one {3.2}% (the reuse kinds below include them)\n", lzrdo::cHistSources,
			tot.m_hist_srcs / nb, tot.m_hist_sel * 100.0 / nb);
		fmt_debug_printf("ASTC LDR LZ-RDO: effort {}: config index sources {3.2}/block, selected blocks made from one {3.2}%\n", global_cfg.m_effort_level,
			tot.m_idx_srcs / nb, tot.m_idx_sel * 100.0 / nb);
		fmt_debug_printf("ASTC LDR LZ-RDO: changed {3.2}%, candidates/block {3.1}, gate failures {}, today's-block gate failures {}, decode failures {}, gradient blocks {3.2}%\n",
			tot.m_changed * 100.0 / nb, tot.m_cands / nb, tot.m_gate_fail, tot.m_today_gate_fail, tot.m_decode_fail, tot.m_gradient * 100.0 / nb);
		for (uint32_t k = 0; k < lzrdo::cKindTotal; k++)
			fmt_debug_printf("ASTC LDR LZ-RDO: selected {}: {3.2}%\n", lzrdo::g_kind_names[k], tot.m_kind[k] * 100.0 / nb);
		fmt_debug_printf("ASTC LDR LZ-RDO: modeled bits today {}, selected {} ({3.2}%); bytes: literal {3.2}%, match {3.2}%, rep {3.2}%, continuation {3.2}%; matches/block {3.2}, whole-block single matches {3.2}%\n",
			tot.m_bits_today_x1000 / 1000, tot.m_bits_sel_x1000 / 1000,
			tot.m_bits_today_x1000 ? tot.m_bits_sel_x1000 * 100.0 / (double)tot.m_bits_today_x1000 : 0.0,
			tot.m_lit_bytes * 100.0 / bytes, tot.m_match_bytes * 100.0 / bytes, tot.m_rep_bytes * 100.0 / bytes, tot.m_cont_bytes * 100.0 / bytes,
			tot.m_matches / nb, tot.m_whole_block * 100.0 / nb);
		fmt_debug_printf("ASTC LDR LZ-RDO: modeled stream bits: selected {}, today's blocks {} (strips summed; for comparison with the real Zstd sizes)\n",
			tot.m_bits_sel_x1000 / 1000, tot.m_bits_today_stream_x1000 / 1000);
		if (pFull_blocks)
		{
			fmt_debug_printf("ASTC LDR LZ-RDO: full ASTC candidates (K {}): offered {3.2}% of blocks (outside the subset {3.2}%), gate failures {}, extras dropped as duplicates {}, selected outside the subset {3.2}% (of which whole-block copies {3.2}%)\n",
				lzrdo::cFullCandsK, tot.m_full_offered * 100.0 / nb, tot.m_full_non_subset_offered * 100.0 / nb, tot.m_full_gate_fail, tot.m_full_extra_dedup,
				tot.m_full_non_subset_sel * 100.0 / nb, tot.m_full_copy_sel * 100.0 / nb);
			for (uint32_t k = 0; k < lzrdo::cFullCandsK; k++)
				fmt_debug_printf("ASTC LDR LZ-RDO: full ASTC rank {}: offered outside/inside the subset {}/{}, selected outside/inside the subset {}/{}\n", k,
					tot.m_full_offered_rank[0][k], tot.m_full_offered_rank[1][k], tot.m_full_sel_rank[0][k], tot.m_full_sel_rank[1][k]);
		}
		fmt_debug_printf("ASTC LDR LZ-RDO: debug emitted-block checks (unpack -> repack identical; subset blocks: XUASTC subset, decode_block() == decode_block_xuastc_ldr(); full ASTC blocks: decode_block() == decode of the selected block; in the {} profile): {} checked, {} failed\n",
			enc_cfg.m_cem_enc_params.m_decode_mode_srgb ? "sRGB" : "linear", stats.m_dbg_checked.load(), stats.m_dbg_failed.load());
		fmt_debug_printf("ASTC LDR LZ-RDO: debug strip reconstruction checks (== decode of the emitted blocks): {} blocks checked, {} failed\n",
			stats.m_dbg_recon_checked.load(), stats.m_dbg_recon_failed.load());
	}

	return true;
}
#endif

// Plain ASTC LDR output: the chosen blocks (then the LZ-RDO stage when m_rdo_level > 0). comp_data is left empty (there's no XUASTC file).
static bool compress_image_plain_astc(const image& orig_img, uint8_vec& comp_data, vector2D<astc_helpers::log_astc_block>& coded_blocks,
	const astc_ldr_encode_config& global_cfg, const ldr_astc_block_encode_image_high_level_config& enc_cfg, const ldr_astc_block_encode_image_output& enc_out,
	uint32_t block_width, uint32_t block_height, uint32_t num_blocks_x, uint32_t num_blocks_y, bool has_alpha, job_pool& jp,
	const vector2D<astc_helpers::log_astc_block>* pFull_blocks = nullptr, const full_cand_extras* pFull_extras = nullptr)
{
	comp_data.clear();

	if (!plain_astc_copy_chosen_blocks(enc_out, num_blocks_x, num_blocks_y, coded_blocks))
	{
		fmt_error_printf("compress_image_plain_astc: out of memory\n");
		return false;
	}

	// -debug_images: the chosen blocks before the LZ-RDO stage (input_img.png)
	vector2D<astc_helpers::log_astc_block> input_blocks;
	if (global_cfg.m_debug_images)
	{
		if (!plain_astc_try_copy(input_blocks, coded_blocks))
		{
			fmt_error_printf("compress_image_plain_astc: out of memory\n");
			return false;
		}
	}

#if BASISU_SUPPORT_XUASTC_LDR_LRDO
	if (global_cfg.m_rdo_level)
	{
		if (!plain_astc_lz_rdo(orig_img, global_cfg, enc_cfg, enc_out, block_width, block_height, num_blocks_x, num_blocks_y, has_alpha, coded_blocks, jp, pFull_blocks, pFull_extras))
			return false;
	}
#else
	BASISU_NOTE_UNUSED(enc_out); BASISU_NOTE_UNUSED(has_alpha); BASISU_NOTE_UNUSED(jp); BASISU_NOTE_UNUSED(pFull_blocks); BASISU_NOTE_UNUSED(pFull_extras);
#endif

	// -debug_images: vis_img.png marks the blocks the LZ-RDO stage changed (red; all black at -lrdo 0)
	if (global_cfg.m_debug_images)
	{
		image vis_img(orig_img.get_width(), orig_img.get_height());
		for (uint32_t by = 0; by < num_blocks_y; by++)
			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				// (a block outside the subset (a full ASTC candidate) is always a change: input_blocks are subset blocks)
				const astc_helpers::log_astc_block& cb = coded_blocks(bx, by);
				if ((!astc_helpers::is_block_xuastc_ldr(cb)) || (cb.m_uses_suboptimal_cem_encoding) || (!compare_log_blocks_for_equality(input_blocks(bx, by), cb)))
					vis_img.fill_box(bx * block_width, by * block_height, block_width, block_height, color_rgba(255, 0, 0, 255));
			}
		save_png(global_cfg.m_debug_file_prefix + "vis_img.png", vis_img);
	}

	// -debug / -debug_images: the same decoder cross-check, debug images and image metrics as the XUASTC paths (every level, including -lrdo 0)
	if (!debug_check_coded_blocks(orig_img, coded_blocks, input_blocks, global_cfg, enc_cfg, 5, true))
		return false;

	return true;
}
