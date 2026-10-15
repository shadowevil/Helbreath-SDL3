#pragma once

#include "persistence_character.h"
#include "persistence_unit.h"

#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// What the persistence worker does to the database, behind an interface so the self-test scripts a fake with
	// no MySQL. Every call runs on the worker thread; the worker owns the policy, a backend only reports.
	class persistence_backend
	{
	public:
		virtual ~persistence_backend() = default;

		// First call on the worker thread. False after logging = the worker cannot start.
		[[nodiscard]] virtual bool open() = 0;
		// Last call on the worker thread, so the connection ends on the thread that used it.
		virtual void close() = 0;

		// One transaction: begin, one statement at a time, then commit or roll back. A false return leaves
		// why in last_failure(), read before the next call.
		[[nodiscard]] virtual bool begin() = 0;
		// On a replay an insert whose key already holds a row counts as landed.
		[[nodiscard]] virtual bool execute(const write_op& op, bool replay) = 0;
		// A run of one kind and one shape (bulk_run_length) as ONE multi-row write: every statement lands or none,
		// and a refusal leaves the transaction usable, for the worker to execute them one at a time.
		[[nodiscard]] virtual bool execute_run(std::span<const write_op> run, bool replay) = 0;
		[[nodiscard]] virtual bool commit() = 0;
		virtual void rollback() = 0;
		[[nodiscard]] virtual hb::shared::db::failure last_failure() const = 0;

		// Runs a read job on this backend's connection (the fake hands it an unopened one).
		[[nodiscard]] virtual persistence_completion run_read(const read_work& work) = 0;
	};

	// The real backend: its own MySQL connection, opened on the worker thread and attached to the schemas the main
	// connection ensured (db_off_tick C1). `name` tells the writer's connection from the reader's in the log.
	class mysql_persistence_backend final : public persistence_backend
	{
	public:
		mysql_persistence_backend(const hb::shared::db::database_config& config, std::string_view name);
		~mysql_persistence_backend() override;

		[[nodiscard]] bool open() override;
		void close() override;
		[[nodiscard]] bool begin() override;
		[[nodiscard]] bool execute(const write_op& op, bool replay) override;
		[[nodiscard]] bool execute_run(std::span<const write_op> run, bool replay) override;
		[[nodiscard]] bool commit() override;
		void rollback() override;
		[[nodiscard]] hb::shared::db::failure last_failure() const override;
		[[nodiscard]] persistence_completion run_read(const read_work& work) override;

	private:
		// MySQL's ER_DUP_ENTRY: a replayed insert that meets its own landed row.
		static constexpr int duplicate_key_error = 1062;

		[[nodiscard]] bool execute_insert(hb::shared::db::database& view, const write_op& op, bool replay);

		hb::shared::db::database_config m_config;
		std::string m_name;
		hb::shared::db::connection m_connection;
		// The open transaction; the guard spans every schema of the connection (C7).
		std::unique_ptr<hb::shared::db::database::transaction> m_transaction;
		// A failure the backend decided itself (no transaction to commit), else the connection's.
		hb::shared::db::failure m_own_failure;
	};

	// A backend that never touches a database (HB-0568, the demo): every commit lands in a memory_row_store that
	// lives and dies with the process. Reads run on `read_connection` (null = an unopened one); they do not see
	// the store.
	class volatile_persistence_backend final : public persistence_backend
	{
	public:
		explicit volatile_persistence_backend(hb::shared::db::connection* read_connection);

		[[nodiscard]] bool open() override;
		void close() override;
		[[nodiscard]] bool begin() override;
		[[nodiscard]] bool execute(const write_op& op, bool replay) override;
		[[nodiscard]] bool execute_run(std::span<const write_op> run, bool replay) override;
		[[nodiscard]] bool commit() override;
		void rollback() override;
		[[nodiscard]] hb::shared::db::failure last_failure() const override;
		[[nodiscard]] persistence_completion run_read(const read_work& work) override;

		// What committed, on the worker thread only.
		[[nodiscard]] memory_row_store& store()
		{
			return m_store;
		}

	private:
		// The open transaction's statements, applied to the store when it commits.
		std::vector<write_op> m_pending_ops;
		memory_row_store m_store;
		hb::shared::db::connection* m_read_connection = nullptr;
		hb::shared::db::connection m_unopened;
	};

#ifdef DEF_CLAUDE_TESTING
	// The self-test's backend: records what landed, and fails the calls its script names.
	class scripted_persistence_backend final : public persistence_backend
	{
	public:
		// One scripted failure: the Nth call of a kind (1-based, counted over the backend's life) fails so.
		enum class call
		{
			begin,
			execute,
			commit,
		};
		struct scripted_failure
		{
			call at = call::execute;
			std::size_t nth = 0;
			hb::shared::db::failure_kind kind = hb::shared::db::failure_kind::refused;
			int native_code = 0;
		};

		explicit scripted_persistence_backend(std::vector<scripted_failure> script);

		[[nodiscard]] bool open() override;
		void close() override;
		[[nodiscard]] bool begin() override;
		[[nodiscard]] bool execute(const write_op& op, bool replay) override;
		// All or nothing, as MySQL: a refused run is undone and uncounted, so the script's Nth statement is met
		// again when the worker presents the run one statement at a time.
		[[nodiscard]] bool execute_run(std::span<const write_op> run, bool replay) override;
		[[nodiscard]] bool commit() override;
		void rollback() override;
		[[nodiscard]] hb::shared::db::failure last_failure() const override;
		[[nodiscard]] persistence_completion run_read(const read_work& work) override;

		// Every statement that landed, in commit order: its table and the value of its first condition column.
		[[nodiscard]] const std::vector<std::string>& landed() const
		{
			return m_landed;
		}
		[[nodiscard]] std::size_t commits() const
		{
			return m_commits;
		}
		[[nodiscard]] std::size_t replayed_executes() const
		{
			return m_replayed_executes;
		}
		// Multi-row writes that were taken whole, and the statements they carried.
		[[nodiscard]] std::size_t runs() const
		{
			return m_runs;
		}
		[[nodiscard]] std::size_t run_statements() const
		{
			return m_run_statements;
		}
		// What committed, as rows a character load reads - on the worker thread, as a real read job would.
		[[nodiscard]] memory_row_store& store()
		{
			return m_store;
		}

	private:
		// True when the script fails this call; records the failure.
		[[nodiscard]] bool scripted_to_fail(call kind, std::size_t count);
		// The open transaction landed: its log entries and its rows.
		void land_pending();
		// The landed-log entry for one statement.
		[[nodiscard]] static std::string describe(const write_op& op);

		std::vector<scripted_failure> m_script;
		std::size_t m_begins = 0;
		std::size_t m_executes = 0;
		std::size_t m_commit_calls = 0;
		std::size_t m_commits = 0;
		std::size_t m_replayed_executes = 0;
		std::size_t m_runs = 0;
		std::size_t m_run_statements = 0;
		std::vector<std::string> m_pending;
		std::vector<std::string> m_landed;
		// The open transaction's statements, applied to the store when it commits.
		std::vector<write_op> m_pending_ops;
		memory_row_store m_store;
		hb::shared::db::failure m_failure;
		hb::shared::db::connection m_unopened;
	};
#endif

} // namespace hb::server
