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
		if (op.shape != nullptr)
		{
			if (op.kind == write_kind::overwrite)
			{
				// A run one row long: alone or in company an overwrite is the same upsert (one Execute since rc.15).
				return execute_run(std::span<const write_op>(&op, 1), replay);
			}
			// A shaped insert on its own runs by name, as any other.
			return execute(unshaped(op), replay);
		}
		m_own_failure = {};
		hb::shared::db::database& view = m_connection.view(op.schema);
		if (op.kind == write_kind::insert)
		{
			return execute_insert(view, op, replay);
		}
		if (op.kind == write_kind::overwrite)
		{
			// Only a shape names the key an upsert needs; no caller builds one without it.
			m_own_failure = {hb::shared::db::failure_kind::invalid, 0, "overwrite with no shape"};
			return false;
		}
		const std::int64_t matched = op.kind == write_kind::update ? view.update(op.table, op.values, op.condition)
		                                                           : view.remove(op.table, op.condition);
		if (matched < 0)
		{
			return false;
		}
		if (op.must_match && matched == 0 && !replay)
		{
			m_own_failure = {hb::shared::db::failure_kind::refused, 0, "a guarded statement matched no row"};
			return false;
		}
		return true;
	}

	bool mysql_persistence_backend::execute_run(std::span<const write_op> run, bool replay)
	{
		using hb::shared::db::existing_row;
		m_own_failure = {};
		// One kind and one shape (bulk_run_length): the first statement speaks for all.
		const write_kind kind = run.front().kind;
		const row_shape& shape = *run.front().shape;
		// The batch may be retried, so the rows are copies.
		std::vector<hb::shared::db::value_row> rows;
		rows.reserve(run.size());
		for (const write_op& op : run)
		{
			rows.push_back(op.row);
		}

		hb::shared::db::database& view = m_connection.view(shape.schema);
		if (kind == write_kind::overwrite)
		{
			return view.upsert_many(shape.table, shape.columns, std::move(rows), existing_row::overwrite,
			                        shape.key_columns) >= 0;
		}
		if (!replay)
		{
			return view.insert_many(shape.table, shape.columns, std::move(rows)) >= 0;
		}
		// A replay keeps every row whose COMMIT landed unanswered and inserts the rest.
		return view.upsert_many(shape.table, shape.columns, std::move(rows), existing_row::keep, shape.key_columns) >= 0;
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

	volatile_persistence_backend::volatile_persistence_backend(hb::shared::db::connection* read_connection)
		: m_read_connection(read_connection)
	{
	}

	bool volatile_persistence_backend::open()
	{
		return true;
	}

	void volatile_persistence_backend::close()
	{
		m_pending_ops.clear();
	}

	bool volatile_persistence_backend::begin()
	{
		m_pending_ops.clear();
		return true;
	}

	bool volatile_persistence_backend::execute(const write_op& op, bool replay)
	{
		// The store applies every statement idempotently, so a replay needs nothing of its own.
		static_cast<void>(replay);
		m_pending_ops.push_back(unshaped(op));
		return true;
	}

	bool volatile_persistence_backend::execute_run(std::span<const write_op> run, bool replay)
	{
		for (const write_op& op : run)
		{
			static_cast<void>(execute(op, replay));
		}
		return true;
	}

	bool volatile_persistence_backend::commit()
	{
		for (const write_op& op : m_pending_ops)
		{
			m_store.apply(op);
		}
		m_pending_ops.clear();
		return true;
	}

	void volatile_persistence_backend::rollback()
	{
		m_pending_ops.clear();
	}

	hb::shared::db::failure volatile_persistence_backend::last_failure() const
	{
		return {};
	}

	persistence_completion volatile_persistence_backend::run_read(const read_work& work)
	{
		if (m_read_connection == nullptr)
		{
			return work(m_unopened);
		}
		return work(*m_read_connection);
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

	std::string scripted_persistence_backend::describe(const write_op& statement)
	{
		const write_op op = unshaped(statement);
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
		if (op.must_match && !replay && (op.kind == write_kind::update || op.kind == write_kind::remove))
		{
			// What the store would hold with this transaction's statements so far.
			memory_row_store probe = m_store;
			for (const write_op& pending : m_pending_ops)
			{
				probe.apply(pending);
			}
			if (probe.matching(unshaped(op)) == 0)
			{
				m_failure = {hb::shared::db::failure_kind::refused, 0, "a guarded statement matched no row"};
				return false;
			}
		}
		m_pending.push_back(entry);
		m_pending_ops.push_back(unshaped(op));
		return true;
	}

	bool scripted_persistence_backend::execute_run(std::span<const write_op> run, bool replay)
	{
		const std::size_t executes_before = m_executes;
		const std::size_t replayed_before = m_replayed_executes;
		const std::size_t pending_before = m_pending.size();
		const std::size_t pending_ops_before = m_pending_ops.size();
		for (const write_op& op : run)
		{
			if (execute(op, replay))
			{
				continue;
			}
			m_pending.resize(pending_before);
			m_pending_ops.resize(pending_ops_before);
			const bool refused = m_failure.kind == hb::shared::db::failure_kind::refused ||
			                     m_failure.kind == hb::shared::db::failure_kind::invalid;
			if (refused)
			{
				m_executes = executes_before;
				m_replayed_executes = replayed_before;
			}
			return false;
		}
		++m_runs;
		m_run_statements += run.size();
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
