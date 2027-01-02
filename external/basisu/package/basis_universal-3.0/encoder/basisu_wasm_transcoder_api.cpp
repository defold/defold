// basisu_wasm_transcoder_api.cpp - Transcoding API support for WASM WASI modules and Python native support.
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

// Also useable by plain C callers.
// Asserts: use BASIST_ASSERT_CALLER_ERROR() / BASIST_ASSERT() only, never plain assert(); see the rules in transcoder/basisu.h.
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include <assert.h>
#include "../transcoder/basisu_transcoder.h"
#include "basisu_wasm_transcoder_api.h"

#if !defined(__wasi__) || (defined(_REENTRANT) && BASISU_WASI_THREADS)
#include <mutex>
#include <condition_variable>
#include <deque>
#include <vector>
#ifdef _WIN32
#include <thread>
#else
#include <pthread.h>
#include <unistd.h>
#endif
#endif

using namespace basisu;
using namespace basist;

static inline uint64_t wasm_offset(void* p)
{
	return (uint64_t)(uintptr_t)p;
}

static inline uint8_t* wasm_ptr(uint64_t offset)
{
	return (uint8_t*)(uintptr_t)offset;
}

// High-level functions

BU_WASM_EXPORT("bt_get_version")
uint32_t bt_get_version()
{
	return BASISD_LIB_VERSION;
}

BU_WASM_EXPORT("bt_get_capabilities")
uint32_t bt_get_capabilities()
{
	uint32_t caps = 0;
#if BASISD_SUPPORT_KTX2
	caps |= BT_CAP_KTX2;
#endif
#if BASISD_SUPPORT_KTX2_ZSTD
	caps |= BT_CAP_KTX2_ZSTD;
#endif
	if (basisu_transcoder_is_simd_available())
		caps |= BT_CAP_SIMD;
	if (bt_is_job_pool_supported())
		caps |= BT_CAP_JOB_POOL;
#if BASISD_SUPPORT_XUASTC
	caps |= BT_CAP_XUASTC;
#endif
	caps |= BT_CAP_DDS; // the DDS transcoder (basisu_dds_transcoder.inl) is always compiled in
	return caps;
}

BU_WASM_EXPORT("bt_basis_transcoder_format_is_compiled_in")
wasm_bool_t bt_basis_transcoder_format_is_compiled_in(uint32_t transcoder_texture_format_u32)
{
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;
	// Reachable from a Basis-encoded format: the KTX2-read-only BC1-5/BC7/BC6H and standard ASTC HDR (4x4, 5x4-12x12) source formats are skipped,
	// except for the ASTC HDR 5x4-12x12 targets. Only the KTX2-read-only standard ASTC HDR file of the same block size transcodes to those (its copy
	// target), so they count as compiled in exactly when that source supports them (when the ASTC HDR code, BASISD_SUPPORT_UASTC_HDR, is).
	const bool astc_hdr_wxh_target = basis_transcoder_format_is_astc_hdr(static_cast<transcoder_texture_format>(transcoder_texture_format_u32)) &&
		(transcoder_texture_format_u32 != (uint32_t)transcoder_texture_format::cTFASTC_HDR_4x4_RGBA) &&
		(transcoder_texture_format_u32 != (uint32_t)transcoder_texture_format::cTFASTC_HDR_6x6_RGBA);
	for (uint32_t s = 0; s < (uint32_t)basis_tex_format::cTotalFormats; s++)
	{
		if (basis_tex_format_is_bc(static_cast<basis_tex_format>(s)))
			continue;
		if ((basis_tex_format_is_std_astc_hdr(static_cast<basis_tex_format>(s))) && (!astc_hdr_wxh_target))
			continue;
		if (basis_is_format_supported(static_cast<transcoder_texture_format>(transcoder_texture_format_u32), static_cast<basis_tex_format>(s)))
			return true;
	}
	return false;
}

BU_WASM_EXPORT("bt_enable_debug_printf")
void bt_enable_debug_printf(uint32_t flag)
{
	enable_debug_printf(flag != 0);
}

BU_WASM_EXPORT("bt_init")
void bt_init(wasm_bool_t use_simd_if_available)
{
	// Global constructor sanity check: a workaround for WASI hosts that don't run C++ global constructors (always passes in native builds).
	if (!basisu_transcoder_global_ctors_were_called())
	{
		fprintf(stderr, "bt_init: ERROR: C++ global constructors were not run! A WASI module must be built as a reactor (-mexec-model=reactor) and the host must call its _initialize export once before any other export, or the module must be entered via _start.\n");
		BASIST_ASSERT(0);
	}

	// basisu_transcoder_init() silently falls back to scalar if SIMD was not compiled in or is unsupported by the CPU.
	basisu_transcoder_init(use_simd_if_available != 0);
}

// Memory alloc/free stubs
BU_WASM_EXPORT("bt_alloc")
uint64_t bt_alloc(uint64_t size)
{
	// wasm32: a size that doesn't fit into size_t would be truncated by the cast below.
	if (!can_fit_into_size_t(size))
		return 0;

	void* p = malloc((size_t)size);
	return wasm_offset(p);
}

BU_WASM_EXPORT("bt_free")
void bt_free(uint64_t mem_ofs)
{
	free(wasm_ptr(mem_ofs));
}

// ---- Job pool (bt_set_job_pool_threads()): the transcoder's global opt-in job pool (basisu_transcoder_set_job_pool()), owned by this API.
// Single threaded WASI builds (wasm32-wasip1 without -pthread, or with BASISU_WASI_THREADS=0) have no threads: there the pool can't be created and bt_is_job_pool_supported() is false.
#if defined(__wasi__) && !(defined(_REENTRANT) && BASISU_WASI_THREADS)
#define BT_CAPI_JOB_POOL 0
#else
#define BT_CAPI_JOB_POOL 1
#endif

#if BT_CAPI_JOB_POOL
// A minimal transcoder_job_pool: num_extra_threads worker threads plus the waiting caller, which runs queued tasks too, so wait_group() never idles
// while there's work (and nested or concurrent groups can't deadlock). Groups are counted separately, so concurrent opt-in calls may share the pool.
// The workers are pthreads (POSIX, WASI threads), so a thread that can't be created makes start() fail instead of terminating the process
// (std::thread can only report that by throwing, and these builds have exceptions off). Windows uses std::thread: a failed thread creation
// there terminates (MSVC builds with _HAS_EXCEPTIONS=0).
class capi_job_pool final : public transcoder_job_pool
{
public:
	capi_job_pool() { }

	// Starts the workers. False if one can't be created (the ones already started are stopped again).
	bool start(uint32_t num_extra_threads)
	{
#if !defined(_WIN32) && !defined(__wasi__)
		m_pid = getpid();
#endif
		m_threads.reserve(num_extra_threads);
		for (uint32_t i = 0; i < num_extra_threads; i++)
		{
#ifdef _WIN32
			m_threads.emplace_back([this] { worker(); });
#else
			pthread_t t;
			if (pthread_create(&t, nullptr, worker_entry, this) != 0)
			{
				stop();
				return false;
			}
			m_threads.push_back(t);
#endif
		}
		return true;
	}

	~capi_job_pool() override
	{
		stop();
	}

	// fork(): a child process inherits the pool object but not its threads. True if this process created the pool.
	bool owned_by_this_process() const
	{
#if !defined(_WIN32) && !defined(__wasi__)
		return m_pid == getpid();
#else
		return true;
#endif
	}

	uint32_t get_total_threads() const override { return 1 + (uint32_t)m_threads.size(); }

	job_group_handle begin_group() override { return new group(); }

	// noexcept: push_back() allocates; out of memory terminates instead of throwing (queue_task() never throws).
	void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) noexcept override
	{
		{
			std::lock_guard<std::mutex> lk(m_mutex);
			static_cast<group*>(h)->m_pending++;
			m_tasks.push_back({ static_cast<group*>(h), pTask, pData, task_index });
		}
		m_work_cv.notify_one();
	}

	void wait_group(job_group_handle h) override
	{
		group* pGroup = static_cast<group*>(h);
		std::unique_lock<std::mutex> lk(m_mutex);
		while (pGroup->m_pending)
		{
			if (m_tasks.size())
				run_one(lk);
			else
				m_done_cv.wait(lk);
		}
		lk.unlock();
		delete pGroup;
	}

private:
	struct group { uint32_t m_pending = 0; }; // queued + running tasks, guarded by m_mutex
	struct task { group* m_pGroup; job_task_func_ptr m_pFunc; void* m_pData; uint32_t m_index; };

	std::mutex m_mutex;
	std::condition_variable m_work_cv, m_done_cv;
	std::deque<task> m_tasks;
#ifdef _WIN32
	std::vector<std::thread> m_threads;
#else
	std::vector<pthread_t> m_threads;
	static void* worker_entry(void* pPool) { static_cast<capi_job_pool*>(pPool)->worker(); return nullptr; }
#endif
#if !defined(_WIN32) && !defined(__wasi__)
	pid_t m_pid = 0;
#endif
	bool m_kill = false;

	// Stops and joins the workers (no task may be queued or running: the in-flight count guarantees that).
	void stop()
	{
		{
			std::lock_guard<std::mutex> lk(m_mutex);
			m_kill = true;
		}
		m_work_cv.notify_all();
#ifdef _WIN32
		for (std::thread& t : m_threads)
			t.join();
#else
		for (pthread_t t : m_threads)
			pthread_join(t, nullptr);
#endif
		m_threads.clear();
	}

	// Called with lk locked and a task queued: runs it unlocked, then retires it.
	void run_one(std::unique_lock<std::mutex>& lk)
	{
		const task t = m_tasks.front();
		m_tasks.pop_front();
		lk.unlock();
		t.m_pFunc(t.m_pData, t.m_index);
		lk.lock();
		if (!--t.m_pGroup->m_pending)
			m_done_cv.notify_all();
	}

	void worker()
	{
		std::unique_lock<std::mutex> lk(m_mutex);
		for ( ; ; )
		{
			m_work_cv.wait(lk, [this] { return m_kill || m_tasks.size(); });
			if (m_tasks.empty())
				return; // killed and no work left
			run_one(lk);
		}
	}
};

static std::mutex g_bt_job_pool_mutex;				// guards the three below (constexpr constructed: no global constructor needed)
static capi_job_pool* g_pBt_job_pool;				// the pool set with basisu_transcoder_set_job_pool(), or nullptr
static uint32_t g_bt_job_pool_extra_threads;
static uint32_t g_bt_job_pool_calls_in_flight;		// opt-in calls (BT_DECODE_FLAGS_ALLOW_JOB_POOL / BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL) running now
#endif

// Counts an opt-in call as in flight for its lifetime, so bt_set_job_pool_threads() never replaces the pool under it.
class bt_job_pool_call_scope
{
public:
	explicit bt_job_pool_call_scope(bool opt_in) : m_opt_in(opt_in)
	{
#if BT_CAPI_JOB_POOL
		if (m_opt_in)
		{
			std::lock_guard<std::mutex> lk(g_bt_job_pool_mutex);
			g_bt_job_pool_calls_in_flight++;
		}
#endif
	}

	~bt_job_pool_call_scope()
	{
#if BT_CAPI_JOB_POOL
		if (m_opt_in)
		{
			std::lock_guard<std::mutex> lk(g_bt_job_pool_mutex);
			g_bt_job_pool_calls_in_flight--;
		}
#else
		(void)m_opt_in;
#endif
	}

private:
	bool m_opt_in;
};

