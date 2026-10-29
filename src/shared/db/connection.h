#pragma once

#include "shared/db/database.h"
#include "shared/db/schemas.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace schemata
{
	class Model;
	struct MySqlOptions;
}

namespace schemata::driver
{
	class Connection;
}

namespace hb::shared::db
{

	// Where the MySQL server is and who to be on it. The password is never logged.
	struct connection_settings
	{
		std::string host;
		std::uint16_t port = 0;
		std::string user;
		std::string password;
	};

	// The physical schema name of each kind: the live hb_world / hb_player / hb_gamedata / hb_logistics, or a DEV verify
	// run's hb_verify_<tag>_<stamp>_world / _player / _gamedata / _logistics.
	struct schema_names
	{
		std::string world;
		std::string player;
		std::string gamedata;
		std::string logistics;
	};

	// MySQL's identifier limit, in bytes for the [a-z0-9_] schema names admitted here.
	inline constexpr std::size_t schema_name_max_length = 64;

	// A verify name leaves room for its DEV destructive-opt-in copy, <name>__pd_<16-char UTC stamp>: 64 - 5 - 16 = 43.
	inline constexpr std::size_t verify_name_max_length = 43;

	// The live schemas are named hb_<database_key> in every channel.
	inline constexpr std::string_view live_prefix = "hb_";

	// A DEV verify run's throwaway set: hb_verify_<tag>_<stamp>_<kind>.
	inline constexpr std::string_view verify_prefix = "hb_verify_";

	// How long a server waits for a schema another server owns before refusing to start. Must exceed a
	// cold world seed and stay under the dev supervisor's crash-loop window (C2, Q4).
	inline constexpr std::chrono::seconds default_ready_wait{300};

	// Filled by the server's json parser (shared/util/database_config.h), from the `database` block.
	struct database_config
	{
		connection_settings server;
		schema_names schemas;
		std::chrono::seconds ready_wait = default_ready_wait;
	};

	// The channel guard alone, for the parser's self-test (connection::open runs it first): empty = admitted, else the
	// reason; live names everywhere, a DEV build also a verify set (.claude/design/plans/completed/mysql_transition.md sect. 6).
	[[nodiscard]] std::string schema_names_problem(const schema_names& names);

	// What a connection is called in its log lines. The first one a server opens is the primary; a second
	// one (the world server's persistence worker) passes its own name to open().
	inline constexpr std::string_view primary_connection_name = "main";

	// ONE THREAD'S CONNECTION TO MYSQL, and the views of its schemas: only the thread that opened it may use it
	// (.claude/design/plans/completed/db_off_tick.md C1). It reopens itself; last_failure() says why a call failed.
	class connection
	{
	public:
		// Both out of line: the members hold types only forward-declared here.
		connection();
		~connection();

		connection(const connection&) = delete;
		connection& operator=(const connection&) = delete;

		// Guard -> connect; false after logging, never the password. The caller's thread becomes the owner; `name` marks
		// the log lines, and a second connection attaches its views with attach_ensured.
		[[nodiscard]] bool open(const database_config& config,
		                        std::string_view name = primary_connection_name);
		void close();
		[[nodiscard]] bool is_open() const;
		[[nodiscard]] const database_config& config() const;
		[[nodiscard]] const std::string& name() const;
		[[nodiscard]] const std::string& schema_name(schema_kind kind) const;

		// Why the most recent call on this connection (or any of its views) failed; kind none after a call
		// that succeeded.
		[[nodiscard]] const failure& last_failure() const;

		// The view of one schema once hb_schema attached it; std::logic_error before (a programming error).
		[[nodiscard]] database& view(schema_kind kind);
		[[nodiscard]] bool attached(schema_kind kind) const;

		// hb_schema only. attach() makes (or remakes) the view of `kind` read through `model`.
		void attach(schema_kind kind, const schemata::Model& model);

		// The live native connection, liveness-checked as above. Throws std::runtime_error when there is
		// none to give (closed, or the server is down); hb_schema catches it.
		[[nodiscard]] schemata::driver::Connection& native();

	private:
		friend class database;
		friend class database::transaction;

		// What begin_transaction did with the connection's one guard slot.
		enum class guard_start
		{
			// The transaction is open; the guard owns the slot.
			opened,
			// The begin failed; the guard owns the slot, and every statement is refused until it goes.
			failed,
			// Another guard owns the slot; this one owns nothing.
			nested,
		};

		// The one transaction guard: commit is false after logging and leaves the guard open for end to roll back; end
		// frees the slot.
		[[nodiscard]] guard_start begin_transaction(const std::string& context);
		[[nodiscard]] bool commit_transaction(const std::string& context);
		void end_transaction(const std::string& context);

		// The start of every call: the owning-thread check (Debug) and a cleared last_failure().
		void begin_call();

