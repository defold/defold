// basisu_job_pool.h: basisu's thread pool (job_pool) and its basist::transcoder_job_pool adapter, as a header-only library.
// Be sure to define BASISU_JOB_POOL_IMPLEMENTATION somewhere to get the implementation, otherwise you only get the header.
//
// Used by: the encoder library (basisu_enc.cpp compiles the implementation), and the WebGL/Emscripten wrappers
// (webgl/transcoder/basis_wrappers.cpp compiles it in the transcoder-only threaded modules). The transcoder library itself does NOT use or
// include this file. It's not part of the transcoder's public API: native transcoder users supply their own basist::transcoder_job_pool.
// Why: the transcoder-only WebGL modules need a thread pool, but must not link the (large) encoder library; rather than duplicate tricky,
// well-tested threading code, the encoder's job_pool was moved here unchanged so both share one copy. It's in transcoder/ (not encoder/) so code
// built without the encoder can include it.
// Define BASISU_JOB_POOL_IMPLEMENTATION in exactly one .cpp before including it. That .cpp must also link a basisu::error_printf() (the encoder
// library defines it in basisu_enc.cpp; code built without the encoder must define its own).
#ifndef BASISU_JOB_POOL_HEADER
#define BASISU_JOB_POOL_HEADER

#include "basisu.h"
#include "basisu_transcoder.h" // basist::transcoder_job_pool, basisu_transcoder_set_job_pool()

#include <assert.h>
#include <stdint.h>
#include <vector>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <atomic>
#include <chrono>

namespace basisu
{
	// Defined by the encoder library (basisu_enc.cpp, also declared in basisu_enc.h); see the top of this file.
	void error_printf(const char *pFmt, ...) BASISU_PRINTF_FORMAT(1, 2);

	// Very simple job pool with no dependencies.
	// WARNING (callers): after add_job(), ALWAYS call wait_for_all() before returning, on every path including failures. Never return (or
	// break out of the function) between add_job() and wait_for_all(): queued jobs typically capture references to the caller's locals, and
	// job pools can outlive the call (the command line tool's and the WASM wrappers' persistent global pool), so a leftover job would run later
	// against freed stack memory (use-after-free). Check failure flags AFTER wait_for_all().
	class job_pool
	{
		BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(job_pool);

	public:
		// num_threads is the TOTAL number of job pool threads, including the calling thread! So 2=1 new thread, 3=2 new threads, etc.
		job_pool(uint32_t num_threads);
		~job_pool();
				
		void add_job(const std::function<void()>& job);
		void add_job(std::function<void()>&& job);

		void wait_for_all();

		size_t get_total_threads() const { return 1 + m_threads.size(); }
		
	private:
		std::vector<std::thread> m_threads;
		std::vector<std::function<void()> > m_queue;
		
		std::mutex m_mutex;
		std::condition_variable m_has_work;
		std::condition_variable m_no_more_jobs;
		
		uint32_t m_num_active_jobs;
		
		std::atomic<bool> m_kill_flag;

		std::atomic<int> m_num_active_workers;

		void job_thread(uint32_t index);
	};

	// INTERNAL USE ONLY (basisu's own tool, examples and WebGL wrappers). Applications should NOT use this: implement your own basist::transcoder_job_pool
	// over your engine's job system, following the contract in basisu_transcoder.h (per-group waits, concurrent transcodes, etc.).
	// A transcoder job pool (basist::transcoder_job_pool) for opt-in multithreaded transcoding: a thin adapter over job_pool, which has no groups.
	// begin_group() returns a dummy handle, and wait_group() waits for ALL the job_pool's jobs (an allowed over-wait). So only one opt-in transcode
	// at a time may use a given job_pool through this adapter, and never from inside one of that job_pool's jobs.
	// WARNING: concurrent opt-in transcodes (from different threads) sharing one job_pool through this adapter are NOT supported (job_pool's wait could
	// return while one of the other transcode's tasks is still running). Misuse is detected: it asserts in Debug, always prints a MISUSE warning to stderr, and runs the
	// overlapping transcode's tasks inline (single threaded) so the output is still correct. Serialize them, or give each thread its own job_pool + adapter.
	class transcoder_job_pool_adapter : public basist::transcoder_job_pool
	{
		BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(transcoder_job_pool_adapter);

