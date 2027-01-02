// File: basisu_astc_ldr_lrdo_zstd.inl - XUASTC LDR lossy RDO supercompressor ("LRDO"), the full ZStd profile's part.
// Included by basisu_astc_ldr_lrdo.inl (at the end of namespace basisu::astc_ldr::lrdo), only when BASISU_SUPPORT_XUASTC_LDR_LRDO and
// BASISD_SUPPORT_KTX2_ZSTD are 1. Everything the full ZStd row coder (xuastc_ldr_code_zstd_rows()) and compress_image_full_zstd() need from LRDO is
// here, behind the few functions they call (declared before them in basisu_astc_ldr_encode.cpp): zstd_new_level() / zstd_delete_level() /
// zstd_finish_level(), zstd_new_stripe() / zstd_delete_stripe() and zstd_select_block().
//
// In the full ZStd profile nothing is arithmetic coded: raw_bits (uncompressed: the trial mode and partition indices, raw endpoints) has exact bit
// costs, and the 19 other streams (xuastc_ldr_full_zstd_side_stream; one Zstd frame per stream per level, the sign bits stored raw) are priced like the
// hybrid profile's side streams: one adaptive order-0 stream_model per stream over its native symbols, with the raw floor, per coding pass (per stripe,
// each starting from the level's RDO-0 stream statistics, see zstd_level: the output doesn't depend on the order or thread the stripes are coded on),
// fed once per block from the coder's own stream buffers.
// The 9 weight streams have the hybrid side streams' layout, so the weights are priced by the hybrid weight pricing (hybrid_weight_price(), with the
// coder's fixed DCT/DPCM rule); the use-DCT flag is a mode byte bit here. The endpoint DPCM reference is the coder's own choice (its Gaussian estimate):
// xuastc_ldr_rdo_tuning::m_exact_endpoint_ref isn't used by this profile (measured: 0.2% smaller files at equal quality for 5-18% more encode time;
// FT-ZSTD-LRDO-EXACT-REF-1 [todo: exact endpoint reference search for the full ZStd profile]).

