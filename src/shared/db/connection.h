#pragma once

#include "shared/db/database.h"
#include "shared/db/schemas.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>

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

	// THE PROCESS'S ONE CONNECTION TO MYSQL, and the views of the schemas on it.
	//
	// One connection, not a pool: every server does its database work on one thread, and a pool's
	// per-call reset would cost round trips on every facade call. Its session defaults to
	// information_schema - read-only, and there before any schema of ours - so every statement names its
	// schema and nothing unqualified can land anywhere.
	//
	// LIVENESS IS HANDLED HERE; a server adds nothing. Before a statement, a connection idle for a minute
	// is pinged; one that failed with a connection error, or does not answer, is reopened with the same
	// options (the init statements run again on the new session) - but never inside an open transaction,
	// which fails instead. While the server is down every call returns -1 / empty and logs, and a reopen
	// is tried at most every few seconds. The facade never exits the process.
	class connection
	{
	public:
		// Both out of line: the members hold types only forward-declared here.
		connection();
		~connection();

		connection(const connection&) = delete;
		connection& operator=(const connection&) = delete;

		// Guard -> connect. Logs user@host:port, never the password. False after logging.
		[[nodiscard]] bool open(const database_config& config);
		void close();
		[[nodiscard]] bool is_open() const;
		[[nodiscard]] const database_config& config() const;
		[[nodiscard]] const std::string& schema_name(schema_kind kind) const;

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

		// The one transaction guard on this connection. begin: false after logging (nested, or no live
		// connection). commit: false after logging, and the guard stays open for end to roll back. end:
		// rolls back whatever is still open, quietly.
		[[nodiscard]] bool begin_transaction(const std::string& context);
		[[nodiscard]] bool commit_transaction(const std::string& context);
		void end_transaction(const std::string& context);

		// The live native connection, or nullptr after logging. What every view call goes through.
		[[nodiscard]] schemata::driver::Connection* usable();

		// Marks the native connection dead when `failure` was a lost connection, so the next call reopens.
		void note_failure(const std::exception& failure);

		// Stamps the connection as just used.
		void touch();

		[[nodiscard]] bool connect();

		// A transaction guard is open on this connection (database::transaction keeps it).
		bool m_guard_open = false;

		database_config m_config;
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
