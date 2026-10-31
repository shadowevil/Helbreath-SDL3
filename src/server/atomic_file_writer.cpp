#include "atomic_file_writer.h"

#include "shared/util/config.h"
#include "shared/util/log.h"

#include <exception>
#include <system_error>
#include <utility>

namespace hb::server
{

	atomic_file_writer::atomic_file_writer(std::string label)
		: m_label(std::move(label)), m_thread([this](std::stop_token stop) { writer_loop(stop); })
	{
	}

	atomic_file_writer::~atomic_file_writer()
	{
		m_thread.request_stop();
		m_wake.notify_all();
		if (m_thread.joinable())
		{
			m_thread.join();
		}
	}

	void atomic_file_writer::write(std::filesystem::path file, std::string content)
	{
		post([this, file = std::move(file), content = std::move(content)]
		     { static_cast<void>(replace_now(file, content)); });
	}

	void atomic_file_writer::remove(std::filesystem::path file)
	{
		post([this, file = std::move(file)] { static_cast<void>(remove_now(file)); });
	}

	void atomic_file_writer::post(std::function<void()> job)
	{
		{
			const std::scoped_lock lock(m_mutex);
			m_queue.push_back(std::move(job));
		}
		m_wake.notify_all();
	}

	void atomic_file_writer::drain()
	{
		std::unique_lock lock(m_mutex);
		m_idle.wait(lock, [this] { return m_queue.empty() && !m_running; });
	}

	bool atomic_file_writer::replace_now(const std::filesystem::path& file, std::string_view content) const
	{
		std::string error;
		if (!hb::shared::config::write_text_atomic(file, content, error))
		{
			log::error("{}: could not write {} ({}) - the last good file stays", m_label, file.string(), error);
			return false;
		}
		return true;
	}

	bool atomic_file_writer::remove_now(const std::filesystem::path& file) const
	{
		std::error_code code;
		std::filesystem::remove(file, code);
		if (code)
		{
			log::warning("{}: could not delete {} ({})", m_label, file.string(), code.message());
			return false;
		}
		return true;
	}

	void atomic_file_writer::writer_loop(std::stop_token stop)
	{
		while (true)
		{
			std::vector<std::function<void()>> batch;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, stop, [this] { return !m_queue.empty(); });
				if (m_queue.empty())
				{
					return; // stopped, and nothing left to land
				}
				batch.swap(m_queue);
				m_running = true;
			}
			for (const std::function<void()>& job : batch)
			{
				try
				{
					job();
				}
				catch (const std::exception& error)
				{
					// A file job never takes the thread down: the rest of the queue still lands.
					log::error("{}: a file job failed ({}) - the jobs after it still run", m_label, error.what());
				}
			}
			{
				const std::scoped_lock lock(m_mutex);
				m_running = false;
			}
			m_idle.notify_all();
		}
	}

} // namespace hb::server