static_assert(((uint32_t)cXUASTC_LDR_HYBRID_SIDE_MEAN0 == 0) && ((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_MEAN1 == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN1) &&
	((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_RUN == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_RUN) && ((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_COEFF == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_COEFF) &&
	((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_SIGN == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_SIGN) && ((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_WEIGHT2 == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT2) &&
	((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_WEIGHT3 == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT3) && ((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_WEIGHT4 == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT4) &&
	((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_SIDE_WEIGHT8 == (uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT8) &&
	((uint32_t)cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0 + (uint32_t)cXUASTC_LDR_HYBRID_NUM_SIDE_STREAMS == (uint32_t)cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS),
	"the full ZStd profile's 9 weight streams must be laid out like the hybrid side streams (hybrid_weight_price() indexes them)");

// Per-stripe state (one per xuastc_ldr_code_zstd_rows() call, on the heap)
struct zstd_stripe
{
	stripe_state m_st;				// m_refs: only m_pHybrid_side (-> m_models[cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0]) and m_pZstd (-> this) are set
	const xuastc_ldr_level_ctx* m_pCtx = nullptr;
	uint32_t m_first_row = 0;
	stream_model m_models[cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS];			// the stream rate models (xuastc_ldr_full_zstd_side_stream order), zstd_level::m_init at the start of the call
	const uint8_vec* m_pStreams[cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS];	// the coder's stream buffers (same order)
	const int* m_pTm_hash = nullptr;	// the coder's trial mode / partition hash tables
	const int* m_pPart2_hash = nullptr;
	const int* m_pPart3_hash = nullptr;
};

// ------------------------------------------------------------------------------------------------------------------------
// A full ZStd level's RDO data: the shared per-level data, plus the 19 stream models every stripe starts from (read-only while the stripes are coded).
// The real coder compresses each stream as one Zstd frame per level (the stripes' streams appended), so it never starts cold at a stripe; cold models
// would price each symbol near its full width until they have seen it, mispricing each stripe's first rows and steering LRDO by whatever it happened to
// pick first. So the starting counts come from an RDO-0 prior pass: one coding pass of the whole level with the pre-pass blocks (no block search;
// serial, measured 0.1-0.5% of the encode's CPU time), each stream's symbol histogram scaled to cPrior_weight symbols.
struct zstd_level : level_data
{
	enum { cPrior_weight = 64 }; // symbols (measured: 32-256 about equal, 1024 too sticky)
	// each count is 1 + its rounded share of cPrior_weight * cInc: a total of at most cPrior_weight * cInc + 256 + 256 / 2
	static_assert((uint32_t)cPrior_weight * stream_model::cInc + 256 + 128 < stream_model::cHalveTotal, "a starting model's total must be below the halving threshold");
	stream_model m_init[cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS];
};

// Level: the per-level RDO data of a full ZStd level (init_level(), as compress_image() does for the arith and hybrid profiles) and the stripes' starting
// stream models, for xuastc_ldr_level_ctx::m_pRdo. ctx: the level's context, m_pRdo still nullptr. Returns nullptr on failure (out of memory, an invalid
// pre-pass block or a failed RDO-0 prior pass). Freed with zstd_delete_level().
static level_data* zstd_new_level(const xuastc_ldr_level_ctx& ctx, const image& orig_img, const astc_ldr_encode_config& cfg, const ldr_astc_block_encode_image_high_level_config& enc_cfg,
	const ldr_astc_block_encode_image_output& enc_out, uint32_t num_blocks_x, uint32_t num_blocks_y, job_pool& jp)
{
	interval_timer tm;
	tm.start();

	assert(!ctx.m_pRdo);
	zstd_level* pLd = new (std::nothrow) zstd_level(); // () zero-fills: the stripes copy the models whole (in Debug builds their self-check recorders too)
	if (!pLd)
		return nullptr;

	// The transcoder filters this file iff the deblocking mode says so (m_scd_will_postfilter follows the block size rule by default)
	if (!init_level(*pLd, orig_img, cfg, enc_cfg, enc_out, cfg.m_astc_block_width, cfg.m_astc_block_height, num_blocks_x, num_blocks_y, orig_img.has_alpha(), cfg.m_scd_will_postfilter, jp))
	{
		delete pLd;
		return nullptr;
	}

	// The stream models over each stream's native symbols (the symbol widths of xuastc_ldr_code_zstd_rows())
	stream_model* pM = pLd->m_init;
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_MODE].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_SOLID].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP_REUSE].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_USE_BC].init(1, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP3].init(4, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP4].init(4, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP5].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP6].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP7].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_EP8].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0].init(4, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN1].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_RUN].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_COEFF].init(8, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_SIGN].init(1, true); // stored raw
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT2].init(2, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT3].init(4, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT4].init(4, false);
	pM[cXUASTC_LDR_FULL_ZSTD_SIDE_WEIGHT8].init(8, false);

	// The RDO-0 prior pass (ctx.m_pRdo is nullptr: the coder keeps the pre-pass blocks; the level's real coding pass overwrites every coded block and block
	// state it writes), then each model's counts = 1 + its stream's histogram scaled to cPrior_weight symbols (integer math only)
	xuastc_ldr_coded_rows prior;
	if (!xuastc_ldr_code_zstd_rows(ctx, 0, num_blocks_y, prior))
	{
		delete pLd;
		return nullptr;
	}
	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
	{
		stream_model& m = pM[i];
		if (m.m_always_raw)
			continue;
		const uint32_t n = 1u << m.m_sym_bits, mask = n - 1;
		uint64_t hist[256] = { 0 }, total = 0;
		for (size_t ofs = 0; ofs < prior.m_side[i].size(); ofs++)
			for (uint32_t j = 0; j < 8; j += m.m_sym_bits) // each byte's symbols, as stream_model::sync() unpacks them
				hist[(prior.m_side[i][ofs] >> j) & mask]++;
		for (uint32_t s = 0; s < n; s++)
			total += hist[s];
		if (!total)
			continue; // unused by this level: stays cold
		m.m_total = 0;
		for (uint32_t s = 0; s < n; s++)
		{
			m.m_cnt[s] = 1 + (uint32_t)((hist[s] * (uint64_t)zstd_level::cPrior_weight * stream_model::cInc + total / 2) / total);
			m.m_total += m.m_cnt[s];
		}
	}

	if (cfg.m_debug_output)
		fmt_debug_printf("LRDO init time (incl. the RDO-0 prior pass): {} secs\n", tm.get_elapsed_secs());
	return pLd;
}

