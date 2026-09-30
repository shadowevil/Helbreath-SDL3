#pragma once

#include "shared/db/database.h"
#include "shared/db/schemas.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace schemata
{
	class Model;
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

	// The physical schema name of each kind: the live hb_world / hb_player / hb_gamedata, or a DEV verify
	// run's hb_verify_<tag>_<stamp>_world / _player / _gamedata.
	struct schema_names
	{
		std::string world;
		std::string player;
		std::string gamedata;
	};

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

	// The channel guard alone, for the parser's self-test; connection::open runs it first. Empty =
	// admitted, otherwise the reason. Every channel admits the live set hb_world, hb_player, hb_gamedata; a
	// DEV build also admits a verify set, hb_verify_<tag>_<kind> with one shared <tag> and <= 43 bytes each.
	// Never a mix of the two. [a-z0-9_] only, <= 64 bytes. The channel itself is told apart by each
	// schema's database_environment stamp (hb_schema), not by its name.
	[[nodiscard]] std::string schema_names_problem(const schema_names& names);

	// What a connection is called in its log lines. The first one a server opens is the primary; a second
	// one (the world server's persistence worker) passes its own name to open().
	inline constexpr std::string_view primary_connection_name = "main";

	// ONE THREAD'S CONNECTION TO MYSQL, and the views of the schemas on it.
	//
	// A process may hold several (db_off_tick C1, user decision 2026-09-29: owned connections, no pool),
	// each OWNED BY ONE THREAD: the thread that opened it is the only one that may use it or its views, and
	// a Debug build throws std::logic_error on any other (schemata's Connection is not thread-safe either).
	// Each connection has its own session, its own transaction guard and its own views; nothing is shared
	// between two of them. Its session defaults to information_schema - read-only, and there before any
	// schema of ours - so every statement names its schema and nothing unqualified can land anywhere.
	//
	// LIVENESS IS HANDLED HERE, by schemata's documented single-connection pattern (mysql.h: is_alive(),
	// then schemata::mysql() to replace); a server adds nothing. Before a statement, a connection idle for
	// a minute is pinged; one that failed with a connection error, or does not answer, is reopened with the
	// same options (the init statements run again on the new session) - but never inside an open
	// transaction, which fails instead. While the server is down every call returns -1 / empty and logs,
	// and a reopen is tried at most every few seconds. The facade never exits the process.
	//
	// WHY A CALL FAILED is last_failure(), set by every call that returns -1 / empty / false and cleared by
	// the next call on this connection (C5). The -1 / empty contract is unchanged.
	class connection
	{
	public:
		// Both out of line: the members hold types only forward-declared here.
		connection();
		~connection();

		connection(const connection&) = delete;
		connection& operator=(const connection&) = delete;

		// Guard -> connect. Logs user@host:port, never the password. False after logging. The calling
		// thread becomes the connection's owner. `name` tells two connections of one process apart in the
		// log; a second connection attaches its views with hb_schema's attach_ensured, never by ensuring.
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

		// The one transaction guard on this connection. begin: logs any failure. commit: false after logging,
		// and the guard stays open for end to roll back. end: rolls back whatever is still open, quietly, and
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
		std::array<std::unique_ptr<database>, 3> m_views;
	};

} // namespace hb::shared::db