BU_WASM_EXPORT("bt_is_job_pool_supported")
wasm_bool_t bt_is_job_pool_supported()
{
	return BT_CAPI_JOB_POOL;
}

BU_WASM_EXPORT("bt_set_job_pool_threads")
wasm_bool_t bt_set_job_pool_threads(uint32_t num_extra_threads)
{
#if BT_CAPI_JOB_POOL
	if (num_extra_threads > BT_MAX_JOB_POOL_EXTRA_THREADS)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_set_job_pool_threads: num_extra_threads %u is above %u\n", num_extra_threads, BT_MAX_JOB_POOL_EXTRA_THREADS);
		return false;
	}

	std::lock_guard<std::mutex> lk(g_bt_job_pool_mutex);

	// After fork() the child has the parent's pool object but none of its threads (and none of its other threads' in-flight calls): drop it
	// without joining (its memory is leaked on purpose).
	if ((g_pBt_job_pool) && (!g_pBt_job_pool->owned_by_this_process()))
	{
		if (basisu_transcoder_get_job_pool() == g_pBt_job_pool)
			basisu_transcoder_set_job_pool(nullptr);
		g_pBt_job_pool = nullptr;
		g_bt_job_pool_extra_threads = 0;
		g_bt_job_pool_calls_in_flight = 0;
	}

	// A no-op only if the installed global pool is this API's own pool of that size (or none, for 0).
	if ((num_extra_threads == g_bt_job_pool_extra_threads) && (basisu_transcoder_get_job_pool() == g_pBt_job_pool))
		return true;

	// Busy: timing, not a caller error (a multithreaded host may simply retry), so no caller-error assert.
	if (g_bt_job_pool_calls_in_flight)
	{
		BASISU_DEVEL_ERROR("bt_set_job_pool_threads: %u opt-in transcode/encode call(s) are using the job pool: can't change it now\n", g_bt_job_pool_calls_in_flight);
		return false;
	}

	basisu_transcoder_set_job_pool(nullptr);
	delete g_pBt_job_pool;
	g_pBt_job_pool = nullptr;
	g_bt_job_pool_extra_threads = 0;

	if (num_extra_threads)
	{
		capi_job_pool* pPool = new capi_job_pool();
		if (!pPool->start(num_extra_threads))
		{
			delete pPool;
			BASISU_DEVEL_ERROR("bt_set_job_pool_threads: couldn't create %u worker threads\n", num_extra_threads);
			return false;
		}
		g_pBt_job_pool = pPool;
		g_bt_job_pool_extra_threads = num_extra_threads;
		basisu_transcoder_set_job_pool(g_pBt_job_pool);
	}

	return true;
#else
	if (num_extra_threads)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_set_job_pool_threads: this build has no thread support (see bt_is_job_pool_supported())\n");
		return false;
	}
	return true;
#endif
}

BU_WASM_EXPORT("bt_get_job_pool_threads")
uint32_t bt_get_job_pool_threads()
{
#if BT_CAPI_JOB_POOL
	std::lock_guard<std::mutex> lk(g_bt_job_pool_mutex);
	// Only while this API's own pool is the installed one (not after a host replaced it, or in a forked child).
	const bool ours = (g_pBt_job_pool) && (g_pBt_job_pool->owned_by_this_process()) && (basisu_transcoder_get_job_pool() == g_pBt_job_pool);
	return ours ? g_bt_job_pool_extra_threads : 0;
#else
	return 0;
#endif
}

// basis_tex_format helpers

BU_WASM_EXPORT("bt_basis_tex_format_is_xuastc_ldr")
wasm_bool_t bt_basis_tex_format_is_xuastc_ldr(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return false;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);
	
	return basis_tex_format_is_xuastc_ldr(tex_fmt);
}

BU_WASM_EXPORT("bt_basis_tex_format_is_astc_ldr")
wasm_bool_t bt_basis_tex_format_is_astc_ldr(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return false;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);

	return basis_tex_format_is_astc_ldr(tex_fmt);
}

BU_WASM_EXPORT("bt_basis_tex_format_is_xubc7")
wasm_bool_t bt_basis_tex_format_is_xubc7(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return false;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);

	return basis_tex_format_is_xubc7(tex_fmt);
}

BU_WASM_EXPORT("bt_basis_tex_format_get_block_width")
uint32_t bt_basis_tex_format_get_block_width(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return 0;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);

	return basis_tex_format_get_block_width(tex_fmt);
}

BU_WASM_EXPORT("bt_basis_tex_format_get_block_height")
uint32_t bt_basis_tex_format_get_block_height(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return 0;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);

	return basis_tex_format_get_block_height(tex_fmt);
}

BU_WASM_EXPORT("bt_basis_tex_format_is_hdr")
wasm_bool_t bt_basis_tex_format_is_hdr(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return false;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);

	return basis_tex_format_is_hdr(tex_fmt);
}

