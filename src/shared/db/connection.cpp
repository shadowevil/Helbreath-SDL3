#include "shared/db/connection.h"

#include "shared/util/log.h"
#include "shared/util/version.h"

#include <schemata/core/error.h>
#include <schemata/model/model.h>
#include <schemata/mysql.h>

#include <algorithm>
#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::shared::db
{
	namespace
	{
		// The schema every session defaults to (C2, Q1): read-only, and there before any schema of ours,
		// so an unqualified statement fails loudly instead of writing somewhere.
		constexpr std::string_view session_default_schema = "information_schema";

		constexpr std::string_view connection_charset = "utf8mb4";

		// A connection that cannot be made in this long is a server that is not there.
		constexpr unsigned int connect_timeout_seconds = 5;

		// Longer than any one statement the servers send, the seed's batches included; a statement that
		// outlives it fails as a lost connection rather than hanging the server.
		constexpr unsigned int read_timeout_seconds = 60;
		constexpr unsigned int write_timeout_seconds = 60;

		// Every session waits at most this long for a metadata or row lock, so no probe or write can sit
		// behind another server's ensure for ever (C2 sect. 1.4).
		constexpr std::string_view lock_wait_statement = "SET SESSION lock_wait_timeout = 30";

		// Verify runs keep their throwaway schemas out of the binary log (P4 brief, user Q7).
		constexpr std::string_view no_binlog_statement = "SET SESSION sql_log_bin = 0";

		// A connection idle this long is pinged before it is used: MySQL drops idle sessions after
		// wait_timeout, and a dead one is found here rather than by the statement that needed it.
		constexpr std::chrono::seconds idle_ping_after{60};

		// While the server is down, a reopen is tried no more often than this.
		constexpr std::chrono::seconds reopen_interval{5};

		// MySQL's identifier limit, in bytes for the [a-z0-9_] names admitted here.
		constexpr std::size_t schema_name_max_length = 64;

		// A verify name leaves room for its DEV destructive-opt-in copy, <name>__pd_<16-char stamp>, inside
		// MySQL's 64: 64 - 5 - 16 = 43.
		constexpr std::size_t verify_name_max_length = 43;

		// The LIVE schemas are named the same in every channel (user decision 2026-09-29): DEV, TEST and PROD
		// are kept apart by running on separate MySQL servers, and by each schema's database_environment
		// stamp - never by the name. hb_<database_key>.
		constexpr std::string_view live_prefix = "hb_";

		// A DEV verify run's throwaway set: hb_verify_<tag>_<stamp>_<kind>. Never admitted by TEST or PROD.
		constexpr std::string_view verify_prefix = "hb_verify_";

		constexpr std::string_view root_user = "root";

		constexpr std::size_t kind_count = 3;

		std::size_t slot(schema_kind kind)
		{
			return static_cast<std::size_t>(kind);
		}

		bool all_verify(const schema_names& names)
		{
			return names.world.starts_with(verify_prefix) && names.player.starts_with(verify_prefix) &&
			       names.gamedata.starts_with(verify_prefix);
		}

		// Lowercase letters, digits and underscores only: lower_case_table_names = 1 folds a schema name,
		// so a capital would be stored as something other than what the config says.
		bool is_plain_name(std::string_view name)
		{
			return !name.empty() && std::ranges::all_of(name,
			                                            [](char c)
			                                            {
				                                            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				                                                   c == '_';
			                                            });
		}

		std::string live_name(schema_kind kind)
		{
			return std::format("{}{}", live_prefix, database_key(kind));
		}

		// The problem with one name's form, or empty: [a-z0-9_] and MySQL's 64 bytes.
		std::string form_problem(std::string_view name, schema_kind kind)
		{
			if (!is_plain_name(name))
			{
				return std::format("schema name '{}' for {} must be [a-z0-9_] only", name, database_key(kind));
			}
			if (name.size() > schema_name_max_length)
			{
				return std::format("schema name '{}' is longer than {} bytes", name, schema_name_max_length);
			}
			return {};
		}

		// The problem with one name of a VERIFY set, or empty. `stem` receives the name without its _<kind>.
		std::string verify_problem(std::string_view name, schema_kind kind, std::string& stem)
		{
			const std::string suffix = std::format("_{}", database_key(kind));
			if (!name.starts_with(verify_prefix))
			{
				return std::format("'{}' is neither the live name {} nor a {}* verify name - a set is all live or "
				                   "all verify",
				                   name, live_name(kind), verify_prefix);
			}
			if (name.size() > verify_name_max_length)
			{
				return std::format("verify schema name '{}' is longer than {} bytes (its __pd_ copy must fit in {})",
				                   name, verify_name_max_length, schema_name_max_length);
			}
			if (!name.ends_with(suffix) || name.size() <= verify_prefix.size() + suffix.size())
			{
				return std::format("verify schema name '{}' for {} must be {}<tag>{}", name, database_key(kind),
				                   verify_prefix, suffix);
			}
			stem = std::string(name.substr(0, name.size() - suffix.size()));
			return {};
		}

		// TEST and PROD never connect as root, and never without credentials (defence in depth behind the
		// server's parser, which reads them from the environment there).
		std::string credential_problem(const connection_settings& server)
		{
			if (hb::shared::channel() == hb::shared::build_channel::dev)
			{
				return {};
			}
			if (server.user.empty() || server.password.empty())
			{
				return std::format("a {} build needs a database user and password", hb::shared::channel_name());
			}
			if (server.user == root_user)
			{
				return std::format("a {} build never connects as {}", hb::shared::channel_name(), root_user);
			}
			return {};
		}

		schemata::MySqlOptions options_for(const database_config& config)
		{
			schemata::MySqlOptions options;
			options.host = config.server.host;
			options.port = config.server.port;
			options.user = config.server.user;
			options.password = config.server.password;
			options.database = std::string(session_default_schema);
			options.charset = std::string(connection_charset);
			options.found_rows = true;
			options.connect_timeout_seconds = connect_timeout_seconds;
			options.read_timeout_seconds = read_timeout_seconds;
			options.write_timeout_seconds = write_timeout_seconds;
			options.ssl_mode = schemata::SslMode::preferred;
			options.init_statements.emplace_back(lock_wait_statement);
			if (hb::shared::channel() == hb::shared::build_channel::dev && all_verify(config.schemas))
			{
				options.init_statements.emplace_back(no_binlog_statement);
			}
			return options;
		}
	} // namespace

	std::string schema_names_problem(const schema_names& names)
	{
		const std::array<std::pair<schema_kind, const std::string*>, kind_count> entries{{
			{schema_kind::world, &names.world},
			{schema_kind::player, &names.player},
			{schema_kind::gamedata, &names.gamedata},
		}};

		bool live = true;
		for (const auto& [kind, name] : entries)
		{
			std::string problem = form_problem(*name, kind);
			if (!problem.empty())
			{
				return problem;
			}
			live = live && *name == live_name(kind);
		}
		if (live)
		{
			return {};
		}

		if (hb::shared::channel() != hb::shared::build_channel::dev)
		{
			return std::format("a {} build admits only the live schemas {}, {}, {} - not '{}', '{}', '{}'",
			                   hb::shared::channel_name(), live_name(schema_kind::world),
			                   live_name(schema_kind::player), live_name(schema_kind::gamedata), names.world,
			                   names.player, names.gamedata);
		}

		std::vector<std::string> stems;
		for (const auto& [kind, name] : entries)
		{
			std::string stem;
			std::string problem = verify_problem(*name, kind, stem);
			if (!problem.empty())
			{
				return problem;
			}
			stems.push_back(std::move(stem));
		}
		if (!std::ranges::all_of(stems, [&](const std::string& stem) { return stem == stems.front(); }))
		{
			return std::format("the three verify schema names must share one stem ('{}', '{}', '{}')", names.world,
			                   names.player, names.gamedata);
		}
		return {};
	}

	connection::connection() = default;

	connection::~connection()
	{
		close();
	}

	bool connection::open(const database_config& config)
	{
		close();

		const std::string names = schema_names_problem(config.schemas);
		if (!names.empty())
		{
			log::error("database: refused before connecting - {}", names);
			return false;
		}
		const std::string credentials = credential_problem(config.server);
		if (!credentials.empty())
		{
			log::error("database: refused before connecting - {}", credentials);
			return false;
		}

		m_config = config;
		if (!connect())
		{
			m_config = {};
			return false;
		}
		m_open = true;
		log::info("database: connected to {}@{}:{} (MySQL {}) - schemas {}, {}, {}", m_config.server.user,
		          m_config.server.host, m_config.server.port, m_native->server_version(), m_config.schemas.world,
		          m_config.schemas.player, m_config.schemas.gamedata);
		return true;
	}

	bool connection::connect()
	{
		try
		{
			m_native = schemata::mysql(options_for(m_config));
		}
		catch (const schemata::error& failure)
		{
			log::error("database: cannot connect to {}@{}:{}: {}", m_config.server.user, m_config.server.host,
			           m_config.server.port, failure.what());
			m_native.reset();
			m_next_reopen = std::chrono::steady_clock::now() + reopen_interval;
			return false;
		}
		m_dead = false;
		touch();
		return true;
	}

	void connection::close()
	{
		for (std::unique_ptr<database>& view : m_views)
		{
			view.reset();
		}
		m_native.reset();
		m_open = false;
		m_dead = false;
		m_guard_open = false;
	}

	bool connection::is_open() const
	{
		return m_open;
	}

	const database_config& connection::config() const
	{
		return m_config;
	}

	const std::string& connection::schema_name(schema_kind kind) const
	{
		switch (kind)
		{
		case schema_kind::world:
			return m_config.schemas.world;
		case schema_kind::player:
			return m_config.schemas.player;
		case schema_kind::gamedata:
			return m_config.schemas.gamedata;
		}
		return m_config.schemas.world;
	}

	database& connection::view(schema_kind kind)
	{
		const std::unique_ptr<database>& held = m_views[slot(kind)];
		if (held == nullptr)
		{
			throw std::logic_error(std::format("database: schema '{}' ({}) was used before it was attached",
			                                   schema_name(kind), database_key(kind)));
		}
		return *held;
	}

	bool connection::attached(schema_kind kind) const
	{
		return m_views[slot(kind)] != nullptr;
	}

	void connection::attach(schema_kind kind, const schemata::Model& model)
	{
		m_views[slot(kind)] = std::make_unique<database>(database::attach_key{}, *this, kind, model);
	}

	schemata::driver::Connection& connection::native()
	{
		schemata::driver::Connection* live = usable();
		if (live == nullptr)
		{
			throw std::runtime_error("database: no live connection to the MySQL server");
		}
		return *live;
	}

	schemata::driver::Connection* connection::usable()
	{
		if (!m_open)
		{
			log::error("database: used while closed");
			return nullptr;
		}

		const auto now = std::chrono::steady_clock::now();
		if (!m_guard_open && m_native != nullptr && !m_dead && now - m_last_used >= idle_ping_after)
		{
			bool alive = false;
			try
			{
				alive = m_native->is_alive();
			}
			catch (const schemata::error&)
			{
				alive = false;
			}
			if (!alive)
			{
				m_dead = true;
			}
		}

		if (m_native != nullptr && !m_dead)
		{
			touch();
			return m_native.get();
		}

		// Dead. Inside a guard the transaction is already lost: fail it, and reopen after it ends.
		if (m_guard_open)
		{
			log::error("database: the connection was lost inside a transaction - it fails");
			return nullptr;
		}
		if (now < m_next_reopen)
		{
			return nullptr;
		}
		if (!m_reported_down)
		{
			log::warning("database: the connection to {}:{} was lost - reopening", m_config.server.host,
			             m_config.server.port);
		}
		if (!connect())
		{
			m_reported_down = true;
			return nullptr;
		}
		log::warning("database: reconnected to {}@{}:{}", m_config.server.user, m_config.server.host,
		             m_config.server.port);
		m_reported_down = false;
		return m_native.get();
	}

	bool connection::begin_transaction(const std::string& context)
	{
		if (m_guard_open)
		{
			// Schemata refuses to nest too; refused here first so the open guard is left alone.
			log::error("{}: cannot begin a transaction: one is already open on this connection", context);
			return false;
		}
		schemata::driver::Connection* live = usable();
		if (live == nullptr)
		{
			log::error("{}: cannot begin a transaction: no live database connection", context);
			return false;
		}
		try
		{
			live->begin();
		}
		catch (const schemata::error& failure)
		{
			note_failure(failure);
			log::error("{}: cannot begin a transaction: {}", context, failure.what());
			return false;
		}
		m_guard_open = true;
		return true;
	}

	bool connection::commit_transaction(const std::string& context)
	{
		if (m_native == nullptr || m_dead)
		{
			log::error("{}: commit failed: the connection was lost inside the transaction", context);
			return false;
		}
		try
		{
			m_native->commit();
		}
		catch (const schemata::error& failure)
		{
			// The guard stays open so end_transaction still rolls back. On MySQL a commit that failed because
			// the connection died may or may not have landed; schemata's message says what it could tell.
			note_failure(failure);
			log::error("{}: commit failed: {}", context, failure.what());
			return false;
		}
		m_guard_open = false;
		touch();
		return true;
	}

	void connection::end_transaction(const std::string& context)
	{
		m_guard_open = false;
		if (m_native == nullptr)
		{
			return;
		}
		try
		{
			// Quiet by design: schemata's rollback does nothing when the server has already let go of the
			// transaction, which is the usual state when this runs during an unwind.
			m_native->rollback();
		}
		catch (const schemata::error& failure)
		{
			// A destructor's path: no caller to hand a bool to. A lost connection is reopened by the next
			// call now the guard is closed.
			note_failure(failure);
			log::error("{}: rollback failed: {}", context, failure.what());
		}
	}

	void connection::note_failure(const std::exception& failure)
	{
		if (dynamic_cast<const schemata::connection_error*>(&failure) != nullptr)
		{
			m_dead = true;
		}
	}

	void connection::touch()
	{
		m_last_used = std::chrono::steady_clock::now();
	}

} // namespace hb::shared::db
