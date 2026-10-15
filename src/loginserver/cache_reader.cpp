#include "cache_reader.h"

#include "schema/schema.h"
#include "shared/util/log.h"

#include <exception>
#include <utility>

namespace hb::server::login
{

	cache_reader::cache_reader(const hb::shared::db::database_config& config) : m_config(config)
	{
	}

	cache_reader::~cache_reader()
	{
		stop();
	}

	bool cache_reader::start()
	{
		m_thread = std::thread([this] { thread_main(); });
		std::unique_lock lock(m_mutex);
		m_wake.wait(lock, [this] { return m_open_done; });
		if (m_open_ok)
		{
			return true;
		}
		lock.unlock();
		m_thread.join(); // the thread has already returned
		log::error("cache: the char-select cache reader could not open its connection - refusing to start");
		return false;
	}

	void cache_reader::request_sweep(const hb::shared::net::cache_service& cache)
	{
		sweep_request request;
		request.owned = cache.owned();
		// The animation table (HB-0544) is boot-only: the sweep never re-reads it, so the first-boot bytes stay
		// served and match this process's table. Retuning it takes a restart.
		std::erase(request.owned, hb::shared::net::cache_resource::animation);
		request.locales = cache.locales();
		{
			const std::scoped_lock lock(m_mutex);
			m_request = std::move(request);
		}
		m_wake.notify_all();
	}

	std::optional<hb::shared::net::cache_service::rebuilt_set> cache_reader::take_result()
	{
		std::optional<hb::shared::net::cache_service::rebuilt_set> result;
		const std::scoped_lock lock(m_mutex);
		result.swap(m_result);
		return result;
	}

	void cache_reader::stop()
	{
		{
			const std::scoped_lock lock(m_mutex);
			m_stopping = true;
			m_request.reset();
		}
		m_wake.notify_all();
		if (m_thread.joinable())
		{
			m_thread.join();
		}
	}

	void cache_reader::thread_main()
	{
		// Opened HERE so this thread owns the connection; the main connection already ensured every schema.
		hb::shared::db::connection connection;
		const bool opened = connection.open(m_config, cache_reader_connection_name) &&
		                    hb::shared::schema::attach_ensured(connection);
		{
			const std::scoped_lock lock(m_mutex);
			m_open_done = true;
			m_open_ok = opened;
		}
		m_wake.notify_all();
		if (!opened)
		{
			connection.close();
			return;
		}

		while (true)
		{
			sweep_request request;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, [this] { return m_stopping || m_request.has_value(); });
				if (m_stopping)
				{
					break;
				}
				request = std::move(*m_request);
				m_request.reset();
			}
			using hb::shared::net::cache_service;
			cache_service::rebuilt_set rebuilt; // untrusted until a rebuild returns
			try
			{
				rebuilt = cache_service::rebuild_all(connection.view(hb::shared::db::schema_kind::world),
				                                     request.owned, request.locales);
			}
			catch (const std::exception& failure)
			{
				log::error("cache: char-select sweep failed on the reader: {}", failure.what());
			}
			const std::scoped_lock lock(m_mutex);
			m_result = std::move(rebuilt);
		}
		connection.close();
	}

} // namespace hb::server::login