BU_WASM_EXPORT("bt_basis_tex_format_is_ldr")
wasm_bool_t bt_basis_tex_format_is_ldr(uint32_t basis_tex_fmt_u32)
{
	BASIST_ASSERT(basis_tex_fmt_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_fmt_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return false;

	basis_tex_format tex_fmt = static_cast<basis_tex_format>(basis_tex_fmt_u32);

	return basis_tex_format_is_ldr(tex_fmt);
}

// The BT_TF_* mirror (basisu_wasm_api_common.h) must match basist::transcoder_texture_format.
static_assert(BT_TF_ETC1_RGB == (int)transcoder_texture_format::cTFETC1_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_ETC2_RGBA == (int)transcoder_texture_format::cTFETC2_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_BC1_RGB == (int)transcoder_texture_format::cTFBC1_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_BC3_RGBA == (int)transcoder_texture_format::cTFBC3_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_BC4_R == (int)transcoder_texture_format::cTFBC4_R, "BT_TF_* mismatch");
static_assert(BT_TF_BC5_RG == (int)transcoder_texture_format::cTFBC5_RG, "BT_TF_* mismatch");
static_assert(BT_TF_BC7_RGBA == (int)transcoder_texture_format::cTFBC7_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_PVRTC1_4_RGB == (int)transcoder_texture_format::cTFPVRTC1_4_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_PVRTC1_4_RGBA == (int)transcoder_texture_format::cTFPVRTC1_4_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_4X4_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ATC_RGB == (int)transcoder_texture_format::cTFATC_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_ATC_RGBA == (int)transcoder_texture_format::cTFATC_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_FXT1_RGB == (int)transcoder_texture_format::cTFFXT1_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_PVRTC2_4_RGB == (int)transcoder_texture_format::cTFPVRTC2_4_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_PVRTC2_4_RGBA == (int)transcoder_texture_format::cTFPVRTC2_4_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ETC2_EAC_R11 == (int)transcoder_texture_format::cTFETC2_EAC_R11, "BT_TF_* mismatch");
static_assert(BT_TF_ETC2_EAC_RG11 == (int)transcoder_texture_format::cTFETC2_EAC_RG11, "BT_TF_* mismatch");
static_assert(BT_TF_BC6H == (int)transcoder_texture_format::cTFBC6H, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_4X4_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_RGBA32 == (int)transcoder_texture_format::cTFRGBA32, "BT_TF_* mismatch");
static_assert(BT_TF_RGB565 == (int)transcoder_texture_format::cTFRGB565, "BT_TF_* mismatch");
static_assert(BT_TF_BGR565 == (int)transcoder_texture_format::cTFBGR565, "BT_TF_* mismatch");
static_assert(BT_TF_RGBA4444 == (int)transcoder_texture_format::cTFRGBA4444, "BT_TF_* mismatch");
static_assert(BT_TF_RGB_HALF == (int)transcoder_texture_format::cTFRGB_HALF, "BT_TF_* mismatch");
static_assert(BT_TF_RGBA_HALF == (int)transcoder_texture_format::cTFRGBA_HALF, "BT_TF_* mismatch");
static_assert(BT_TF_RGB_9E5 == (int)transcoder_texture_format::cTFRGB_9E5, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_6X6_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_6x6_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_5X4_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_5x4_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_5X5_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_5x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_6X5_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_6x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_6X6_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_8X5_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_8x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_8X6_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_8x6_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_10X5_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_10x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_10X6_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_10x6_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_8X8_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_8x8_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_10X8_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_10x8_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_10X10_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_10x10_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_12X10_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_12x10_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_LDR_12X12_RGBA == (int)transcoder_texture_format::cTFASTC_LDR_12x12_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ETC2_RGB == (int)transcoder_texture_format::cTFETC2_RGB, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_5X4_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_5x4_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_5X5_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_5x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_6X5_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_6x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_8X5_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_8x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_8X6_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_8x6_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_10X5_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_10x5_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_10X6_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_10x6_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_8X8_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_8x8_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_10X8_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_10x8_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_10X10_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_10x10_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_12X10_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_12x10_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_ASTC_HDR_12X12_RGBA == (int)transcoder_texture_format::cTFASTC_HDR_12x12_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_BC2_RGBA == (int)transcoder_texture_format::cTFBC2_RGBA, "BT_TF_* mismatch");
static_assert(BT_TF_TOTAL_TEXTURE_FORMATS == (int)transcoder_texture_format::cTFTotalTextureFormats, "BT_TF_* mismatch");
// The BTF_* mirror (basisu_wasm_api_common.h) must match basist::basis_tex_format.
static_assert(BTF_ETC1S == (int)basis_tex_format::cETC1S, "BTF_* mismatch");
static_assert(BTF_UASTC_LDR_4X4 == (int)basis_tex_format::cUASTC_LDR_4x4, "BTF_* mismatch");
static_assert(BTF_UASTC_HDR_4X4 == (int)basis_tex_format::cUASTC_HDR_4x4, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_6X6 == (int)basis_tex_format::cASTC_HDR_6x6, "BTF_* mismatch");
static_assert(BTF_UASTC_HDR_6X6 == (int)basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_4X4 == (int)basis_tex_format::cXUASTC_LDR_4x4, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_5X4 == (int)basis_tex_format::cXUASTC_LDR_5x4, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_5X5 == (int)basis_tex_format::cXUASTC_LDR_5x5, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_6X5 == (int)basis_tex_format::cXUASTC_LDR_6x5, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_6X6 == (int)basis_tex_format::cXUASTC_LDR_6x6, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_8X5 == (int)basis_tex_format::cXUASTC_LDR_8x5, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_8X6 == (int)basis_tex_format::cXUASTC_LDR_8x6, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_10X5 == (int)basis_tex_format::cXUASTC_LDR_10x5, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_10X6 == (int)basis_tex_format::cXUASTC_LDR_10x6, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_8X8 == (int)basis_tex_format::cXUASTC_LDR_8x8, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_10X8 == (int)basis_tex_format::cXUASTC_LDR_10x8, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_10X10 == (int)basis_tex_format::cXUASTC_LDR_10x10, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_12X10 == (int)basis_tex_format::cXUASTC_LDR_12x10, "BTF_* mismatch");
static_assert(BTF_XUASTC_LDR_12X12 == (int)basis_tex_format::cXUASTC_LDR_12x12, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_4X4 == (int)basis_tex_format::cASTC_LDR_4x4, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_5X4 == (int)basis_tex_format::cASTC_LDR_5x4, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_5X5 == (int)basis_tex_format::cASTC_LDR_5x5, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_6X5 == (int)basis_tex_format::cASTC_LDR_6x5, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_6X6 == (int)basis_tex_format::cASTC_LDR_6x6, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_8X5 == (int)basis_tex_format::cASTC_LDR_8x5, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_8X6 == (int)basis_tex_format::cASTC_LDR_8x6, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_10X5 == (int)basis_tex_format::cASTC_LDR_10x5, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_10X6 == (int)basis_tex_format::cASTC_LDR_10x6, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_8X8 == (int)basis_tex_format::cASTC_LDR_8x8, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_10X8 == (int)basis_tex_format::cASTC_LDR_10x8, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_10X10 == (int)basis_tex_format::cASTC_LDR_10x10, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_12X10 == (int)basis_tex_format::cASTC_LDR_12x10, "BTF_* mismatch");
static_assert(BTF_ASTC_LDR_12X12 == (int)basis_tex_format::cASTC_LDR_12x12, "BTF_* mismatch");
static_assert(BTF_XUBC7 == (int)basis_tex_format::cXUBC7, "BTF_* mismatch");
static_assert(BTF_BC1 == (int)basis_tex_format::cBC1, "BTF_* mismatch");
static_assert(BTF_BC2 == (int)basis_tex_format::cBC2, "BTF_* mismatch");
static_assert(BTF_BC3 == (int)basis_tex_format::cBC3, "BTF_* mismatch");
static_assert(BTF_BC4 == (int)basis_tex_format::cBC4, "BTF_* mismatch");
static_assert(BTF_BC5 == (int)basis_tex_format::cBC5, "BTF_* mismatch");
static_assert(BTF_BC7 == (int)basis_tex_format::cBC7, "BTF_* mismatch");
static_assert(BTF_BC6H == (int)basis_tex_format::cBC6H, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_4X4 == (int)basis_tex_format::cASTC_HDR_4x4, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_5X4 == (int)basis_tex_format::cASTC_HDR_5x4, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_5X5 == (int)basis_tex_format::cASTC_HDR_5x5, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_6X5 == (int)basis_tex_format::cASTC_HDR_6x5, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_8X5 == (int)basis_tex_format::cASTC_HDR_8x5, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_8X6 == (int)basis_tex_format::cASTC_HDR_8x6, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_10X5 == (int)basis_tex_format::cASTC_HDR_10x5, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_10X6 == (int)basis_tex_format::cASTC_HDR_10x6, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_8X8 == (int)basis_tex_format::cASTC_HDR_8x8, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_10X8 == (int)basis_tex_format::cASTC_HDR_10x8, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_10X10 == (int)basis_tex_format::cASTC_HDR_10x10, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_12X10 == (int)basis_tex_format::cASTC_HDR_12x10, "BTF_* mismatch");
static_assert(BTF_ASTC_HDR_12X12 == (int)basis_tex_format::cASTC_HDR_12x12, "BTF_* mismatch");
static_assert(BTF_TOTAL_FORMATS == (int)basis_tex_format::cTotalFormats, "BTF_* mismatch");

static_assert((BT_DECODE_FLAGS_HIGH_QUALITY == (int)cDecodeFlagsHighQuality) && (BT_DECODE_FLAGS_DEPRECATED_NO_ETC1S_CHROMA_FILTERING == (int)cDecodeFlagsDeprecatedNoETC1SChromaFiltering) && (BT_DECODE_FLAGS_XUASTC_LDR_DISABLE_FAST_BC7_TRANSCODING == (int)cDecodeFlagXUASTCLDRDisableFastBC7Transcoding) &&
	(BT_DECODE_FLAGS_ALLOW_JOB_POOL == (int)cDecodeFlagsAllowJobPool) && (BT_DECODE_FLAGS_NO_FULL_ETC2_ENCODER == (int)cDecodeFlagsNoFullETC2Encoder) &&
	(BT_DECODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA == (int)cDecodeFlagsBC7ExactOpaqueAlpha) &&
	(BT_DECODE_FLAGS_ETC1S_HIGH_QUALITY_CHROMA_FILTERING == (int)cDecodeFlagsETC1SHighQualityChromaFiltering), "BT_DECODE_FLAGS_* mismatch");

// transcoder_texture_format helpers

BU_WASM_EXPORT("bt_basis_get_bytes_per_block_or_pixel")
uint32_t bt_basis_get_bytes_per_block_or_pixel(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return 0;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_get_bytes_per_block_or_pixel(fmt);
}

BU_WASM_EXPORT("bt_basis_transcoder_format_has_alpha")
wasm_bool_t bt_basis_transcoder_format_has_alpha(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;
	
	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_transcoder_format_has_alpha(fmt);
}

BU_WASM_EXPORT("bt_basis_transcoder_format_is_hdr")
wasm_bool_t bt_basis_transcoder_format_is_hdr(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_transcoder_format_is_hdr(fmt);
}

BU_WASM_EXPORT("bt_basis_transcoder_format_is_ldr")
wasm_bool_t bt_basis_transcoder_format_is_ldr(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_transcoder_format_is_ldr(fmt);
}

BU_WASM_EXPORT("bt_basis_transcoder_texture_format_is_astc")
wasm_bool_t bt_basis_transcoder_texture_format_is_astc(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_is_transcoder_texture_format_astc(fmt);
}

BU_WASM_EXPORT("bt_basis_transcoder_format_is_uncompressed")
wasm_bool_t bt_basis_transcoder_format_is_uncompressed(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_transcoder_format_is_uncompressed(fmt);
}

BU_WASM_EXPORT("bt_basis_get_uncompressed_bytes_per_pixel")
uint32_t bt_basis_get_uncompressed_bytes_per_pixel(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return 0;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_get_uncompressed_bytes_per_pixel(fmt);
}

BU_WASM_EXPORT("bt_basis_get_block_width")
uint32_t bt_basis_get_block_width(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return 0;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_get_block_width(fmt);
}

BU_WASM_EXPORT("bt_basis_get_block_height")
uint32_t bt_basis_get_block_height(uint32_t transcoder_texture_format_u32)
{
	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return 0;

	transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	return basis_get_block_height(fmt);
}

// An invalid basis_tex_format_u32 returns cTFASTC_LDR_4x4_RGBA, a valid format (see the declaration): callers must validate it first.
BU_WASM_EXPORT("bt_basis_get_transcoder_texture_format_from_basis_tex_format")
uint32_t bt_basis_get_transcoder_texture_format_from_basis_tex_format(uint32_t basis_tex_format_u32)
{
	BASIST_ASSERT(basis_tex_format_u32 < (uint32_t)basis_tex_format::cTotalFormats);
	if (basis_tex_format_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
		return (uint32_t)transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
	
	basis_tex_format fmt = static_cast<basis_tex_format>(basis_tex_format_u32);

	return (uint32_t)basis_get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(fmt);
}

BU_WASM_EXPORT("bt_basis_is_format_supported")
wasm_bool_t bt_basis_is_format_supported(uint32_t transcoder_texture_format_u32, uint32_t basis_tex_format_u32)
{
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_basis_is_format_supported: invalid transcoder_texture_format %u\n", transcoder_texture_format_u32);
		return false;
	}
	if (basis_tex_format_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_basis_is_format_supported: invalid basis_tex_format %u\n", basis_tex_format_u32);
		return false;
	}

	transcoder_texture_format transcoder_tex_fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);
	basis_tex_format basis_tex_fmt = static_cast<basis_tex_format>(basis_tex_format_u32);

	return basis_is_format_supported(transcoder_tex_fmt, basis_tex_fmt);
}

BU_WASM_EXPORT("bt_basis_will_deblock")
wasm_bool_t bt_basis_will_deblock(uint32_t transcoder_texture_format_u32, uint32_t basis_tex_format_u32, uint32_t decode_flags)
{
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_basis_will_deblock: invalid transcoder_texture_format %u\n", transcoder_texture_format_u32);
		return false;
	}
	if (basis_tex_format_u32 >= (uint32_t)basis_tex_format::cTotalFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_basis_will_deblock: invalid basis_tex_format %u\n", basis_tex_format_u32);
		return false;
	}

	return basis_will_deblock(static_cast<transcoder_texture_format>(transcoder_texture_format_u32), static_cast<basis_tex_format>(basis_tex_format_u32), decode_flags);
}

// basis_compute_transcoded_image_size_in_bytes() computes in 64 bits and returns 0 if the size doesn't fit in 32 bits (ebdb86f); this pre-check predates that and is kept. Returns true if its result
// (and its intermediate products) fit into 32 bits: same formulas, in 64 bits.
static bool transcoded_image_size_fits_u32(transcoder_texture_format fmt, uint32_t orig_width, uint32_t orig_height)
{
	uint64_t size;

	if (basis_transcoder_format_is_uncompressed(fmt))
	{
		size = (uint64_t)orig_width * basis_get_uncompressed_bytes_per_pixel(fmt) * orig_height;
	}
	else if ((fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA))
	{
		const uint64_t width = basisu::maximum<uint64_t>(8, ((uint64_t)orig_width + 3) & ~3ULL);
		const uint64_t height = basisu::maximum<uint64_t>(8, ((uint64_t)orig_height + 3) & ~3ULL);
		size = width * height * 4 + 7;
	}
	else
	{
		const uint64_t block_width = basis_get_block_width(fmt), block_height = basis_get_block_height(fmt);
		size = (((uint64_t)orig_width + block_width - 1) / block_width) * (((uint64_t)orig_height + block_height - 1) / block_height) * basis_get_bytes_per_block_or_pixel(fmt);
	}

	return size <= UINT32_MAX;
}

BU_WASM_EXPORT("bt_basis_compute_transcoded_image_size_in_bytes")
uint32_t bt_basis_compute_transcoded_image_size_in_bytes(uint32_t transcoder_texture_format_u32, uint32_t orig_width, uint32_t orig_height)
{
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_basis_compute_transcoded_image_size_in_bytes: invalid transcoder_texture_format\n");
		return 0;
	}

	if ((!orig_width) || (!orig_height))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_basis_compute_transcoded_image_size_in_bytes: orig_width or orig_height is 0\n");
		return 0;
	}

	transcoder_texture_format transcoder_tex_fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	if (!transcoded_image_size_fits_u32(transcoder_tex_fmt, orig_width, orig_height))
		return 0;

	return basis_compute_transcoded_image_size_in_bytes(transcoder_tex_fmt, orig_width, orig_height);
}

// KTX2 inspection and transcoding helpers

const uint32_t KTX2_HANDLE_MAGIC = 0xAB21EF20;

struct ktx2_handle_t
{
	uint32_t m_magic = KTX2_HANDLE_MAGIC;
	ktx2_transcoder m_transcoder;
	bool m_transcoding_started = false; // set once bt_ktx2_start_transcoding() succeeds
};

// Returns the KTX2 handle, or nullptr for a null or invalid handle (a caller error: asserts in Debug builds). pFunc names the API function.
static ktx2_handle_t* get_ktx2_handle(uint64_t handle, const char* pFunc)
{
	(void)pFunc;

	if (!handle)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: null handle\n", pFunc);
		return nullptr;
	}

	ktx2_handle_t* pHandle = reinterpret_cast<ktx2_handle_t*>(wasm_ptr(handle));

	if (pHandle->m_magic != KTX2_HANDLE_MAGIC)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: invalid handle\n", pFunc);
		return nullptr;
	}

	return pHandle;
}

