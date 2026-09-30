#include "persistence_backend.h"

#include "schema/schema.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <variant>

namespace hb::server
{

	mysql_persistence_backend::mysql_persistence_backend(const hb::shared::db::database_config& config,
	                                                     std::string_view name)
		: m_config(config), m_name(name)
	{
	}

	mysql_persistence_backend::~mysql_persistence_backend() = default;

	bool mysql_persistence_backend::open()
	{
		if (!m_connection.open(m_config, m_name))
		{
			return false;
		}
		// The main connection already ensured all three; this one only checks and attaches (C1).
		if (!hb::shared::schema::attach_ensured(m_connection))
		{
			m_connection.close();
			return false;
		}
		return true;
	}

	void mysql_persistence_backend::close()
	{
		m_transaction.reset();
		m_connection.close();
	}

	bool mysql_persistence_backend::begin()
	{
		m_own_failure = {};
		m_transaction.reset();
		// One guard spans the connection's three schemas, so any view opens it.
		m_transaction = std::make_unique<hb::shared::db::database::transaction>(
			m_connection.view(hb::shared::db::schema_kind::gamedata));
		// begin clears the connection's failure first, so any failure now is the begin's own.
		if (m_connection.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			m_transaction.reset();
			return false;
		}
		return true;
	}

	bool mysql_persistence_backend::execute(const write_op& op, bool replay)
	{
		hb::shared::db::database& view = m_connection.view(op.schema);
		if (op.kind == write_kind::insert)
		{
			return execute_insert(view, op, replay);
		}
		if (op.kind == write_kind::update)
		{
			return view.update(op.table, op.values, op.condition) >= 0;
		}
		return view.remove(op.table, op.condition) >= 0;
	}

	bool mysql_persistence_backend::execute_insert(hb::shared::db::database& view, const write_op& op, bool replay)
	{
		// A replay reads before it writes (one writer), so a row whose COMMIT landed unanswered is not
		// inserted twice and no duplicate-key error is logged for it.
		if (replay && !op.condition.empty())
		{
			const std::int64_t existing = view.count(op.table, op.condition);
			if (existing < 0)
			{
				return false;
			}
			if (existing > 0)
			{
				return true;
			}
		}
		if (view.insert(op.table, op.values) >= 0)
		{
			return true;
		}
		const hb::shared::db::failure& failure = view.last_failure();
		return replay && failure.kind == hb::shared::db::failure_kind::refused &&
		       failure.native_code == duplicate_key_error;
	}

	bool mysql_persistence_backend::commit()
	{
		if (m_transaction == nullptr)
		{
			m_own_failure = {hb::shared::db::failure_kind::invalid, 0, "commit with no open transaction"};
			return false;
		}
		const bool committed = m_transaction->commit();
		if (committed)
		{
			m_transaction.reset();
		}
		return committed;
	}

	void mysql_persistence_backend::rollback()
	{
		// The guard's destructor rolls back whatever is still open, quietly.
		m_transaction.reset();
	}

	hb::shared::db::failure mysql_persistence_backend::last_failure() const
	{
		if (m_own_failure.kind != hb::shared::db::failure_kind::none)
		{
			return m_own_failure;
		}
		return m_connection.last_failure();
	}

	persistence_completion mysql_persistence_backend::run_read(const read_work& work)
	{
		return work(m_connection);
	}

#ifdef DEF_CLAUDE_TESTING
	scripted_persistence_backend::scripted_persistence_backend(std::vector<scripted_failure> script)
		: m_script(std::move(script))
	{
	}

	bool scripted_persistence_backend::open()
	{
		return true;
	}

	void scripted_persistence_backend::close()
	{
	}

	bool scripted_persistence_backend::scripted_to_fail(call kind, std::size_t count)
	{
		for (const scripted_failure& entry : m_script)
		{
			if (entry.at == kind && entry.nth == count)
			{
				m_failure = {entry.kind, entry.native_code, "scripted failure"};
				return true;
			}
		}
		m_failure = {};
		return false;
	}

	std::string scripted_persistence_backend::describe(const write_op& op)
	{
		std::string key;
		if (!op.condition.empty())
		{
			if (const auto* number = std::get_if<std::int64_t>(&op.condition.begin()->second))
			{
				key = std::to_string(*number);
			}
		}
		return std::format("{}:{}", op.table, key);
	}

	bool scripted_persistence_backend::begin()
	{
		++m_begins;
		m_pending.clear();
		m_pending_ops.clear();
		return !scripted_to_fail(call::begin, m_begins);
	}

	bool scripted_persistence_backend::execute(const write_op& op, bool replay)
	{
		++m_executes;
		if (replay)
		{
			++m_replayed_executes;
		}
		if (scripted_to_fail(call::execute, m_executes))
		{
			return false;
		}
		const std::string entry = describe(op);
		// Every statement is idempotent: a replay of one that already landed changes nothing.
		if (replay && std::find(m_landed.begin(), m_landed.end(), entry) != m_landed.end())
		{
			return true;
		}
		m_pending.push_back(entry);
		m_pending_ops.push_back(op);
		return true;
	}

	bool scripted_persistence_backend::commit()
	{
		++m_commit_calls;
		if (scripted_to_fail(call::commit, m_commit_calls))
		{
			// An unanswered COMMIT that did land: the worker cannot tell, and must replay safely.
			if (m_failure.kind == hb::shared::db::failure_kind::commit_unknown)
			{
				land_pending();
			}
			m_pending.clear();
			m_pending_ops.clear();
			return false;
		}
		land_pending();
		m_pending.clear();
		m_pending_ops.clear();
		++m_commits;
		return true;
	}

	void scripted_persistence_backend::land_pending()
	{
		m_landed.insert(m_landed.end(), m_pending.begin(), m_pending.end());
		for (const write_op& op : m_pending_ops)
		{
			m_store.apply(op);
		}
	}

	void scripted_persistence_backend::rollback()
	{
		m_pending.clear();
		m_pending_ops.clear();
	}

	hb::shared::db::failure scripted_persistence_backend::last_failure() const
	{
		return m_failure;
	}

	persistence_completion scripted_persistence_backend::run_read(const read_work& work)
	{
		return work(m_unopened);
	}
#endif

} // namespace hb::server