static void zstd_delete_level(level_data* pLd)
{
	delete static_cast<zstd_level*>(pLd); // always zstd_new_level()'s
}

// After the level is coded: the statistics (debug output) and the debug images
static void zstd_finish_level(const level_data& ld, const astc_ldr_encode_config& cfg)
{
	if (cfg.m_debug_output)
		ld.print_stats();
	if (cfg.m_debug_images)
		write_debug_images(ld, cfg.m_debug_file_prefix);
}

// ------------------------------------------------------------------------------------------------------------------------
// Stripe: pStreams[cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS] = the coder's stream buffers, pTm_hash / pPart2_hash / pPart3_hash = its hash tables (all
// must outlive the stripe state; only read). Returns nullptr if out of memory. Freed with zstd_delete_stripe().
static zstd_stripe* zstd_new_stripe(const xuastc_ldr_level_ctx& ctx, uint32_t stripe_first_row, uint32_t stripe_end_row, const uint8_vec* const pStreams[],
	const int* pTm_hash, const int* pPart2_hash, const int* pPart3_hash)
{
	zstd_stripe* pS = new (std::nothrow) zstd_stripe;
	if (!pS)
		return nullptr;

	// The stream models: the level's starting models (zstd_new_level())
	stream_model* pM = pS->m_models;
	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
		pM[i] = static_cast<const zstd_level*>(ctx.m_pRdo)->m_init[i];

	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
		pS->m_pStreams[i] = pStreams[i];
	pS->m_pCtx = &ctx;
	pS->m_first_row = stripe_first_row;
	pS->m_pTm_hash = pTm_hash;
	pS->m_pPart2_hash = pPart2_hash;
	pS->m_pPart3_hash = pPart3_hash;
	pS->m_st.m_refs.m_pHybrid_side = pM + cXUASTC_LDR_FULL_ZSTD_SIDE_MEAN0;
	pS->m_st.m_refs.m_pZstd = pS;

	if (!pS->m_st.init(*ctx.m_pRdo, stripe_first_row, stripe_end_row))
	{
		delete pS;
		return nullptr;
	}
	return pS;
}

static void zstd_delete_stripe(zstd_stripe* pS)
{
	delete pS;
}

#if BASISU_DEBUG_CHECKS
// Debug self-check that the pricing below still mirrors the coder (if they drift apart the files stay valid and only get larger, which no test
// notices). zstd_select_block() prices each selected block once more with the stream models recording every symbol price() is asked for; here, just
// before the models are fed what the coder appended for that block, each appended symbol must be the next recorded one of its stream, and no recorded
// symbol may be left over (except the < 1 byte a bit stream hasn't completed yet). Catches: a symbol priced for another stream, with another width or
// value, priced but not coded or coded but not priced, and a model fed from the wrong buffer or not fed at all.
// Not checked: the prices themselves and what the selection does with them; how sync() unpacks the symbols and update() counts them; a run's mode
// byte (priced as a class) and raw_bits (priced by length); each stripe's last block and the bit streams' final partial bytes; the hybrid profile's
// own code (its weight pricing, hybrid_weight_price(), is shared and checked here).
// To keep: every symbol the coder appends to one of the 19 streams is priced with that stream's stream_model::price(), once, by zstd_price_block(),
// and zstd_price_block() calls price() for nothing else. (A reported bit stream symbol may belong to a slightly earlier block: the same byte's.)
static void zstd_check_coded(const zstd_stripe& s, uint32_t bx, uint32_t by)
{
	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
	{
		const stream_model& m = s.m_models[i];
		const uint8_vec& stream = *s.m_pStreams[i];
		const uint32_t syms_per_byte = 8 / m.m_sym_bits, mask = (1u << m.m_sym_bits) - 1;
		uint32_t n = 0; // recorded symbols matched
		int priced = -1, coded = -1;
		bool ok = true;
		for (size_t ofs = m.m_sync_ofs; ok && (ofs < stream.size()); ofs++)
		{
			if ((i == cXUASTC_LDR_FULL_ZSTD_SIDE_MODE) && ((stream[ofs] & 3) == (uint32_t)basist::astc_ldr_t::xuastc_zstd_mode::cMODE_RUN))
				continue; // a run's byte
			for (uint32_t j = 0; ok && (j < syms_per_byte); j++)
			{
				coded = (int)((stream[ofs] >> (j * m.m_sym_bits)) & mask);
				priced = (n < m.m_rec_n) ? (int)m.m_rec[n] : -1;
				ok = (priced == coded);
				n += ok ? 1 : 0;
			}
		}
		if ((ok) && ((m.m_rec_n - n) >= syms_per_byte))
		{
			priced = m.m_rec[n];
			coded = -1;
			ok = false;
		}
		if (!ok)
		{
			fmt_error_printf("XUASTC LDR RDO self-check: stream {}, the block before ({}, {}): priced symbol {}, coded symbol {} (-1: none)\n", i, bx, by, priced, coded);
			assert(0);
			n = m.m_rec_n;
		}
		m.m_rec_n -= n;
		memmove(m.m_rec, m.m_rec + n, m.m_rec_n);
	}
}
#endif