BU_WASM_EXPORT("bt_ktx2_open")
uint64_t bt_ktx2_open(uint64_t data_mem_ofs, uint32_t data_len)
{
	if (!data_mem_ofs || (data_len < 4))
		return 0;

	ktx2_handle_t* pHandle = new ktx2_handle_t();
	
	if (!pHandle->m_transcoder.init(wasm_ptr(data_mem_ofs), data_len))
	{
		delete pHandle;
		return 0;
	}

	return wasm_offset(pHandle);
}

BU_WASM_EXPORT("bt_ktx2_close")
void bt_ktx2_close(uint64_t handle)
{
	if (!handle)
		return;
		
	ktx2_handle_t* pHandle = reinterpret_cast<ktx2_handle_t *>(wasm_ptr(handle));

	BASIST_ASSERT(pHandle->m_magic == KTX2_HANDLE_MAGIC);
	if (pHandle->m_magic != KTX2_HANDLE_MAGIC)
		return;

	// A stale (closed) handle fails the magic check instead of passing it, while the memory isn't reused. Volatile: a plain store right
	// before delete is a dead store the compiler may remove.
	*static_cast<volatile uint32_t*>(&pHandle->m_magic) = 0;
	delete pHandle;
}

BU_WASM_EXPORT("bt_ktx2_get_width")
uint32_t bt_ktx2_get_width(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_width");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_width();
}

BU_WASM_EXPORT("bt_ktx2_get_height")
uint32_t bt_ktx2_get_height(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_height");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_height();
}

BU_WASM_EXPORT("bt_ktx2_get_levels")
uint32_t bt_ktx2_get_levels(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_levels");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_levels();
}

BU_WASM_EXPORT("bt_ktx2_get_faces")
uint32_t bt_ktx2_get_faces(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_faces");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_faces();
}

BU_WASM_EXPORT("bt_ktx2_get_layers")
uint32_t bt_ktx2_get_layers(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_layers");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_layers();
}

BU_WASM_EXPORT("bt_ktx2_get_basis_tex_format")
uint32_t bt_ktx2_get_basis_tex_format(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_basis_tex_format");
	if (!pHandle)
		return 0;

	return (uint32_t)pHandle->m_transcoder.get_basis_tex_format();
}

BU_WASM_EXPORT("bt_ktx2_is_etc1s")
wasm_bool_t bt_ktx2_is_etc1s(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_etc1s");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_etc1s();
}

BU_WASM_EXPORT("bt_ktx2_is_uastc_ldr_4x4")
wasm_bool_t bt_ktx2_is_uastc_ldr_4x4(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_uastc_ldr_4x4");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_uastc();
}

BU_WASM_EXPORT("bt_ktx2_is_hdr")
wasm_bool_t bt_ktx2_is_hdr(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_hdr");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_hdr();
}

BU_WASM_EXPORT("bt_ktx2_is_hdr_4x4")
wasm_bool_t bt_ktx2_is_hdr_4x4(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_hdr_4x4");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_hdr_4x4();
}

BU_WASM_EXPORT("bt_ktx2_is_hdr_6x6")
wasm_bool_t bt_ktx2_is_hdr_6x6(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_hdr_6x6");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_hdr_6x6();
}

BU_WASM_EXPORT("bt_ktx2_is_ldr")
wasm_bool_t bt_ktx2_is_ldr(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_ldr");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_ldr();
}

BU_WASM_EXPORT("bt_ktx2_is_astc_ldr")
wasm_bool_t bt_ktx2_is_astc_ldr(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_astc_ldr");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_astc_ldr();
}

BU_WASM_EXPORT("bt_ktx2_is_xuastc_ldr")
wasm_bool_t bt_ktx2_is_xuastc_ldr(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_xuastc_ldr");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_xuastc_ldr();
}

BU_WASM_EXPORT("bt_ktx2_is_xubc7")
wasm_bool_t bt_ktx2_is_xubc7(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_xubc7");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_xubc7();
}

BU_WASM_EXPORT("bt_ktx2_is_bc")
wasm_bool_t bt_ktx2_is_bc(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_bc");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_bc();
}

BU_WASM_EXPORT("bt_ktx2_get_vk_format")
uint32_t bt_ktx2_get_vk_format(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_vk_format");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_vk_format();
}

BU_WASM_EXPORT("bt_ktx2_is_transcode_format_supported")
wasm_bool_t bt_ktx2_is_transcode_format_supported(uint64_t handle, uint32_t transcoder_texture_format_u32)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_transcode_format_supported");
	if (!pHandle)
		return false;

	// Quiet: out of range values return false.
	return pHandle->m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(transcoder_texture_format_u32));
}

BU_WASM_EXPORT("bt_ktx2_get_block_width")
uint32_t bt_ktx2_get_block_width(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_block_width");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_block_width();
}

BU_WASM_EXPORT("bt_ktx2_get_block_height")
uint32_t bt_ktx2_get_block_height(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_block_height");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_block_height();
}

BU_WASM_EXPORT("bt_ktx2_get_deblocking_filter_index")
uint32_t bt_ktx2_get_deblocking_filter_index(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_deblocking_filter_index");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_deblocking_filter_index();
}

BU_WASM_EXPORT("bt_ktx2_will_deblock")
wasm_bool_t bt_ktx2_will_deblock(uint64_t handle, uint32_t transcoder_texture_format_u32, uint32_t decode_flags)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_will_deblock");
	if (!pHandle)
		return false;

	BASIST_ASSERT(transcoder_texture_format_u32 < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;

	return pHandle->m_transcoder.will_deblock(static_cast<transcoder_texture_format>(transcoder_texture_format_u32), decode_flags);
}

BU_WASM_EXPORT("bt_ktx2_has_alpha")
wasm_bool_t bt_ktx2_has_alpha(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_has_alpha");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.get_has_alpha();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_color_model")
uint32_t bt_ktx2_get_dfd_color_model(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_color_model");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_color_model();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_color_primaries")
uint32_t bt_ktx2_get_dfd_color_primaries(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_color_primaries");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_color_primaries();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_transfer_func")
uint32_t bt_ktx2_get_dfd_transfer_func(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_transfer_func");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_transfer_func();
}

BU_WASM_EXPORT("bt_ktx2_is_srgb")
wasm_bool_t bt_ktx2_is_srgb(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_srgb");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_srgb();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_flags")
uint32_t bt_ktx2_get_dfd_flags(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_flags");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_flags();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_total_samples")
uint32_t bt_ktx2_get_dfd_total_samples(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_total_samples");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_total_samples();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_channel_id0")
uint32_t bt_ktx2_get_dfd_channel_id0(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_channel_id0");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_channel_id0();
}

BU_WASM_EXPORT("bt_ktx2_get_dfd_channel_id1")
uint32_t bt_ktx2_get_dfd_channel_id1(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_dfd_channel_id1");
	if (!pHandle)
		return 0;

	return pHandle->m_transcoder.get_dfd_channel_id1();
}

BU_WASM_EXPORT("bt_ktx2_is_video")
wasm_bool_t bt_ktx2_is_video(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_is_video");
	if (!pHandle)
		return false;

	return pHandle->m_transcoder.is_video();
}

BU_WASM_EXPORT("bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier")
float bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier");
	if (!pHandle)
		return 0.0f;

	return pHandle->m_transcoder.get_ldr_hdr_upconversion_nit_multiplier();
}

// Key/value access

// Returns the KTX2 file's key/value entry index, or nullptr for an invalid handle or index (caller errors).
static const key_value* get_ktx2_key_value(uint64_t handle, uint32_t key_value_index, const char* pFunc)
{
	(void)pFunc;

	ktx2_handle_t* pHandle = get_ktx2_handle(handle, pFunc);
	if (!pHandle)
		return nullptr;

	const key_value_vec& key_values = pHandle->m_transcoder.get_key_values();
	if (key_value_index >= key_values.size())
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: key_value_index is out of range (see bt_ktx2_get_total_key_values())\n", pFunc);
		return nullptr;
	}

	return &key_values[key_value_index];
}

// Copies size bytes from pSrc to dst_mem_ofs, plus a terminating 0 byte if dst_size > size. A destination that's too small (see the
// bt_ktx2_get_key_*_size() functions) or a null destination is a caller error.
static wasm_bool_t copy_key_value_bytes(const uint8_t* pSrc, uint32_t size, uint64_t dst_mem_ofs, uint32_t dst_size, const char* pFunc)
{
	(void)pFunc;

	if (dst_size < size)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: dst_size is too small\n", pFunc);
		return false;
	}

	if (!dst_size)
		return true;

	uint8_t* pDst = wasm_ptr(dst_mem_ofs);
	if (!pDst)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: null destination\n", pFunc);
		return false;
	}

	if (size)
		memcpy(pDst, pSrc, size);

	if (dst_size > size)
		pDst[size] = 0;

	return true;
}

BU_WASM_EXPORT("bt_ktx2_get_total_key_values")
uint32_t bt_ktx2_get_total_key_values(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_total_key_values");
	if (!pHandle)
		return 0;

	return (uint32_t)pHandle->m_transcoder.get_key_values().size();
}

BU_WASM_EXPORT("bt_ktx2_get_key_name_size")
uint32_t bt_ktx2_get_key_name_size(uint64_t handle, uint32_t key_value_index)
{
	const key_value* pKV = get_ktx2_key_value(handle, key_value_index, "bt_ktx2_get_key_name_size");
	if (!pKV)
		return 0;

	// The transcoder always zero terminates the key in memory.
	return (uint32_t)strlen((const char*)pKV->m_key.data());
}

BU_WASM_EXPORT("bt_ktx2_get_key_name")
wasm_bool_t bt_ktx2_get_key_name(uint64_t handle, uint32_t key_value_index, uint64_t dst_mem_ofs, uint32_t dst_size)
{
	const key_value* pKV = get_ktx2_key_value(handle, key_value_index, "bt_ktx2_get_key_name");
	if (!pKV)
		return false;

	const uint32_t size = (uint32_t)strlen((const char*)pKV->m_key.data());

	return copy_key_value_bytes(pKV->m_key.data(), size, dst_mem_ofs, dst_size, "bt_ktx2_get_key_name");
}

BU_WASM_EXPORT("bt_ktx2_get_key_value_size")
uint32_t bt_ktx2_get_key_value_size(uint64_t handle, uint32_t key_value_index)
{
	const key_value* pKV = get_ktx2_key_value(handle, key_value_index, "bt_ktx2_get_key_value_size");
	if (!pKV)
		return 0;

	// The transcoder appends a 0 byte to the value in memory, which isn't part of the file's value.
	return pKV->m_value.size() ? (uint32_t)(pKV->m_value.size() - 1) : 0;
}

BU_WASM_EXPORT("bt_ktx2_get_key_value")
wasm_bool_t bt_ktx2_get_key_value(uint64_t handle, uint32_t key_value_index, uint64_t dst_mem_ofs, uint32_t dst_size)
{
	const key_value* pKV = get_ktx2_key_value(handle, key_value_index, "bt_ktx2_get_key_value");
	if (!pKV)
		return false;

	const uint32_t size = pKV->m_value.size() ? (uint32_t)(pKV->m_value.size() - 1) : 0;

	return copy_key_value_bytes(pKV->m_value.data(), size, dst_mem_ofs, dst_size, "bt_ktx2_get_key_value");
}

