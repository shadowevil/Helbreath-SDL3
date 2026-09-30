#pragma once

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace hb::client
{

	// A small fixed pool of background threads running queued jobs in submission order. Jobs must not touch
	// the renderer; results go back to the game thread through the job's own synchronisation. Destruction
	// drops unstarted jobs and joins after the running ones finish.
	class worker_pool
	{
	public:
		explicit worker_pool(std::size_t worker_count);
		~worker_pool();

		worker_pool(const worker_pool&) = delete;
		worker_pool& operator=(const worker_pool&) = delete;

		void submit(std::function<void()> job);

		// Half the hardware threads, clamped to [min_workers, max_workers]: decoding scales to about 8 and the
		// game thread keeps a core.
		[[nodiscard]] static std::size_t default_worker_count();

	private:
		static constexpr std::size_t min_workers = 2;
		static constexpr std::size_t max_workers = 8;
		static constexpr std::size_t hardware_share_divisor = 2;

		void run(const std::stop_token& stop);

		std::mutex m_mutex;
		std::condition_variable_any m_job_ready;
		std::deque<std::function<void()>> m_jobs; // guarded by m_mutex
		std::vector<std::jthread> m_workers;      // last, so they are joined before the queue goes away
	};

} // namespace hb::client