// The per-block selection for block (bx, by) of the stripe (see select_block()): feeds the stream models everything the previous blocks appended to
// the coder's streams (the bit streams' last partial byte follows later), then selects. cur_run_len: the coder's current run length. Nothing is fed
// between this call and the coding of the selected block, and the coder updates its hash tables only when it codes the block: the prices are those of
// the state the block is coded in.
static bool zstd_select_block(zstd_stripe& s, uint32_t bx, uint32_t by, uint32_t cur_run_len, const ldr_astc_block_encode_image_output::block_info& blk_info, encode_block_output& sel)
{
	const xuastc_ldr_level_ctx& ctx = *s.m_pCtx;
	const level_data& ld = *ctx.m_pRdo;

#if BASISU_DEBUG_CHECKS
	zstd_check_coded(s, bx, by);
#endif
	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
		s.m_models[i].sync(*s.m_pStreams[i]);

	// The coded left / upper / diagonal neighbours inside the stripe. The full ZStd coder only keeps their trial mode index: nb_state[] is the
	// selection's prev_block_state view of it (the other fields are arith contexts, which nothing reads for this profile; they're cleared).
	basist::astc_ldr_t::prev_block_state nb_state[3];
	block_ctx bc;
	bc.m_pCtx = &ctx;
	bc.m_pLd = &ld;
	bc.m_pSt = &s.m_st;
	bc.m_bx = bx;
	bc.m_by = by;
	bc.m_stripe_first_row = s.m_first_row;
	for (uint32_t n = 0; n < 3; n++)
	{
		const uint32_t dx = (n != 1) ? 1 : 0, dy = (n != 0) ? 1 : 0;
		if ((dx && !bx) || (dy && (by <= s.m_first_row)))
			continue;
		nb_state[n].m_tm_index = (*ctx.m_pZstd_prev_block_states)(bx - dx, by - dy).m_tm_index;
		bc.m_pNeighbor_state[n] = &nb_state[n];
		bc.m_pNeighbor_blk[n] = &ctx.m_coded_blocks(bx - dx, by - dy);
	}
	bc.m_pLeft_state = bc.m_pNeighbor_state[0];
	bc.m_pUpper_state = bc.m_pNeighbor_state[1];
	bc.m_cur_run_len = cur_run_len;
	bc.m_lambda = ld.m_block_lambda[bx + by * ctx.m_num_blocks_x];
	bc.m_dweight = (double)ld.m_block_dweight[bx + by * ctx.m_num_blocks_x];
	bc.m_dec_mode = ctx.m_enc_cfg.m_cem_enc_params.m_decode_mode_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;

	if (!select_block(bc, blk_info, sel))
		return false;
#if BASISU_DEBUG_CHECKS
	// the self-check's recording: the selected block priced once more (nothing but the recorders changes)
	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
		s.m_models[i].m_rec_on = true;
	zstd_price_block(bc, sel, nullptr, nullptr);
	for (uint32_t i = 0; i < cXUASTC_LDR_FULL_ZSTD_NUM_SIDE_STREAMS; i++)
		s.m_models[i].m_rec_on = false;
#endif
	return true;
}