// Gets the level info for the bt_ktx2_get_level_*() queries. A null/invalid handle or an out of range level/layer/face index is a caller
// error (ktx2_transcoder::get_image_level_info() asserts on the indices).
static bool get_ktx2_level_info(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, ktx2_image_level_info& level_info, const char* pFunc)
{
	(void)pFunc;

	ktx2_handle_t* pHandle = get_ktx2_handle(handle, pFunc);
	if (!pHandle)
		return false;

	// FIXME slow - most info is thrown away.
	if (!pHandle->m_transcoder.get_image_level_info(level_info, level_index, layer_index, face_index))
	{
		BASISU_DEVEL_ERROR("%s: level_index, layer_index or face_index is out of range\n", pFunc);
		return false;
	}

	return true;
}

BU_WASM_EXPORT("bt_ktx2_get_level_orig_width")
uint32_t bt_ktx2_get_level_orig_width(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_orig_width"))
		return 0;

	return level_info.m_orig_width;
}

BU_WASM_EXPORT("bt_ktx2_get_level_orig_height")
uint32_t bt_ktx2_get_level_orig_height(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_orig_height"))
		return 0;

	return level_info.m_orig_height;
}

BU_WASM_EXPORT("bt_ktx2_get_level_actual_width")
uint32_t bt_ktx2_get_level_actual_width(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_actual_width"))
		return 0;

	return level_info.m_width;
}

BU_WASM_EXPORT("bt_ktx2_get_level_actual_height")
uint32_t bt_ktx2_get_level_actual_height(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_actual_height"))
		return 0;

	return level_info.m_height;
}

BU_WASM_EXPORT("bt_ktx2_get_level_num_blocks_x")
uint32_t bt_ktx2_get_level_num_blocks_x(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_num_blocks_x"))
		return 0;

	return level_info.m_num_blocks_x;
}

BU_WASM_EXPORT("bt_ktx2_get_level_num_blocks_y")
uint32_t bt_ktx2_get_level_num_blocks_y(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_num_blocks_y"))
		return 0;

	return level_info.m_num_blocks_y;
}

BU_WASM_EXPORT("bt_ktx2_get_level_total_blocks")
uint32_t bt_ktx2_get_level_total_blocks(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_total_blocks"))
		return 0;

	return level_info.m_total_blocks;
}

BU_WASM_EXPORT("bt_ktx2_get_level_alpha_flag")
wasm_bool_t bt_ktx2_get_level_alpha_flag(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_alpha_flag"))
		return false;

	return level_info.m_alpha_flag;
}

BU_WASM_EXPORT("bt_ktx2_get_level_iframe_flag")
wasm_bool_t bt_ktx2_get_level_iframe_flag(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_iframe_flag"))
		return false;

	return level_info.m_iframe_flag;
}

BU_WASM_EXPORT("bt_ktx2_get_level_num_stripes")
uint32_t bt_ktx2_get_level_num_stripes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	// Caller errors first (the handle and the indices: one record, from get_ktx2_handle() or ktx2_transcoder::get_image_level_info()).
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_num_stripes"))
		return 0;

	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_get_level_num_stripes");
	if (!pHandle)
		return 0;

	// XUASTC LDR and XUBC7 images can be striped: their stripe data is located like bt_ktx2_transcode_image_level() does, which needs
	// bt_ktx2_start_transcoding() first.
	const basis_tex_format src_fmt = pHandle->m_transcoder.get_basis_tex_format();
	if ((!pHandle->m_transcoding_started) && ((basis_tex_format_is_xuastc_ldr(src_fmt)) || (src_fmt == basis_tex_format::cXUBC7)))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_get_level_num_stripes: must call bt_ktx2_start_transcoding() first\n");
		return 0;
	}

	// The image's stripe data can still be invalid (corrupt file data, an obsolete stripe container): not a caller error, no assert.
	bool valid = false;
	const uint32_t num_stripes = pHandle->m_transcoder.get_image_level_num_stripes(level_index, layer_index, face_index, nullptr, &valid);
	return valid ? num_stripes : 0;
}

BU_WASM_EXPORT("bt_ktx2_get_level_transcoded_size_in_bytes")
uint32_t bt_ktx2_get_level_transcoded_size_in_bytes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32)
{
	ktx2_image_level_info level_info;
	if (!get_ktx2_level_info(handle, level_index, layer_index, face_index, level_info, "bt_ktx2_get_level_transcoded_size_in_bytes"))
		return 0;

	// Validates the format and the 32-bit size (logs and asserts on a bad format).
	return bt_basis_compute_transcoded_image_size_in_bytes(transcoder_texture_format_u32, level_info.m_orig_width, level_info.m_orig_height);
}

BU_WASM_EXPORT("bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels")
uint32_t bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32)
{
	const uint32_t size_in_bytes = bt_ktx2_get_level_transcoded_size_in_bytes(handle, level_index, layer_index, face_index, transcoder_texture_format_u32);
	if (!size_in_bytes)
		return 0;

	// Exact: the byte size is a whole number of blocks (or pixels) of this format.
	return size_in_bytes / basis_get_bytes_per_block_or_pixel(static_cast<transcoder_texture_format>(transcoder_texture_format_u32));
}

BU_WASM_EXPORT("bt_ktx2_start_transcoding")
wasm_bool_t bt_ktx2_start_transcoding(uint64_t handle)
{
	ktx2_handle_t* pHandle = get_ktx2_handle(handle, "bt_ktx2_start_transcoding");
	if (!pHandle)
		return false;

	// A failure here depends on the file's data (corrupt file), so it doesn't assert.
	if (!pHandle->m_transcoder.start_transcoding())
		return false;

	pHandle->m_transcoding_started = true;
	return true;
}

const uint32_t KTX2_TRANSCODE_STATE_MAGIC = 0x2B21CF21;

struct ktx2_transcode_state_t
{
	uint32_t m_magic = KTX2_TRANSCODE_STATE_MAGIC;

	ktx2_transcoder_state m_state;
};

BU_WASM_EXPORT("bt_ktx2_create_transcode_state")
uint64_t bt_ktx2_create_transcode_state()
{
	return wasm_offset(new ktx2_transcode_state_t());
}

BU_WASM_EXPORT("bt_ktx2_destroy_transcode_state")
void bt_ktx2_destroy_transcode_state(uint64_t handle)
{
	if (!handle)
		return;

	ktx2_transcode_state_t* pState = reinterpret_cast<ktx2_transcode_state_t*>(wasm_ptr(handle));

	BASIST_ASSERT(pState->m_magic == KTX2_TRANSCODE_STATE_MAGIC);
	if (pState->m_magic != KTX2_TRANSCODE_STATE_MAGIC)
		return;

	*static_cast<volatile uint32_t*>(&pState->m_magic) = 0; // as in bt_ktx2_close()
	delete pState;
}

// Resets a transcode state, e.g. before using it with another KTX2 file. A 0 handle (no state) is ignored.
BU_WASM_EXPORT("bt_ktx2_clear_transcode_state")
void bt_ktx2_clear_transcode_state(uint64_t handle)
{
	if (!handle)
		return;

	ktx2_transcode_state_t* pState = reinterpret_cast<ktx2_transcode_state_t*>(wasm_ptr(handle));

	BASIST_ASSERT(pState->m_magic == KTX2_TRANSCODE_STATE_MAGIC);
	if (pState->m_magic != KTX2_TRANSCODE_STATE_MAGIC)
		return;

	pState->m_state.clear();
}

// Returns false if the transcoder could access memory outside the caller's output buffer (output_blocks_buf_size_in_blocks_or_pixels blocks or
// pixels). This is a buffer size check only: bt_ktx2_transcode_image_level() checks the rest of the output layout (no cropping, block row pitch).
// src_block_width/height: the KTX2 file's block size. etc1s_alpha_indices_in_output: the ETC1S transcoder first writes alpha indices to the output
// blocks, then reads them back (ETC1S with alpha to ASTC LDR 4x4 or PVRTC2 RGBA).
// A row pitch/rows of 0 means the defaults. 64-bit math: can't overflow, all inputs are 32-bit.
static bool output_buffer_size_ok(
	transcoder_texture_format fmt, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
	uint32_t orig_width, uint32_t orig_height, uint32_t src_block_width, uint32_t src_block_height, bool etc1s_alpha_indices_in_output,
	uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels)
{
	if (basis_transcoder_format_is_uncompressed(fmt))
	{
		const uint64_t row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : orig_width;
		const uint64_t rows = output_rows_in_pixels ? output_rows_in_pixels : orig_height;

		// The transcoders clip each source block's pixels with max_x = minimum<int>(src_block_width, row_pitch - block_x * src_block_width)
		// (same for rows): a source block starting past the row pitch/rows makes the clip negative, which wraps to a huge uint32_t loop bound, and
		// values > INT_MAX make the (int) casts negative. Cropping isn't supported: every transcoder rejects a row pitch/rows smaller than the image
		// (and bt_ktx2_transcode_image_level() rejects it before calling them), so the checks below are only defence.
		if ((!src_block_width) || (!src_block_height) || (row_pitch > 0x7FFFFFFFU) || (rows > 0x7FFFFFFFU))
			return false;

		const uint64_t src_num_blocks_x = ((uint64_t)orig_width + src_block_width - 1) / src_block_width;
		const uint64_t src_num_blocks_y = ((uint64_t)orig_height + src_block_height - 1) / src_block_height;

		if ((src_num_blocks_x) && (row_pitch < (src_num_blocks_x - 1) * src_block_width))
			return false;
		if ((src_num_blocks_y) && (rows < (src_num_blocks_y - 1) * src_block_height))
			return false;

		return (row_pitch * rows) <= output_blocks_buf_size_in_blocks_or_pixels;
	}

	// Blocks of the target format: block (x, y) is written at x + y * row_pitch, and a row pitch of 0 means the # of blocks per row.
	// PVRTC1 ignores the row pitch: it's always num_blocks_x * num_blocks_y contiguous (swizzled) blocks (plus, for levels smaller than 8x8
	// texels, the GL-sized 2x2 block minimum if the stated buffer size holds it; never more than the stated size; KTX2 then zeroes the rest of the
	// stated buffer). A row pitch smaller than the # of
	// blocks per row overlaps the rows but stays inside num_blocks_x * num_blocks_y blocks, which the transcoders require. But then some blocks'
	// alpha indices get overwritten before they're read back (etc1s_alpha_indices_in_output), and the garbage indices read out of bounds.
	const uint64_t block_width = basis_get_block_width(fmt), block_height = basis_get_block_height(fmt);
	const uint64_t num_blocks_x = ((uint64_t)orig_width + block_width - 1) / block_width;
	const uint64_t num_blocks_y = ((uint64_t)orig_height + block_height - 1) / block_height;
	const bool is_pvrtc1 = (fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA);
	const uint64_t row_pitch = (output_row_pitch_in_blocks_or_pixels && !is_pvrtc1) ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;

	if ((etc1s_alpha_indices_in_output) && (row_pitch < num_blocks_x) && (num_blocks_y > 1))
		return false;

	const uint64_t total_blocks = num_blocks_y ? (row_pitch * (num_blocks_y - 1) + num_blocks_x) : 0;
	return total_blocks <= output_blocks_buf_size_in_blocks_or_pixels;
}

