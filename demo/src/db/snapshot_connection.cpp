#include "snapshot_store.h"

#include "shared/db/connection.h"
#include "shared/util/log.h"

#include <format>
#include <stdexcept>
#include <utility>

// Stands in for src/shared/db/connection.cpp (HB-0568): the same connection, open on the in-memory snapshot instead of
// a MySQL server. A transaction only holds the guard slot: its inserts land at once, and a rollback (which only a
// failed character creation would ask for) is logged as an error, since nothing is undone.

namespace hb::shared::db
{

	namespace
	{
		// The one model every snapshot view is attached through: the snapshot carries its own columns.
		const schemata::Model snapshot_model{};

		[[nodiscard]] std::string live_name(schema_kind kind)
		{
			return std::string(live_prefix) + std::string(database_key(kind));
		}
	}

	std::string schema_names_problem(const schema_names& names)
	{
		if (names.world == live_name(schema_kind::world) && names.player == live_name(schema_kind::player) &&
		    names.gamedata == live_name(schema_kind::gamedata))
		{
			return {};
		}
		return std::format("the demo snapshot holds only the live schemas, not '{}', '{}', '{}'", names.world,
		                   names.player, names.gamedata);
	}

	std::string_view failure_kind_name(failure_kind kind)
	{
		switch (kind)
		{
		case failure_kind::none:
			return "none";
		case failure_kind::connection_lost:
			return "connection_lost";
		case failure_kind::commit_unknown:
			return "commit_unknown";
		case failure_kind::refused:
			return "refused";
		case failure_kind::retryable:
			return "retryable";
		case failure_kind::invalid:
			return "invalid";
		}
		return "unknown";
	}

	connection::connection() = default;

	connection::~connection()
	{
		close();
	}

	bool connection::open(const database_config& config, std::string_view name)
	{
		close();
		m_config = config;
		m_name = std::string(name);
		m_log_prefix = name == primary_connection_name ? std::string(log_prefix_base)
		                                                : std::format("{} ({})", log_prefix_base, name);
		const std::string problem = schema_names_problem(config.schemas);
		if (!problem.empty())
		{
			hb::log::error("{}: {}", m_log_prefix, problem);
			return false;
		}
		if (!hb::demo::db::snapshot_store::instance().load())
		{
			return false;
		}
		m_owner_thread = std::this_thread::get_id();
		m_native = std::make_unique<schemata::driver::Connection>();
		m_open = true;
		for (const schema_kind kind : {schema_kind::world, schema_kind::gamedata, schema_kind::player})
		{
			attach(kind, snapshot_model);
		}
		return true;
	}

	void connection::close()
	{
		m_guard = guard_state::none;
		m_native.reset();
		for (std::unique_ptr<database>& view : m_views)
		{
			view.reset();
		}
		m_open = false;
	}

	bool connection::is_open() const
	{
		return m_open;
	}

	const database_config& connection::config() const
	{
		return m_config;
	}

	const std::string& connection::name() const
	{
		return m_name;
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

	const failure& connection::last_failure() const
	{
		return m_failure;
	}

	database& connection::view(schema_kind kind)
	{
		const std::unique_ptr<database>& found = m_views[slot(kind)];
		if (!found)
		{
			throw std::logic_error(std::format("{}: the {} view is not attached", m_log_prefix, database_key(kind)));
		}
		return *found;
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
		if (!m_native)
		{
			throw std::runtime_error(m_log_prefix + ": closed");
		}
		return *m_native;
	}

	connection::guard_start connection::begin_transaction(const std::string& context)
	{
		begin_call();
		if (m_guard != guard_state::none)
		{
			note_failure(failure_kind::invalid, context + ": a transaction is already open on this connection");
			return guard_start::nested;
		}
		if (!m_native)
		{
			note_failure(failure_kind::connection_lost, context + ": the connection is closed");
			m_begin_failure = m_failure;
			m_guard = guard_state::never_began;
			return guard_start::failed;
		}
		m_guard = guard_state::open;
		return guard_start::opened;
	}

	bool connection::commit_transaction(const std::string& context)
	{
		begin_call();
		if (m_guard != guard_state::open)
		{
			note_failure(failure_kind::invalid, context + ": no open transaction to commit");
			return false;
		}
		m_guard = guard_state::none;
		return true;
	}

	// A rollback undoes NOTHING here, on purpose (the demo saves nothing, so there is no undo machinery): the only
	// writes are the boot's own inserts, and the one guarded caller, character creation, failing means the boot fails
	// anyway. It is logged as an error so a rollback that ever matters is seen.
	void connection::end_transaction(const std::string& context)
	{
		if (m_guard == guard_state::open)
		{
			note_failure(failure_kind::invalid,
			             context + ": rolled back, but the demo snapshot undoes nothing - its inserts stay");
		}
		m_guard = guard_state::none;
	}

	void connection::begin_call()
	{
		m_failure = failure{};
	}

	bool connection::refused_by_failed_begin()
	{
		if (m_guard != guard_state::never_began)
		{
			return false;
		}
		m_failure = m_begin_failure;
		return true;
	}

	void connection::note_failure(failure_kind kind, std::string message)
	{
		hb::log::error("{}: {}", m_log_prefix, message);
		m_failure = failure{kind, 0, std::move(message)};
	}

	const std::string& connection::log_prefix() const
	{
		return m_log_prefix;
	}

	std::size_t connection::slot(schema_kind kind)
	{
		return static_cast<std::size_t>(kind);
	}

} // namespace hb::shared::db