	public:
		explicit transcoder_job_pool_adapter(job_pool& jpool) : m_jpool(jpool), m_active_groups(0) { }

		virtual uint32_t get_total_threads() const override { return (uint32_t)m_jpool.get_total_threads(); }

		virtual job_group_handle begin_group() override
		{
			// Only one group at a time may use the job_pool. An overlapping (concurrent) group is misuse: run its tasks inline instead.
			if (m_active_groups.fetch_add(1) != 0)
			{
				BASIST_ASSERT(!"transcoder_job_pool_adapter: concurrent opt-in transcodes on one job_pool are not supported");
				// Always printed (not just a devel message): this is API misuse the caller must fix.
				error_printf("basisu::transcoder_job_pool_adapter: MISUSE: concurrent opt-in transcodes on one job_pool are not supported (serialize them, or use one job_pool per thread). Running this transcode single threaded.\n");
				return &m_inline_group_tag;
			}
			return this;
		}

		// noexcept: add_job() allocates (std::function + queue), so out of memory terminates here instead of unwinding past the transcoder's
		// wait_group() or through libjxl's C callbacks (the transcoder_job_pool contract: queue_task() never throws).
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) noexcept override
		{
			BASIST_ASSERT((h == this) || (h == &m_inline_group_tag)); // the handle begin_group() returned
			if (h == &m_inline_group_tag)
			{
				(*pTask)(pData, task_index); // overlapping group: run inline (allowed by the transcoder_job_pool contract)
				return;
			}
			m_jpool.add_job([pTask, pData, task_index] { (*pTask)(pData, task_index); });
		}

		virtual void wait_group(job_group_handle h) override
		{
			BASIST_ASSERT((h == this) || (h == &m_inline_group_tag)); // the handle begin_group() returned
			if (h != &m_inline_group_tag)
				m_jpool.wait_for_all();
			m_active_groups.fetch_sub(1);
		}

	private:
		job_pool& m_jpool;
		std::atomic<uint32_t> m_active_groups; // groups between begin_group() and wait_group()
		uint8_t m_inline_group_tag; // its address is the handle of an overlapping (inline) group
	};

	// RAII: sets the global transcoder job pool (basist::basisu_transcoder_set_job_pool()) for its scope and always clears it (nullptr) on exit. Scopes never nest.
	// Like the setter it's NOT thread safe: see basist::basisu_transcoder_set_job_pool().
	class transcoder_job_pool_scope
	{
		BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(transcoder_job_pool_scope);

	public:
		explicit transcoder_job_pool_scope(basist::transcoder_job_pool* pPool)
		{
			BASIST_ASSERT(basist::basisu_transcoder_get_job_pool() == nullptr);
			basist::basisu_transcoder_set_job_pool(pPool);
		}

		~transcoder_job_pool_scope()
		{
			basist::basisu_transcoder_set_job_pool(nullptr);
		}
	};

} // namespace basisu

#endif // BASISU_JOB_POOL_HEADER

//------------------------------------------------------------------

#ifdef BASISU_JOB_POOL_IMPLEMENTATION

namespace basisu
{
	job_pool::job_pool(uint32_t num_threads) : 
		m_num_active_jobs(0)
	{
		m_kill_flag.store(false);
		m_num_active_workers.store(0);

		BASIST_ASSERT(num_threads >= 1U);

#if (defined(__wasi__) && !BASISU_WASI_THREADS) || (defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__))
		// Single-threaded WASI/Emscripten builds cannot spawn std::thread (aborts in -fno-exceptions).
		if (num_threads > 1)
		{
			error_printf("job_pool::job_pool: %u threads requested in a single-threaded build; clamping to 1\n", num_threads);
			num_threads = 1;
		}
#endif

		debug_printf("job_pool::job_pool: %u total threads\n", num_threads);

		if (num_threads > 1)
		{
			m_threads.resize(num_threads - 1);

			for (int i = 0; i < ((int)num_threads - 1); i++)
			   m_threads[i] = std::thread([this, i] { job_thread(i); });
		}
	}