BU_WASM_EXPORT("bt_ktx2_transcode_image_level")
wasm_bool_t bt_ktx2_transcode_image_level(
	uint64_t ktx2_handle,
	uint32_t level_index, uint32_t layer_index, uint32_t face_index,
	uint64_t output_block_mem_ofs, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
	uint32_t transcoder_texture_format_u32,
	uint32_t decode_flags,
	uint32_t output_row_pitch_in_blocks_or_pixels,
	uint32_t output_rows_in_pixels,
	int channel0, int channel1,
	uint64_t state_handle)
{
	if ((!ktx2_handle) || (!output_block_mem_ofs))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: null handle or output pointer\n");
		return false;
	}

	ktx2_handle_t* pHandle = reinterpret_cast<ktx2_handle_t*>(wasm_ptr(ktx2_handle));

	if (pHandle->m_magic != KTX2_HANDLE_MAGIC)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: invalid handle\n");
		return false;
	}

	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: invalid transcoder_texture_format\n");
		return false;
	}
	transcoder_texture_format tex_fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);

	// Policy (same as the C++ API): a caller error asserts in Debug builds, prints an accurate devel message and returns false. Every caller error
	// the transcoders check is checked here first, so the message names this API's parameters. (The transcoders' own checks stay as defense.)
	const basis_tex_format src_fmt = pHandle->m_transcoder.get_basis_tex_format();
	const bool is_pvrtc1 = (tex_fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (tex_fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA);

	// A target that's unsupported for this file, or compiled out of the transcoder (BASISD_SUPPORT_*=0), is a caller error: check
	// bt_ktx2_is_transcode_format_supported() first.
	// Exception: when PVRTC1 is rejected only because level 0 is non-power of 2 (and the file itself is otherwise supported), fall through to the
	// level-info / start_transcoding() / per-level PoT checks below so PoT mip levels still succeed, bad indices / missing start_transcoding() assert
	// in the same order as C++, and NPOT levels return a quiet false (BASISU_PVRTC1_NPOT_CALLER_ERROR()).
	if (!pHandle->m_transcoder.is_transcode_format_supported(tex_fmt))
	{
		const bool npot_pvrtc1_only = is_pvrtc1 && basis_is_format_supported(tex_fmt, src_fmt) &&
			pHandle->m_transcoder.is_transcode_format_supported(transcoder_texture_format::cTFRGBA32);
		if (!npot_pvrtc1_only)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: transcoder_texture_format isn't supported for this file (or is compiled out)\n");
			return false;
		}
	}

	ktx2_image_level_info level_info;
	if (!pHandle->m_transcoder.get_image_level_info(level_info, level_index, layer_index, face_index))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: level_index, layer_index or face_index is out of range\n");
		return false;
	}

	// ETC1S, UASTC HDR 6x6i, XUASTC LDR, XUBC7 and BC1-5/BC7 need bt_ktx2_start_transcoding() first.
	if ((!pHandle->m_transcoding_started) &&
		((src_fmt == basis_tex_format::cETC1S) || (src_fmt == basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE) || (basis_tex_format_is_xuastc_ldr(src_fmt)) ||
		 (src_fmt == basis_tex_format::cXUBC7) || (basis_tex_format_is_bc(src_fmt))))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: must call bt_ktx2_start_transcoding() first\n");
		return false;
	}

	// PVRTC1 needs power of 2 dimensions: ETC1S and UASTC LDR 4x4 check the 4x4 block grid, the other formats the image's dimensions.
	if ((tex_fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (tex_fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA))
	{
		const bool block_grid = (src_fmt == basis_tex_format::cETC1S) || (src_fmt == basis_tex_format::cUASTC_LDR_4x4);
		const uint32_t w = block_grid ? (((level_info.m_orig_width + 3) / 4) * 4) : level_info.m_orig_width;
		const uint32_t h = block_grid ? (((level_info.m_orig_height + 3) / 4) * 4) : level_info.m_orig_height;
		if ((!is_pow2(w)) || (!is_pow2(h)))
		{
			BASISU_PVRTC1_NPOT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: PVRTC1 requires power of 2 dimensions\n");
			return false;
		}
	}

	// ETC1S, UASTC LDR 4x4, XUASTC/ASTC LDR, XUBC7 and BC1-5/BC7: channel0/channel1 select the source channel (0-3, or -1 = auto (the default)) for BC4, BC5,
	// EAC R11 and EAC RG11. (HDR ignores them.)
	if ((src_fmt == basis_tex_format::cETC1S) || (src_fmt == basis_tex_format::cUASTC_LDR_4x4) || (basis_tex_format_is_xuastc_ldr(src_fmt)) || (basis_tex_format_is_astc_ldr(src_fmt)) ||
		(src_fmt == basis_tex_format::cXUBC7) || (basis_tex_format_is_bc(src_fmt)))
	{
		const bool uses_channel0 = (tex_fmt == transcoder_texture_format::cTFBC4_R) || (tex_fmt == transcoder_texture_format::cTFBC5_RG) ||
			(tex_fmt == transcoder_texture_format::cTFETC2_EAC_R11) || (tex_fmt == transcoder_texture_format::cTFETC2_EAC_RG11);
		const bool uses_channel1 = (tex_fmt == transcoder_texture_format::cTFBC5_RG) || (tex_fmt == transcoder_texture_format::cTFETC2_EAC_RG11);
		// Every LDR KTX2 source (Basis-family and standard BC) rejects values outside [-1, 3] for these 4 targets.
		if (((uses_channel0) && ((channel0 > 3) || (channel0 < -1))) || ((uses_channel1) && ((channel1 > 3) || (channel1 < -1))))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: invalid channel0/channel1\n");
			return false;
		}
	}

	const bool etc1s_alpha_indices_in_output = pHandle->m_transcoder.is_etc1s() && pHandle->m_transcoder.get_has_alpha() &&
		((tex_fmt == transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) || (tex_fmt == transcoder_texture_format::cTFPVRTC2_4_RGBA));

	// The transcoders' own check (basis_validate_output_buffer_size(), also checked here) computes rows * pitch in 64 bits (ebdb86f) and covers the
	// caller's row pitch on block formats, but some transcoders trust a small uncompressed row pitch/rows.
	if ((!output_buffer_size_ok(tex_fmt, output_blocks_buf_size_in_blocks_or_pixels, level_info.m_orig_width, level_info.m_orig_height,
		pHandle->m_transcoder.get_block_width(), pHandle->m_transcoder.get_block_height(), etc1s_alpha_indices_in_output,
		output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels)) ||
		(!basis_validate_output_buffer_size(tex_fmt, output_blocks_buf_size_in_blocks_or_pixels, level_info.m_orig_width, level_info.m_orig_height,
		output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels)))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: output buffer is too small\n");
		return false;
	}

	if (basis_transcoder_format_is_uncompressed(tex_fmt))
	{
		// No transcoder supports cropping below the original dimensions (a larger row pitch/rows is fine).
		if (((output_row_pitch_in_blocks_or_pixels) && (output_row_pitch_in_blocks_or_pixels < level_info.m_orig_width)) ||
			((output_rows_in_pixels) && (output_rows_in_pixels < level_info.m_orig_height)))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: output_row_pitch_in_blocks_or_pixels or output_rows_in_pixels is below the image's dimensions\n");
			return false;
		}
	}
	else if ((tex_fmt != transcoder_texture_format::cTFPVRTC1_4_RGB) && (tex_fmt != transcoder_texture_format::cTFPVRTC1_4_RGBA))
	{
		// Block formats (PVRTC1 ignores the row pitch): the row pitch can't be below the blocks per row (cropping isn't supported), and each block's
		// byte offset must fit in 32 bits (the transcoders compute it in 32 bits).
		const uint64_t num_blocks_x = ((uint64_t)level_info.m_orig_width + basis_get_block_width(tex_fmt) - 1) / basis_get_block_width(tex_fmt);
		const uint64_t num_blocks_y = ((uint64_t)level_info.m_orig_height + basis_get_block_height(tex_fmt) - 1) / basis_get_block_height(tex_fmt);
		const uint64_t row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;
		if ((row_pitch < num_blocks_x) || ((num_blocks_y * row_pitch) > 0xFFFFFFFFU) ||
			((num_blocks_y * row_pitch * basis_get_bytes_per_block_or_pixel(tex_fmt)) > 0xFFFFFFFFU))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: output_row_pitch_in_blocks_or_pixels is too small or too large\n");
			return false;
		}
	}

	ktx2_transcode_state_t* pTranscode_state = nullptr;

	if (state_handle)
	{
		pTranscode_state = reinterpret_cast<ktx2_transcode_state_t *>(wasm_ptr(state_handle));

		if (pTranscode_state->m_magic != KTX2_TRANSCODE_STATE_MAGIC)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_ktx2_transcode_image_level: invalid state handle\n");
			return false;
		}
	}

	bt_job_pool_call_scope pool_scope((decode_flags & BT_DECODE_FLAGS_ALLOW_JOB_POOL) != 0);

	return pHandle->m_transcoder.transcode_image_level(
		level_index, layer_index, face_index,
			wasm_ptr(output_block_mem_ofs), output_blocks_buf_size_in_blocks_or_pixels,
			tex_fmt,
			decode_flags, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels, channel0, channel1,
			pTranscode_state ? &pTranscode_state->m_state : nullptr);
}

// ---- .DDS files (basist::dds_transcoder)

static_assert((BT_DDS_FORMAT_INVALID == (int)dds_format::cInvalid) && (BT_DDS_FORMAT_BC1 == (int)dds_format::cBC1) && (BT_DDS_FORMAT_BC2 == (int)dds_format::cBC2) &&
	(BT_DDS_FORMAT_BC3 == (int)dds_format::cBC3) && (BT_DDS_FORMAT_BC4 == (int)dds_format::cBC4) && (BT_DDS_FORMAT_BC5 == (int)dds_format::cBC5) &&
	(BT_DDS_FORMAT_BC7 == (int)dds_format::cBC7) && (BT_DDS_FORMAT_R5G6B5 == (int)dds_format::cR5G6B5) && (BT_DDS_FORMAT_A1R5G5B5 == (int)dds_format::cA1R5G5B5) &&
	(BT_DDS_FORMAT_X1R5G5B5 == (int)dds_format::cX1R5G5B5) && (BT_DDS_FORMAT_A4R4G4B4 == (int)dds_format::cA4R4G4B4) && (BT_DDS_FORMAT_X4R4G4B4 == (int)dds_format::cX4R4G4B4) &&
	(BT_DDS_FORMAT_R8G8B8 == (int)dds_format::cR8G8B8) && (BT_DDS_FORMAT_B8G8R8 == (int)dds_format::cB8G8R8) && (BT_DDS_FORMAT_A8R8G8B8 == (int)dds_format::cA8R8G8B8) &&
	(BT_DDS_FORMAT_X8R8G8B8 == (int)dds_format::cX8R8G8B8) && (BT_DDS_FORMAT_A8B8G8R8 == (int)dds_format::cA8B8G8R8) && (BT_DDS_FORMAT_X8B8G8R8 == (int)dds_format::cX8B8G8R8) &&
	(BT_DDS_FORMAT_R8 == (int)dds_format::cR8) && (BT_DDS_FORMAT_R8G8 == (int)dds_format::cR8G8) && (BT_DDS_FORMAT_A8 == (int)dds_format::cA8) &&
	(BT_DDS_FORMAT_L8 == (int)dds_format::cL8) && (BT_DDS_FORMAT_A8L8 == (int)dds_format::cA8L8) && (BT_DDS_FORMAT_BC6H == (int)dds_format::cBC6H) &&
	(BT_DDS_FORMAT_TOTAL == (int)dds_format::cTotalDDSFormats), "BT_DDS_FORMAT_* mismatch");

const uint32_t DDS_HANDLE_MAGIC = 0xD0D5AB31; // distinct from KTX2_HANDLE_MAGIC and KTX2_TRANSCODE_STATE_MAGIC

