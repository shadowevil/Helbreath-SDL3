#pragma once

#include "shared/db/connection.h"
#include "shared/net/cache_service.h"
#include "shared/net/protocol.h"

#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace hb::server::login
{

	// The reader's connection, as the log names it ("database (cache reader)").
	inline constexpr std::string_view cache_reader_connection_name = "cache reader";

	// THE LOGIN SERVER'S CACHE READER (db_off_tick P5): one thread with its own MySQL connection, opened on that
	// thread and attached with hb_schema's attach_ensured, that rebuilds the char-select cache off the login
	// loop. The loop hands it values and takes the finished set back; it never waits on a read.
	class cache_reader
	{
	public:
		explicit cache_reader(const hb::shared::db::database_config& config);
		~cache_reader();

		cache_reader(const cache_reader&) = delete;
		cache_reader& operator=(const cache_reader&) = delete;

		// Starts the thread and waits for its connection. False after logging.
		[[nodiscard]] bool start();

		// --- login loop only ---
		// Asks for a whole-set sweep of what `cache` owns, copying its owned set and locales. One sweep runs
		// at a time; a request while one runs is kept (the newest only) and runs after it.
		void request_sweep(const hb::shared::net::cache_service& cache);
		// The newest finished sweep, once; nullopt while none has landed since the last take.
		[[nodiscard]] std::optional<hb::shared::net::cache_service::rebuilt_set> take_result();

		// Stops and joins; a request not yet started is dropped. Idempotent.
		void stop();

	private:
		struct sweep_request
		{
			std::vector<hb::shared::net::cache_resource> owned;
			std::vector<std::string> locales;
		};

		void thread_main();

		hb::shared::db::database_config m_config;
		std::thread m_thread;

		// --- shared, under m_mutex ---
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::optional<sweep_request> m_request;
		std::optional<hb::shared::net::cache_service::rebuilt_set> m_result;
		bool m_stopping = false;
		bool m_open_done = false;
		bool m_open_ok = false;
	};

} // namespace hb::server::login