// ------------------------------------------------------------------------------------------------------------------------
// Rate: the bits the full ZStd row coder would spend (mirrors xuastc_ldr_code_zstd_rows())

// The endpoints of a RAW block: DPCM (reuse index byte, blue contraction flag bits, residuals in the stream of their level count) whenever a reference
// exists, else raw into raw_bits (exact). pPred_out / pHave_pred (optional): as price_endpoints(); *pHave_pred is also the coder's endpoint DPCM flag.
static float zstd_price_endpoints(const block_ctx& bc, const astc_helpers::log_astc_block& blk, const basist::astc_ldr_t::trial_mode& tm,
	uint8_t (*pPred_out)[astc_helpers::MAX_CEM_ENDPOINT_VALS], bool* pHave_pred)
{
	const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
	const zstd_stripe& z = *bc.m_pSt->m_refs.m_pZstd;
	const uint32_t cur_actual_cem = blk.m_color_endpoint_modes[0];
	const uint32_t total_endpoint_vals = astc_helpers::get_num_cem_values(cur_actual_cem);
	const int num_endpoint_levels = astc_helpers::get_ise_levels(blk.m_endpoint_ise_range);
	const auto& endpoint_ise_to_rank = astc_helpers::g_dequant_tables.get_endpoint_tab(blk.m_endpoint_ise_range).m_ISE_to_rank;
	const const_stripe_rows_view<astc_helpers::log_astc_block> coded_blocks = { ctx.m_coded_blocks, bc.m_stripe_first_row, UINT32_MAX };

	bool endpoints_use_bc[astc_helpers::MAX_PARTITIONS] = { false };
	const bool supports_bc = astc_helpers::cem_supports_bc(cur_actual_cem);
	if (supports_bc)
		for (uint32_t p = 0; p < tm.m_num_parts; p++)
			endpoints_use_bc[p] = astc_helpers::used_blue_contraction(cur_actual_cem, blk.m_endpoints + p * total_endpoint_vals, blk.m_endpoint_ise_range);

	// Reference selection, exactly as the coder does it: its Gaussian entropy estimate of the residuals (no reuse index price, unlike arith). The first
	// position with the lowest estimate wins; pred[] ends up as the winner's predicted endpoints.
	uint8_t pred[astc_helpers::MAX_PARTITIONS][astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
	int best_reuse_index = -1;
	float best_trial_bits = BIG_FLOAT_VAL;
	const float N = (float)(total_endpoint_vals * tm.m_num_parts);
	for (uint32_t reuse_index = 0; reuse_index < basist::astc_6x6_hdr::NUM_REUSE_XY_DELTAS; reuse_index++)
	{
		const int rx = (int)bc.m_bx + basist::astc_6x6_hdr::g_reuse_xy_deltas[reuse_index].m_x;
		const int ry = (int)bc.m_by + basist::astc_6x6_hdr::g_reuse_xy_deltas[reuse_index].m_y;
		if ((rx < 0) || (ry < (int)bc.m_stripe_first_row) || (rx >= (int)ctx.m_num_blocks_x) || (ry >= (int)ctx.m_num_blocks_y))
			continue;
		const astc_helpers::log_astc_block* pTrial = &coded_blocks(rx, ry);
		if (pTrial->m_solid_color_flag_ldr)
			continue;
		uint8_t trial_pred[astc_helpers::MAX_PARTITIONS][astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
		uint32_t p;
		for (p = 0; p < tm.m_num_parts; p++)
		{
			bool bc_clamped = false, try_direct = false;
			if (!basist::astc_ldr_t::convert_endpoints_across_cems(pTrial->m_color_endpoint_modes[0], pTrial->m_endpoint_ise_range, pTrial->m_endpoints,
				cur_actual_cem, blk.m_endpoint_ise_range, trial_pred[p], false, endpoints_use_bc[p], false, bc_clamped, try_direct))
				break;
		}
		if (p < tm.m_num_parts)
			continue;
		int64_t delta2 = 0;
		for (p = 0; p < tm.m_num_parts; p++)
			for (uint32_t v = 0; v < total_endpoint_vals; v++)
			{
				const int d = endpoint_ise_to_rank[blk.m_endpoints[p * total_endpoint_vals + v]] - endpoint_ise_to_rank[trial_pred[p][v]];
				delta2 += d * d;
			}
		// TODO(perf): bits_per_sym is monotonically non-decreasing in delta2 with constant N and no per-neighbor index price.
		// Guarding det_log2f with `if (delta2 < best_delta2)` (or eliminating det_log2f via exact integer bounds since best_trial_bits is not returned) can cut det_log2f calls ~8-15x with 0-ULP bit-exact output.
		const float mse = (float)delta2 / N;
		float bits_per_sym = 0.5f * basisu::det_log2f(basisu::maximum(mse, 1e-9f)) + 2.0470956f;
		bits_per_sym = clamp(bits_per_sym, 0.05f, 8.0f);
		const float total_est_bits = bits_per_sym * N;
		if (total_est_bits < best_trial_bits)
		{
			best_trial_bits = total_est_bits;
			best_reuse_index = (int)reuse_index;
			memcpy(pred, trial_pred, sizeof(pred));
			if (!delta2)
				break;
		}
	}

	if (best_reuse_index < 0)
	{
		// No reference: raw endpoints into raw_bits (uncompressed), the exact bit count of the coder's encode_values()
		bitwise_coder tmp;
		tmp.init(64);
		return (float)encode_values(tmp, tm.m_num_parts * total_endpoint_vals, blk.m_endpoints, blk.m_endpoint_ise_range);
	}

	if (pPred_out)
		memcpy(pPred_out, pred, sizeof(pred));
	if (pHave_pred)
		*pHave_pred = true;

	float bits = z.m_models[cXUASTC_LDR_FULL_ZSTD_SIDE_EP_REUSE].price((uint32_t)best_reuse_index);
	if (supports_bc)
		for (uint32_t p = 0; p < tm.m_num_parts; p++)
			bits += z.m_models[cXUASTC_LDR_FULL_ZSTD_SIDE_USE_BC].price(endpoints_use_bc[p]);
	const stream_model& dpcm_model = z.m_models[(num_endpoint_levels <= 8) ? cXUASTC_LDR_FULL_ZSTD_SIDE_EP3 : (num_endpoint_levels <= 16) ? cXUASTC_LDR_FULL_ZSTD_SIDE_EP4 :
		(num_endpoint_levels <= 32) ? cXUASTC_LDR_FULL_ZSTD_SIDE_EP5 : (num_endpoint_levels <= 64) ? cXUASTC_LDR_FULL_ZSTD_SIDE_EP6 :
		(num_endpoint_levels <= 128) ? cXUASTC_LDR_FULL_ZSTD_SIDE_EP7 : cXUASTC_LDR_FULL_ZSTD_SIDE_EP8];
	for (uint32_t p = 0; p < tm.m_num_parts; p++)
		for (uint32_t v = 0; v < total_endpoint_vals; v++)
			bits += dpcm_model.price(imod(endpoint_ise_to_rank[blk.m_endpoints[p * total_endpoint_vals + v]] - endpoint_ise_to_rank[pred[p][v]], num_endpoint_levels));
	return bits;
}

// bitwise_coder::put_truncated_binary()'s code length (n >= 2, v < n)
static inline float zstd_truncated_binary_bits(uint32_t v, uint32_t n)
{
	const uint32_t k = floor_log2i(n);
	const uint32_t u = (1u << (k + 1)) - n;
	return (float)((v < u) ? k : (k + 1));
}

// A new run's mode byte (cMODE_RUN | (length - 1) << 2, one per run of up to 64 blocks). The run's final length isn't known when it starts: the mode
// stream model's price of "any RUN byte" (the class; its counts are >= 1 each, so the probability is never 0).
static float zstd_price_run_byte(const stream_model& m)
{
	if (m.m_raw)
		return (float)m.m_sym_bits;
	uint32_t c = 0;
	for (uint32_t len = 0; len < 64; len++)
		c += m.m_cnt[(uint32_t)basist::astc_ldr_t::xuastc_zstd_mode::cMODE_RUN | (len << 2)];
	return basisu::minimum(basist::arith_fastbits_f32::bits_from_prob_linear((float)c / (float)m.m_total), 12.0f);
}

// Total price of a candidate, as xuastc_ldr_code_zstd_rows() would code it after the already coded neighbours (price_block() for the full ZStd profile):
// the mode byte (the mode, the config reuse index and every flag in one byte: one 256 symbol stream model), raw_bits (exact), endpoints, weights.
static float zstd_price_block(const block_ctx& bc, const encode_block_output& o, bool* pUse_dct, float* pWeight_bits)
{
	const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
	const zstd_stripe& z = *bc.m_pSt->m_refs.m_pZstd;
	const stream_model& mode_model = z.m_models[cXUASTC_LDR_FULL_ZSTD_SIDE_MODE];
	const astc_helpers::log_astc_block& blk = o.m_log_blk;

	if (pUse_dct) *pUse_dct = false;
	if (pWeight_bits) *pWeight_bits = 0.0f;

	// the left block, or the upper block in the first column: the coder's RUN reference and solid colour predictor
	const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];

	// RUN (identical to that block): one mode byte per run of up to 64 blocks; a run never crosses a block row (the coder's run length is 0 again
	// after 64 blocks and at every row start)
	if (pPrev && compare_log_blocks_for_equality(blk, *pPrev))
	{
		if (bc.m_cur_run_len)
			return 0.25f; // extending a run adds nothing to the streams (a token price, so equal choices still differ)
		return zstd_price_run_byte(mode_model);
	}

	if (o.m_trial_mode_index < 0)
	{
		// solid: the mode byte + 3 or 4 DPCM bytes in the solid stream
		float bits = mode_model.price((uint32_t)basist::astc_ldr_t::xuastc_zstd_mode::cMODE_SOLID);
		const uint32_t num_comps = ctx.m_has_alpha ? 4 : 3;
		uint32_t prev_solid_color[4] = { 0 };
		if (pPrev)
		{
			if (pPrev->m_solid_color_flag_ldr)
				for (uint32_t i = 0; i < 4; i++) prev_solid_color[i] = pPrev->m_solid_color[i] >> 8;
			else
			{
				color_rgba l, h;
				decode_endpoints(pPrev->m_color_endpoint_modes[0], pPrev->m_endpoints, pPrev->m_endpoint_ise_range, l, h);
				for (uint32_t i = 0; i < 4; i++) prev_solid_color[i] = (l[i] + h[i] + 1) >> 1;
			}
		}
		for (uint32_t i = 0; i < num_comps; i++)
			bits += z.m_models[cXUASTC_LDR_FULL_ZSTD_SIDE_SOLID].price(((blk.m_solid_color[i] >> 8) - prev_solid_color[i]) & 0xFF);
		return bits;
	}

	// The weights (the hybrid weight pricing with the coder's fixed DCT/DPCM rule); the use-DCT flag is the mode byte's top bit
	bool use_dct = false;
	const float wbits = price_weights(bc, o, use_dct);
	if (pUse_dct) *pUse_dct = use_dct;
	if (pWeight_bits) *pWeight_bits = wbits;
	uint32_t mode_byte = use_dct ? basist::astc_ldr_t::XUASTC_LDR_MODE_BYTE_USE_DCT : 0;

	// Full config + endpoint reuse from an immediate neighbour: the mode byte + the weights
	for (uint32_t i = 0; i < basist::astc_ldr_t::cMaxConfigReuseNeighbors; i++)
		if (bc.m_pNeighbor_blk[i] && !bc.m_pNeighbor_blk[i]->m_solid_color_flag_ldr && compare_log_block_configs_and_endpoints(blk, *bc.m_pNeighbor_blk[i]))
			return mode_model.price(mode_byte | ((uint32_t)basist::astc_ldr_t::xuastc_zstd_mode::cMODE_REUSE_CFG_ENDPOINTS_LEFT + (i << 2))) + wbits;

	// RAW
	const basist::astc_ldr_t::trial_mode& tm = ctx.m_enc_out.m_encoder_trial_modes[o.m_trial_mode_index];
	mode_byte |= (uint32_t)basist::astc_ldr_t::xuastc_zstd_mode::cMODE_RAW;
	float bits = 0.0f;

	int neighbor_cfg_match_index = -1;
	for (uint32_t i = 0; i < basist::astc_ldr_t::cMaxConfigReuseNeighbors; i++)
	{
		const basist::astc_ldr_t::prev_block_state* pS = bc.m_pNeighbor_state[i];
		if (!pS || !bc.m_pNeighbor_blk[i]) continue;
		if (pS->m_tm_index != o.m_trial_mode_index) continue;
		if (bc.m_pNeighbor_blk[i]->m_color_endpoint_modes[0] != blk.m_color_endpoint_modes[0]) continue;
		if (bc.m_pNeighbor_blk[i]->m_partition_id != blk.m_partition_id) continue;
		neighbor_cfg_match_index = (int)i;
		break;
	}

	if (neighbor_cfg_match_index >= 0)
	{
		// config + partition reuse from an immediate neighbour: 2 mode byte bits
		mode_byte |= (uint32_t)neighbor_cfg_match_index << 1;
	}
	else
	{
		mode_byte |= basist::astc_ldr_t::cMaxConfigReuseNeighbors << 1;

		// the trial mode index: its hash slot (if the slot holds it) or a truncated binary code, in raw_bits
		if (z.m_pTm_hash[basist::astc_ldr_t::tm_hash_index((uint32_t)o.m_trial_mode_index)] == (int)o.m_trial_mode_index)
		{
			mode_byte |= basist::astc_ldr_t::XUASTC_LDR_MODE_BYTE_TM_HASH_HIT_FLAG;
			bits += (float)basist::astc_ldr_t::TM_HASH_BITS;
		}
		else
			bits += zstd_truncated_binary_bits((uint32_t)o.m_trial_mode_index, (uint32_t)ctx.m_enc_out.m_encoder_trial_modes.size());

		if ((tm.m_cem == astc_helpers::CEM_LDR_RGB_DIRECT) || (tm.m_cem == astc_helpers::CEM_LDR_RGBA_DIRECT))
		{
			if ((blk.m_color_endpoint_modes[0] == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) || (blk.m_color_endpoint_modes[0] == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET))
				mode_byte |= basist::astc_ldr_t::XUASTC_LDR_MODE_BYTE_IS_BASE_OFS_FLAG;
		}

		if (tm.m_num_parts > 1)
		{
			// the partition pattern: its hash slot or a truncated binary code, in raw_bits
			const astc_ldr::partitions_data* pPart_data = (tm.m_num_parts == 2) ? &ctx.m_enc_out.m_part_data_p2 : &ctx.m_enc_out.m_part_data_p3;
			const uint32_t unique_pat_index = pPart_data->m_part_seed_to_unique_index[blk.m_partition_id];
			const int* pPart_hash = (tm.m_num_parts == 2) ? z.m_pPart2_hash : z.m_pPart3_hash;
			if (pPart_hash[basist::astc_ldr_t::part_hash_index(unique_pat_index)] != (int)unique_pat_index)
				bits += zstd_truncated_binary_bits(unique_pat_index, pPart_data->m_total_unique_patterns);
			else
			{
				mode_byte |= basist::astc_ldr_t::XUASTC_LDR_MODE_BYTE_PART_HASH_HIT;
				bits += (float)basist::astc_ldr_t::PART_HASH_BITS;
			}
		}
	}

	bool use_dpcm_endpoints = false;
	bits += zstd_price_endpoints(bc, blk, tm, nullptr, &use_dpcm_endpoints);
	if (use_dpcm_endpoints)
		mode_byte |= basist::astc_ldr_t::XUASTC_LDR_MODE_BYTE_DPCM_ENDPOINTS_FLAG;

	return bits + mode_model.price(mode_byte) + wbits;
}