struct dds_handle_t
{
	uint32_t m_magic = DDS_HANDLE_MAGIC;
	dds_transcoder m_transcoder;
};

// Returns the DDS handle, or nullptr for a null or invalid handle (a caller error: asserts in Debug builds if assert_on_error). pFunc names the API function.
static dds_handle_t* get_dds_handle(uint64_t handle, const char* pFunc, bool assert_on_error = true)
{
	(void)pFunc;

	if (!handle)
	{
		if (assert_on_error)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("%s: null handle\n", pFunc);
		}
		return nullptr;
	}

	dds_handle_t* pHandle = reinterpret_cast<dds_handle_t*>(wasm_ptr(handle));

	if (pHandle->m_magic != DDS_HANDLE_MAGIC)
	{
		if (assert_on_error)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("%s: invalid handle\n", pFunc);
		}
		return nullptr;
	}

	return pHandle;
}

// True if level/layer/face are in range for the handle's file (the layer count is max(layers, 1)). Doesn't assert: the callers do, so that a misuse makes
// exactly one caller-error record (dds_transcoder::get_image_level_info() would assert too).
static bool dds_indices_ok(const dds_transcoder& t, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	const uint32_t layers = t.get_layers() ? t.get_layers() : 1;
	return (level_index < t.get_levels()) && (layer_index < layers) && (face_index < t.get_faces());
}

// The level info for the bt_dds_get_level_*() queries, or false for a null/invalid handle or an out of range index (caller errors).
static bool get_dds_level_info(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, ktx2_image_level_info& level_info, const char* pFunc)
{
	(void)pFunc;

	dds_handle_t* pHandle = get_dds_handle(handle, pFunc);
	if (!pHandle)
		return false;

	if (!dds_indices_ok(pHandle->m_transcoder, level_index, layer_index, face_index))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: level_index, layer_index or face_index is out of range\n", pFunc);
		return false;
	}

	return pHandle->m_transcoder.get_image_level_info(level_info, level_index, layer_index, face_index);
}

BU_WASM_EXPORT("bt_dds_open")
uint64_t bt_dds_open(uint64_t data_mem_ofs, uint32_t data_len)
{
	// Bad file data isn't a caller error: never asserts (dds_transcoder::init() doesn't either).
	if (!data_mem_ofs || (data_len < 128))
		return 0;

	dds_handle_t* pHandle = new dds_handle_t();

	if (!pHandle->m_transcoder.init(wasm_ptr(data_mem_ofs), data_len))
	{
		delete pHandle;
		return 0;
	}

	return wasm_offset(pHandle);
}

BU_WASM_EXPORT("bt_dds_close")
void bt_dds_close(uint64_t handle)
{
	if (!handle)
		return;

	dds_handle_t* pHandle = reinterpret_cast<dds_handle_t*>(wasm_ptr(handle));

	if (pHandle->m_magic != DDS_HANDLE_MAGIC)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_close: invalid handle\n");
		return;
	}

	*static_cast<volatile uint32_t*>(&pHandle->m_magic) = 0; // as in bt_ktx2_close()
	delete pHandle;
}

BU_WASM_EXPORT("bt_dds_get_width")
uint32_t bt_dds_get_width(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_width");
	return pHandle ? pHandle->m_transcoder.get_width() : 0;
}

BU_WASM_EXPORT("bt_dds_get_height")
uint32_t bt_dds_get_height(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_height");
	return pHandle ? pHandle->m_transcoder.get_height() : 0;
}

BU_WASM_EXPORT("bt_dds_get_levels")
uint32_t bt_dds_get_levels(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_levels");
	return pHandle ? pHandle->m_transcoder.get_levels() : 0;
}

BU_WASM_EXPORT("bt_dds_get_layers")
uint32_t bt_dds_get_layers(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_layers");
	return pHandle ? pHandle->m_transcoder.get_layers() : 0;
}

BU_WASM_EXPORT("bt_dds_get_faces")
uint32_t bt_dds_get_faces(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_faces");
	return pHandle ? pHandle->m_transcoder.get_faces() : 0;
}

BU_WASM_EXPORT("bt_dds_get_format")
uint32_t bt_dds_get_format(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_format");
	return pHandle ? (uint32_t)pHandle->m_transcoder.get_format() : 0;
}

BU_WASM_EXPORT("bt_dds_get_dds_format")
uint32_t bt_dds_get_dds_format(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_get_dds_format");
	return pHandle ? (uint32_t)pHandle->m_transcoder.get_dds_format() : BT_DDS_FORMAT_INVALID;
}

BU_WASM_EXPORT("bt_dds_has_alpha")
wasm_bool_t bt_dds_has_alpha(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_has_alpha");
	return pHandle ? (pHandle->m_transcoder.get_has_alpha() != 0) : false;
}

BU_WASM_EXPORT("bt_dds_is_srgb")
wasm_bool_t bt_dds_is_srgb(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_is_srgb");
	return pHandle ? pHandle->m_transcoder.is_srgb() : false;
}

BU_WASM_EXPORT("bt_dds_is_hdr")
wasm_bool_t bt_dds_is_hdr(uint64_t handle)
{
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_is_hdr");
	return pHandle ? pHandle->m_transcoder.is_hdr() : false;
}

BU_WASM_EXPORT("bt_dds_is_transcode_format_supported")
wasm_bool_t bt_dds_is_transcode_format_supported(uint64_t handle, uint32_t transcoder_texture_format_u32)
{
	// A quiet query: never asserts.
	dds_handle_t* pHandle = get_dds_handle(handle, "bt_dds_is_transcode_format_supported", false);
	if ((!pHandle) || (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats))
		return false;

	return pHandle->m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(transcoder_texture_format_u32));
}

BU_WASM_EXPORT("bt_dds_get_level_orig_width")
uint32_t bt_dds_get_level_orig_width(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_dds_level_info(handle, level_index, layer_index, face_index, level_info, "bt_dds_get_level_orig_width"))
		return 0;

	return level_info.m_orig_width;
}

BU_WASM_EXPORT("bt_dds_get_level_orig_height")
uint32_t bt_dds_get_level_orig_height(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index)
{
	ktx2_image_level_info level_info;
	if (!get_dds_level_info(handle, level_index, layer_index, face_index, level_info, "bt_dds_get_level_orig_height"))
		return 0;

	return level_info.m_orig_height;
}

// The tight transcoded size in bytes, or 0 on a caller error (one caller-error record, in the function named pFunc or its helpers) or a size that doesn't fit in 32 bits.
static uint32_t dds_level_transcoded_size_in_bytes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32,
	const char* pFunc)
{
	(void)pFunc;

	ktx2_image_level_info level_info;
	if (!get_dds_level_info(handle, level_index, layer_index, face_index, level_info, pFunc))
		return 0;

	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("%s: invalid transcoder_texture_format\n", pFunc);
		return 0;
	}

	// A valid format and nonzero dimensions: no caller error left there.
	return bt_basis_compute_transcoded_image_size_in_bytes(transcoder_texture_format_u32, level_info.m_orig_width, level_info.m_orig_height);
}

BU_WASM_EXPORT("bt_dds_get_level_transcoded_size_in_bytes")
uint32_t bt_dds_get_level_transcoded_size_in_bytes(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32)
{
	return dds_level_transcoded_size_in_bytes(handle, level_index, layer_index, face_index, transcoder_texture_format_u32, "bt_dds_get_level_transcoded_size_in_bytes");
}

BU_WASM_EXPORT("bt_dds_get_level_transcoded_size_in_blocks_or_pixels")
uint32_t bt_dds_get_level_transcoded_size_in_blocks_or_pixels(uint64_t handle, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t transcoder_texture_format_u32)
{
	const uint32_t size_in_bytes = dds_level_transcoded_size_in_bytes(handle, level_index, layer_index, face_index, transcoder_texture_format_u32,
		"bt_dds_get_level_transcoded_size_in_blocks_or_pixels");
	if (!size_in_bytes)
		return 0;

	// Exact: the byte size is a whole number of blocks (or pixels) of this format.
	return size_in_bytes / basis_get_bytes_per_block_or_pixel(static_cast<transcoder_texture_format>(transcoder_texture_format_u32));
}

BU_WASM_EXPORT("bt_dds_transcode_image_level")
wasm_bool_t bt_dds_transcode_image_level(
	uint64_t dds_handle,
	uint32_t level_index, uint32_t layer_index, uint32_t face_index,
	uint64_t output_block_mem_ofs, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
	uint32_t transcoder_texture_format_u32,
	uint32_t decode_flags,
	uint32_t output_row_pitch_in_blocks_or_pixels,
	uint32_t output_rows_in_pixels,
	int channel0, int channel1)
{
	// Policy (as bt_ktx2_transcode_image_level()): every caller error dds_transcoder::transcode_image_level() checks is checked here first, in a fixed
	// order, so each misuse makes exactly one caller-error record (Debug builds), with a message naming this API's parameters.
	if ((!dds_handle) || (!output_block_mem_ofs))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: null handle or output pointer\n");
		return false;
	}

	dds_handle_t* pHandle = reinterpret_cast<dds_handle_t*>(wasm_ptr(dds_handle));
	if (pHandle->m_magic != DDS_HANDLE_MAGIC)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: invalid handle\n");
		return false;
	}

	dds_transcoder& t = pHandle->m_transcoder;

	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: invalid transcoder_texture_format\n");
		return false;
	}
	transcoder_texture_format tex_fmt = static_cast<transcoder_texture_format>(transcoder_texture_format_u32);
	if (tex_fmt == transcoder_texture_format::cTFBC7_ALT)
		tex_fmt = transcoder_texture_format::cTFBC7_RGBA;

	const bool is_pvrtc1 = (tex_fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (tex_fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA);

	// PVRTC1 at non-power of 2 dimensions (of level 0, as dds_transcoder::is_transcode_format_supported() checks) is a quiet false, before the support check
	// (which would otherwise reject it as a caller error). LDR sources only: PVRTC1 is never a target of an HDR source.
	if ((is_pvrtc1) && (!t.is_hdr()) && ((!is_pow2(t.get_width())) || (!is_pow2(t.get_height()))))
	{
		BASISU_PVRTC1_NPOT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: PVRTC1 requires power of 2 dimensions\n");
		return false;
	}

	// A target that's unsupported for this file, or compiled out: check bt_dds_is_transcode_format_supported() first.
	if (!t.is_transcode_format_supported(tex_fmt))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: transcoder_texture_format isn't supported for this file (or is compiled out)\n");
		return false;
	}

	if (!dds_indices_ok(t, level_index, layer_index, face_index))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: level_index, layer_index or face_index is out of range\n");
		return false;
	}

	ktx2_image_level_info level_info;
	if (!t.get_image_level_info(level_info, level_index, layer_index, face_index))
		return false; // can't fail: the handle is open and the indices are in range

	// BC4, BC5, EAC R11 and EAC RG11 read channel0 (and RG: channel1): 0-3, or -1 = auto (the default).
	const bool uses_channel0 = (tex_fmt == transcoder_texture_format::cTFBC4_R) || (tex_fmt == transcoder_texture_format::cTFBC5_RG) ||
		(tex_fmt == transcoder_texture_format::cTFETC2_EAC_R11) || (tex_fmt == transcoder_texture_format::cTFETC2_EAC_RG11);
	const bool uses_channel1 = (tex_fmt == transcoder_texture_format::cTFBC5_RG) || (tex_fmt == transcoder_texture_format::cTFETC2_EAC_RG11);
	if (((uses_channel0) && ((channel0 > 3) || (channel0 < -1))) || ((uses_channel1) && ((channel1 > 3) || (channel1 < -1))))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: invalid channel0/channel1\n");
		return false;
	}

	// The output layout (64-bit math: all inputs are 32-bit). DDS block targets are all 4x4: the block grid comes from the level's original dimensions,
	// not from get_image_level_info()'s block counts (those are in the STORED format's units: 1x1 pixels for an uncompressed source).
	const uint64_t bytes_per_unit = basis_get_bytes_per_block_or_pixel(tex_fmt);
	uint64_t needed_units = 0;
	if (basis_transcoder_format_is_uncompressed(tex_fmt))
	{
		// Pitch/rows smaller than the image clip the output (dds_transcoder's contract; bt_ktx2_transcode_image_level() rejects that). A passthrough copy
		// needs the full pitch * rows.
		const uint64_t row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : level_info.m_orig_width;
		const uint64_t rows = output_rows_in_pixels ? output_rows_in_pixels : level_info.m_orig_height;
		if ((row_pitch > 0x7FFFFFFFU) || (rows > 0x7FFFFFFFU))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: output_row_pitch_in_blocks_or_pixels or output_rows_in_pixels is too large\n");
			return false;
		}
		needed_units = row_pitch * rows;
	}
	else
	{
		const uint64_t num_blocks_x = ((uint64_t)level_info.m_orig_width + 3) / 4, num_blocks_y = ((uint64_t)level_info.m_orig_height + 3) / 4;
		const uint64_t row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;
		// PVRTC1 writes its blocks contiguously (swizzled): only a tight row pitch. The other block targets: the pitch may grow, but can't shrink.
		if ((is_pvrtc1) ? (row_pitch != num_blocks_x) : (row_pitch < num_blocks_x))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: output_row_pitch_in_blocks_or_pixels is too small (PVRTC1: must be 0 or the blocks per row)\n");
			return false;
		}
		needed_units = row_pitch * num_blocks_y;
	}

	if ((needed_units > output_blocks_buf_size_in_blocks_or_pixels) || ((needed_units * bytes_per_unit) > 0xFFFFFFFFU))
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_dds_transcode_image_level: output buffer is too small (or its size in bytes doesn't fit in 32 bits)\n");
		return false;
	}

	bt_job_pool_call_scope pool_scope((decode_flags & BT_DECODE_FLAGS_ALLOW_JOB_POOL) != 0);

	return t.transcode_image_level(level_index, layer_index, face_index,
		wasm_ptr(output_block_mem_ofs), output_blocks_buf_size_in_blocks_or_pixels,
		tex_fmt, decode_flags, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels, channel0, channel1);
}