		// The live native connection, or nullptr after logging and recording why. What every view call
		// goes through.
		[[nodiscard]] schemata::driver::Connection* usable();

		// Where a failure happened, which decides what a lost connection means for the work (C5).
		enum class failure_point
		{
			// Before anything was sent, or a read: a lost connection lost nothing.
			reading,
			// A data statement: outside a guard it autocommits, so a lost reply leaves it in doubt.
			writing,
			// The COMMIT itself.
			committing,
		};

		// Records `failure` as last_failure(), classified (C5), and marks the native connection dead when
		// it was a lost connection, so the next call reopens.
		void note_failure(const std::exception& failure, failure_point point);

		// Records a failure the facade decided on itself, with nothing thrown.
		void note_failure(failure_kind kind, std::string message);

		// Stamps the connection as just used.
		void touch();

		[[nodiscard]] bool connect();

		// "database", or "database (<name>)" for a connection that is not the primary.
		[[nodiscard]] const std::string& log_prefix() const;

		// Session settings: a read-only default schema, and timeouts longer than any statement sent.
		static constexpr std::string_view session_default_schema = "information_schema";
		static constexpr std::string_view connection_charset = "utf8mb4";
		static constexpr std::uint32_t connect_timeout_seconds = 5;
		static constexpr std::uint32_t read_timeout_seconds = 60;
		static constexpr std::uint32_t write_timeout_seconds = 60;
		static constexpr std::string_view lock_wait_statement = "SET SESSION lock_wait_timeout = 30";
		static constexpr std::string_view no_binlog_statement = "SET SESSION sql_log_bin = 0";

		// Liveness and reopen pacing.
		static constexpr std::chrono::seconds idle_ping_after{60};
		static constexpr std::chrono::seconds reopen_interval{5};
		// Statement cache (Schemata rc.16, HB-0257). The writer sends four multi-row shapes at a varying row count:
		// the sky checkpoint, and a creature run as an insert, an overwrite and a replayed keep.
		static constexpr std::size_t varying_write_shapes = 4;
		// Schemata sends a row count it does not keep as fixed-size chunks: up to 24 statements a shape.
		static constexpr std::size_t chunk_statements_per_shape = 24;
		// Row counts kept at one Execute each: the sky's 79 and the creature runs that repeat (HB-0257).
		static constexpr std::size_t kept_row_count_statements = 128;
		// A server's own statement texts: about 100 (41 held after a world boot, HB-0245).
		static constexpr std::size_t own_statement_texts = 128;
		// 352; six connections stay far under the server's max_prepared_stmt_count (16382).
		static constexpr std::size_t cached_statements_max =
			kept_row_count_statements + varying_write_shapes * chunk_statements_per_shape + own_statement_texts;
		// Schemata keeps no more row counts than half the cache.
		static_assert(kept_row_count_statements <= cached_statements_max / 2);
		// A statement unused this long is closed. A sky row count comes back minutes to hours apart, and at 300 s
		// its statement was closed first: a PREPARE on 7 checkpoints in 10 (HB-0257). The counts above bound memory.
		static constexpr std::chrono::hours cached_statement_idle{4};

		// Names the connection tells apart.
		static constexpr std::string_view root_user = "root";
		static constexpr std::string_view log_prefix_base = "database";

		[[nodiscard]] static failure_kind classify(const std::exception& thrown, bool writing_outside_guard,
		                                           bool committing, const schemata::driver::Connection* native);
		[[nodiscard]] static std::string credential_problem(const connection_settings& server);
		[[nodiscard]] static schemata::MySqlOptions options_for(const database_config& config);
		[[nodiscard]] static std::size_t slot(schema_kind kind);

		// What the guard slot holds (database::transaction keeps it).
		enum class guard_state
		{
			none,
			open,
			// A guard whose begin failed. Its statements are refused rather than run in autocommit, where
			// the guard could no longer roll them back.
			never_began,
		};

		// A statement is refused, with m_begin_failure, while a guard that never began holds the slot.
		[[nodiscard]] bool refused_by_failed_begin();

		guard_state m_guard = guard_state::none;
		// Why the guard never began, as every statement refused under it reports it.
		failure m_begin_failure;

		database_config m_config;
		std::string m_name;
		std::string m_log_prefix;
		std::thread::id m_owner_thread{};
		failure m_failure;
		bool m_open = false;
		bool m_dead = false;
		bool m_reported_down = false;
		std::chrono::steady_clock::time_point m_last_used{};
		// A reopen after a failed one waits until then; the first reopen after a loss is immediate.
		std::chrono::steady_clock::time_point m_next_reopen{};

		std::unique_ptr<schemata::driver::Connection> m_native;
		std::array<std::unique_ptr<database>, schema_kind_count> m_views;
	};

} // namespace hb::shared::db