	job_pool::~job_pool()
	{
		debug_printf("job_pool::~job_pool\n");
		
		// Notify all workers that they need to die right now.
		{
			std::lock_guard<std::mutex> lk(m_mutex);
			m_kill_flag.store(true);
		}
		
		m_has_work.notify_all();

#ifdef __EMSCRIPTEN__
		// Without this wait the join()'s aren't reliable, and I have no idea why. WASM threading in the browser is sometimes mysterious.
		const uint32_t max_iterations = 90;

		uint32_t iteration_index = 0;
		for ( ; ; )
		{
			if (m_num_active_workers.load() <= 0)
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(50));

			if (++iteration_index > max_iterations)
			{
				debug_printf("job_pool::~job_pool: wait timed out!\n");
				break;
			}
		}
		
		// At this point all worker threads should be exiting or exited.
		// We could call detach(), but this seems to just call join() anyway.
#endif

		// Wait for all worker threads to exit.
		for (uint32_t i = 0; i < m_threads.size(); i++)
			m_threads[i].join();

		debug_printf("job_pool::~job_pool: joined OK\n");
	}
				
	void job_pool::add_job(const std::function<void()>& job)
	{
		std::unique_lock<std::mutex> lock(m_mutex);

		m_queue.emplace_back(job);

		const size_t queue_size = m_queue.size();

		lock.unlock();

		if (queue_size > 1)
			m_has_work.notify_one();
	}

	void job_pool::add_job(std::function<void()>&& job)
	{
		std::unique_lock<std::mutex> lock(m_mutex);

		m_queue.emplace_back(std::move(job));
						
		const size_t queue_size = m_queue.size();

		lock.unlock();

		if (queue_size > 1)
		{
			m_has_work.notify_one();
		}
	}

	void job_pool::wait_for_all()
	{
		std::unique_lock<std::mutex> lock(m_mutex);

		// Drain the job queue on the calling thread.
		while (!m_queue.empty())
		{
			std::function<void()> job(m_queue.back());
			m_queue.pop_back();

			lock.unlock();

			job();

			lock.lock();
		}

		// The queue is empty, now wait for all active jobs to finish up.
#ifndef __EMSCRIPTEN__
		m_no_more_jobs.wait(lock, [this]{ return !m_num_active_jobs; } );
#else
		// Avoid infinite blocking
		for (; ; )
		{
			if (m_no_more_jobs.wait_for(lock, std::chrono::milliseconds(50), [this] { return !m_num_active_jobs; }))
			{
				break;
			}
		}
#endif
	}

	void job_pool::job_thread(uint32_t index)
	{
		BASISU_NOTE_UNUSED(index);
		//debug_printf("job_pool::job_thread: starting %u\n", index);

		m_num_active_workers.fetch_add(1);
		
		while (!m_kill_flag)
		{
			std::unique_lock<std::mutex> lock(m_mutex);

			// Wait for any jobs to be issued.
#if 0
			m_has_work.wait(lock, [this] { return m_kill_flag || m_queue.size(); } );
#else
			// For more safety vs. buggy RTL's. Worse case we stall for a second vs. locking up forever if something goes wrong.
			m_has_work.wait_for(lock, std::chrono::milliseconds(1000), [this] {
				return m_kill_flag || !m_queue.empty();
				});
#endif

			// Check to see if we're supposed to exit.
			if (m_kill_flag)
				break;

			if (m_queue.empty())
				continue;

			// Get the job and execute it.
			std::function<void()> job(m_queue.back());
			m_queue.pop_back();

			++m_num_active_jobs;

			lock.unlock();

			job();

			lock.lock();

			--m_num_active_jobs;

			// Now check if there are no more jobs remaining. 
			const bool all_done = m_queue.empty() && !m_num_active_jobs;
			
			lock.unlock();

			if (all_done)
				m_no_more_jobs.notify_all();
		}

		m_num_active_workers.fetch_add(-1);

		//debug_printf("job_pool::job_thread: exiting\n");
	}

} // namespace basisu

#endif //BASISU_JOB_POOL_IMPLEMENTATION