// ---- Real-time raster encoding (basist::basisu_rt_encode_image())

BU_WASM_EXPORT("bt_rt_encode_is_format_supported")
wasm_bool_t bt_rt_encode_is_format_supported(uint32_t transcoder_texture_format_u32)
{
	if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		return false;
	return basisu_rt_encode_is_format_supported(static_cast<transcoder_texture_format>(transcoder_texture_format_u32));
}

static const uint32_t s_rt_encode_flags_all = BT_RT_ENCODE_FLAGS_HIGH_QUALITY | BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER | BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL | BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY |
	BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA;

#if BASISD_SUPPORT_XUASTC
static_assert((BT_RT_ENCODE_BC7F_DEFAULT_FASTEST == bc7f::cPackBC7FlagDefaultFastest) && (BT_RT_ENCODE_BC7F_DEFAULT_FASTER == bc7f::cPackBC7FlagDefaultFaster) &&
	(BT_RT_ENCODE_BC7F_DEFAULT_FAST == bc7f::cPackBC7FlagDefaultFast) && (BT_RT_ENCODE_BC7F_DEFAULT == bc7f::cPackBC7FlagDefault) &&
	(BT_RT_ENCODE_BC7F_DEFAULT_PARTIALLY_ANALYTICAL == bc7f::cPackBC7FlagDefaultPartiallyAnalytical), "BT_RT_ENCODE_BC7F_* must match bc7f::cPackBC7FlagDefault*");

// basisu_rt_encode_image()'s bc7f flags rules (basisu_rt_encode.inl, rt_enc::bc7f_flags_valid(); KEEP IN SYNC), checked here so the message names this API's
// parameter: only the bits through cPackBC7FlagExactOpaqueAlpha, cPackBC7FlagUse3SubsetsRGB needs cPackBC7FlagUse2SubsetsRGB,
// cPackBC7FlagNonAnalyticalRGB(A) needs cPackBC7FlagPartiallyAnalyticalRGB(A).
static bool rt_encode_capi_bc7f_flags_valid(uint32_t flags)
{
	if (flags & ~(uint32_t)((bc7f::cPackBC7FlagExactOpaqueAlpha << 1) - 1))
		return false;
	if ((flags & bc7f::cPackBC7FlagUse3SubsetsRGB) && (!(flags & bc7f::cPackBC7FlagUse2SubsetsRGB)))
		return false;
	if ((flags & bc7f::cPackBC7FlagNonAnalyticalRGB) && (!(flags & bc7f::cPackBC7FlagPartiallyAnalyticalRGB)))
		return false;
	if ((flags & bc7f::cPackBC7FlagNonAnalyticalRGBA) && (!(flags & bc7f::cPackBC7FlagPartiallyAnalyticalRGBA)))
		return false;
	return true;
}
#endif

// A wasm32 offset of 2^32 or more doesn't fit a pointer (wasm_ptr() would truncate it).
static inline bool rt_encode_capi_ofs_ok(uint64_t ofs)
{
	return (ofs != 0) && (ofs <= (uint64_t)UINTPTR_MAX);
}

// The C API's own arguments -> rt_encode_params. Returns the problem (for the caller's message), or nullptr.
static const char* rt_encode_capi_params(uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags, rt_encode_params& p)
{
	if (rt_flags & ~s_rt_encode_flags_all)
		return "rt_flags has an unknown bit (see BT_RT_ENCODE_FLAGS_*)";
	for (uint32_t i = 0; i < 4; i++)
	{
		const uint32_t b = (swizzle >> (i * 8)) & 0xFF;
		if ((b > 3) && (b != basist::cRTSwizzleDefault))
			return "a swizzle byte is > 3 and not 0xFF (see BT_RT_ENCODE_SWIZZLE_DEFAULT / BT_RT_ENCODE_SWIZZLE_IDENTITY)";
	}
#if BASISD_SUPPORT_XUASTC
	if ((bc7f_flags) && (!rt_encode_capi_bc7f_flags_valid(bc7f_flags)))
		return "bc7f_flags is invalid (see BT_RT_ENCODE_BC7F_*)";
	if ((astc_bc7f_flags) && (!rt_encode_capi_bc7f_flags_valid(astc_bc7f_flags)))
		return "astc_bc7f_flags is invalid (see BT_RT_ENCODE_BC7F_*)";
#endif

	p.clear();
	p.set_high_quality((rt_flags & BT_RT_ENCODE_FLAGS_HIGH_QUALITY) != 0);
	p.m_full_etc2 = (rt_flags & BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER) == 0;
	p.m_allow_job_pool = (rt_flags & BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL) != 0;
	p.m_bc7_exact_opaque_alpha = (rt_flags & BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA) != 0;
	if (rt_flags & BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY)
		p.m_bc1_flags = cEncodeBC1HigherQuality;
	for (uint32_t i = 0; i < 4; i++)
		p.m_swizzle[i] = (uint8_t)((swizzle >> (i * 8)) & 0xFF);
	if (bc7f_flags)
		p.m_bc7f_flags = bc7f_flags;
	if (astc_bc7f_flags)
		p.m_astc_bc7f_flags = astc_bc7f_flags;
	return nullptr;
}

BU_WASM_EXPORT("bt_rt_encode_image")
wasm_bool_t bt_rt_encode_image(
	uint64_t src_mem_ofs, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
	uint64_t dst_mem_ofs, uint32_t dst_buf_size_in_blocks,
	uint32_t transcoder_texture_format_u32,
	uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags,
	uint32_t dst_row_pitch_in_blocks)
{
	// Policy (same as the C++ API): this API's own arguments are checked here, so the message names them; basisu_rt_encode_image() checks the rest.
	rt_encode_params p;
	const char* pErr = nullptr;
	if ((!rt_encode_capi_ofs_ok(src_mem_ofs)) || (!rt_encode_capi_ofs_ok(dst_mem_ofs)))
		pErr = "src_mem_ofs or dst_mem_ofs is 0 or doesn't fit a pointer";
	else if (transcoder_texture_format_u32 >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
		pErr = "invalid transcoder_texture_format";
	else if (!basisu_rt_encode_is_format_supported(static_cast<transcoder_texture_format>(transcoder_texture_format_u32)))
		pErr = "transcoder_texture_format isn't supported (see bt_rt_encode_is_format_supported())";
	else
		pErr = rt_encode_capi_params(rt_flags, swizzle, bc7f_flags, astc_bc7f_flags, p);

	if (pErr)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_rt_encode_image: %s\n", pErr);
		return false;
	}

	bt_job_pool_call_scope pool_scope(p.m_allow_job_pool);

	return basisu_rt_encode_image(wasm_ptr(src_mem_ofs), width, height, num_comps, src_row_pitch_in_bytes, wasm_ptr(dst_mem_ofs), dst_buf_size_in_blocks,
		static_cast<transcoder_texture_format>(transcoder_texture_format_u32), p, dst_row_pitch_in_blocks);
}

BU_WASM_EXPORT("bt_rt_encode_image_etc1_rgb_a")
wasm_bool_t bt_rt_encode_image_etc1_rgb_a(
	uint64_t src_mem_ofs, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
	uint64_t dst_rgb_mem_ofs, uint32_t dst_rgb_buf_size_in_blocks,
	uint64_t dst_alpha_mem_ofs, uint32_t dst_alpha_buf_size_in_blocks,
	uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags,
	uint32_t dst_row_pitch_in_blocks)
{
	rt_encode_params p;
	const char* pErr = nullptr;
	if ((!rt_encode_capi_ofs_ok(src_mem_ofs)) || (!rt_encode_capi_ofs_ok(dst_rgb_mem_ofs)) || (!rt_encode_capi_ofs_ok(dst_alpha_mem_ofs)))
		pErr = "src_mem_ofs, dst_rgb_mem_ofs or dst_alpha_mem_ofs is 0 or doesn't fit a pointer";
	else if (!basisu_rt_encode_is_format_supported(transcoder_texture_format::cTFETC1_RGB))
		pErr = "ETC1 isn't supported (see bt_rt_encode_is_format_supported())";
	else
		pErr = rt_encode_capi_params(rt_flags, swizzle, bc7f_flags, astc_bc7f_flags, p);

	if (pErr)
	{
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("bt_rt_encode_image_etc1_rgb_a: %s\n", pErr);
		return false;
	}

	bt_job_pool_call_scope pool_scope(p.m_allow_job_pool);

	return basisu_rt_encode_image_etc1_rgb_a(wasm_ptr(src_mem_ofs), width, height, num_comps, src_row_pitch_in_bytes,
		wasm_ptr(dst_rgb_mem_ofs), dst_rgb_buf_size_in_blocks, wasm_ptr(dst_alpha_mem_ofs), dst_alpha_buf_size_in_blocks, p, dst_row_pitch_in_blocks);
}
