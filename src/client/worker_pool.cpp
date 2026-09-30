#include "worker_pool.h"

#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace hb::client
{
	worker_pool::worker_pool(std::size_t worker_count)
	{
		m_workers.reserve(worker_count);
		for (std::size_t i = 0; i < worker_count; ++i)
		{
			m_workers.emplace_back([this](const std::stop_token& stop) { run(stop); });
		}
	}

	worker_pool::~worker_pool()
	{
		for (std::jthread& worker : m_workers)
		{
			worker.request_stop();
		}
		m_workers.clear(); // joins; each stop request wakes its thread out of the wait
	}

	std::size_t worker_pool::default_worker_count()
	{
		const std::size_t hardware = std::thread::hardware_concurrency();
		return std::clamp(hardware / hardware_share_divisor, min_workers, max_workers);
	}

	void worker_pool::submit(std::function<void()> job)
	{
		{
			const std::scoped_lock lock(m_mutex);
			m_jobs.push_back(std::move(job));
		}
		m_job_ready.notify_one();
	}

	void worker_pool::run(const std::stop_token& stop)
	{
		while (true)
		{
			std::function<void()> job;
			{
				std::unique_lock lock(m_mutex);
				const bool has_job = m_job_ready.wait(lock, stop, [this]() { return !m_jobs.empty(); });
				if (!has_job || stop.stop_requested())
				{
					return; // stopping: unstarted jobs are dropped
				}
				job = std::move(m_jobs.front());
				m_jobs.pop_front();
			}
			try
			{
				job();
			}
			catch (const std::exception& error)
			{
				// a job reports its own failures; this only keeps an escaped one from killing the thread
				hb::log::error("worker job failed: {}", error.what());
			}
		}
	}

} // namespace hb::client
