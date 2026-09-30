#pragma once

#include "shared/db/schemas.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace schemata
{
	class Model;
}

namespace schemata::driver
{
	class CachedStatement;
	class Statement;
}

namespace hb::shared::db
{

	class connection;

	// One value in a row or a bound parameter. Blobs are byte vectors.
	using value = std::variant<std::nullptr_t, std::int64_t, double, std::string, std::vector<std::uint8_t>>;

	// Field name -> value, used for inserts/updates. `row` is the same shape for a caller that keeps rows by
	// name itself (the server's scripted store); the facade reads rows as a row_set.
	using fields = std::map<std::string, value>;
	using row = std::map<std::string, value>;

	// A simple AND-combined equality condition set: where{{"name", name}, {"realm", 1}}.
	// (Richer comparisons arrive when a system needs them.)
	using where = std::map<std::string, value>;

	// A table, column or schema name as MySQL SQL text: the one quoting of an identifier the facade and hb_schema share.
	[[nodiscard]] std::string quote_name(std::string_view name);

	// A column's position in row_set::columns(). With an explicit column list it is the list's own position;
	// after a SELECT * it is resolved by name once (row_set::column / find_column), before the rows are read.
	using column_index = std::size_t;

	// ROWS AS A TABLE, NOT AS MAPS (db_off_tick C9): column names once, every row's cells in one flat vector, so a cell
	// read is an index. database::select_rows fills one; a self-test may build one by hand.
	class row_set
	{
	public:
		// One row: a view into its set, valid while the set lives and is not appended to.
		class row_view
		{
		public:
			// STRICT readers, for character data (cell_readers.h has the tolerant ones and the split): a NULL or
			// a cell of another type throws std::bad_variant_access, a column past the row std::out_of_range.
			[[nodiscard]] std::int64_t int64(column_index column) const
			{
				return std::get<std::int64_t>(cell(column));
			}

			[[nodiscard]] double real(column_index column) const
			{
				return std::get<double>(cell(column));
			}

			[[nodiscard]] const std::string& text(column_index column) const
			{
				return std::get<std::string>(cell(column));
			}

			[[nodiscard]] const std::vector<std::uint8_t>& blob(column_index column) const
			{
				return std::get<std::vector<std::uint8_t>>(cell(column));
			}

			[[nodiscard]] bool is_null(column_index column) const
			{
				return std::holds_alternative<std::nullptr_t>(cell(column));
			}

			[[nodiscard]] const value& cell(column_index column) const
			{
				if (column >= m_width)
				{
					throw std::out_of_range("row_set: column index past the row");
				}
				return m_first[column];
			}

			[[nodiscard]] std::size_t width() const
			{
				return m_width;
			}

		private:
			friend class row_set;

			row_view(const value* first, std::size_t width)
				: m_first(first)
				, m_width(width)
			{
			}

			const value* m_first = nullptr;
			std::size_t m_width = 0;
		};

		// Walks the rows in order, yielding a row_view each.
		class iterator
		{
		public:
			using iterator_category = std::forward_iterator_tag;
			using value_type = row_view;
			using difference_type = std::ptrdiff_t;

			iterator() = default;

			[[nodiscard]] row_view operator*() const
			{
				return (*m_set)[m_row];
			}

			iterator& operator++()
			{
				++m_row;
				return *this;
			}

			iterator operator++(int)
			{
				iterator before = *this;
				++m_row;
				return before;
			}

			[[nodiscard]] bool operator==(const iterator& other) const = default;

		private:
			friend class row_set;

			iterator(const row_set& set, std::size_t row)
				: m_set(&set)
				, m_row(row)
			{
			}

			const row_set* m_set = nullptr;
			std::size_t m_row = 0;
		};

		row_set() = default;

		explicit row_set(std::vector<std::string> columns)
			: m_columns(std::move(columns))
		{
		}

		// Adds one row, its cells in column order; std::invalid_argument when the count is not the width.
		void append(std::vector<value> cells)
		{
			if (cells.size() != m_columns.size())
			{
				throw std::invalid_argument("row_set: a row's cell count is not the column count");
			}
			m_cells.insert(m_cells.end(), std::make_move_iterator(cells.begin()), std::make_move_iterator(cells.end()));
			++m_row_count;
		}

		[[nodiscard]] const std::vector<std::string>& columns() const
		{
			return m_columns;
		}

		// The position of `name`, or nullopt when the set has no such column (the tolerant readers take this).
		[[nodiscard]] std::optional<column_index> find_column(std::string_view name) const
		{
			for (column_index at = 0; at < m_columns.size(); ++at)
			{
				if (m_columns[at] == name)
				{
					return at;
				}
			}
			return std::nullopt;
		}

		// The position of `name`; std::out_of_range naming it when the set has no such column (strict).
		[[nodiscard]] column_index column(std::string_view name) const
		{
			const std::optional<column_index> found = find_column(name);
			if (!found)
			{
				throw std::out_of_range("row_set: no column " + std::string(name));
			}
			return *found;
		}

		[[nodiscard]] std::size_t size() const
		{
			return m_row_count;
		}

		[[nodiscard]] bool empty() const
		{
			return m_row_count == 0;
		}

		// Row `row`; std::out_of_range past the last.
		[[nodiscard]] row_view operator[](std::size_t row) const
		{
			if (row >= m_row_count)
			{
				throw std::out_of_range("row_set: row index past the set");
			}
			return row_view(m_cells.data() + row * m_columns.size(), m_columns.size());
		}

		[[nodiscard]] iterator begin() const
		{
			return iterator(*this, 0);
		}

		[[nodiscard]] iterator end() const
		{
			return iterator(*this, m_row_count);
		}

	private:
		// database::select_rows fills the cells in place, a row at a time, without a vector per row.
		friend class database;

		std::vector<std::string> m_columns;
		std::vector<value> m_cells;
		std::size_t m_row_count = 0;
	};

	// WHY A CALL FAILED (db_off_tick C5), for a caller with a retry policy - the persistence worker. Additive:
	// every call still returns -1 / empty / false exactly as before, and this says which failure it was.
	enum class failure_kind
	{
		// The call succeeded.
		none,

		// There was no live connection, or it was lost before the work was committed: nothing of it
		// landed (a transaction dies with its session). Retry once the connection is back.
		connection_lost,

		// A COMMIT whose reply never came, or a transaction the server ended in a way nobody can tell:
		// the work may or may not have landed. Retry only work that is safe to apply twice.
		commit_unknown,

		// The server refused a statement for a reason that retrying cannot cure: a constraint or foreign
		// key, a statement it will not run, a value it cannot convert. On a guard, roll back.
		refused,

		// A deadlock or a lock-wait timeout: the statement - under a guard, the whole transaction - did
		// not happen and may be retried unchanged.
		retryable,

		// The facade refused before anything was sent: closed, a nested transaction, a value it cannot
		// bind (NaN). A bug in the caller, not a database state.
		invalid,
	};

	// The most recent failure on a connection (connection::last_failure). native_code is the engine's error
	// number when there was one, else 0; message is what the log line said.
	struct failure
	{
		failure_kind kind = failure_kind::none;
		int native_code = 0;
		std::string message;
	};

	// The kind's name for a log line: "connection_lost", ...
	[[nodiscard]] std::string_view failure_kind_name(failure_kind kind);

	// The legacy chain's history table, in every schema: WRITTEN ONLY BY hb_schema, a historical record (one synthetic
	// baseline row), not a live ledger (.claude/docs/versioning/database_versioning.md).
	inline constexpr std::string_view migration_table = "schema_migrations";

	// The description carried by that one synthetic row: this schema was built from the model rather
	// than by replaying the chain, and the version beside it is the legacy version that model reproduces.
	inline constexpr std::string_view baseline_description = "code_first_baseline";

	// One row of the migration table.
	struct applied_migration
	{
		// The legacy schema version (the NNNN of the last chain file this model reproduces).
		int version = 0;

		// The hand-assigned release current when the row was written
		// (.claude/docs/versioning/release_versioning.md).
		std::string release_version;

		// baseline_description on the synthetic row.
		std::string description;

		// 16 lowercase hex digits, FNV-1a 64 of the MODEL's fingerprint the schema was built to.
		std::string checksum;

		// Unix seconds, UTC.
		std::int64_t applied_at = 0;

		// What wrote it, e.g. "0.1.2-alpha:DEV.40648+50811" - the SQL release current at the time plus the
		// Build ID of the binary (.claude/docs/versioning/).
		std::string applied_by_build;

		// True on the synthetic row: its version is real, its clock and build are not facts about an
		// application of that version.
		bool backfilled = false;
	};

	// A VIEW OF ONE SCHEMA on one connection, the access layer every call site speaks: no SQL outside it
	// (.claude/design/decisions/server-data.md). Made only by connection::attach; failures keep the -1 / empty contract.
	class database
	{
	public:
		// Only connection can make one of these, so only connection::attach can make a view.
		class attach_key
		{
			friend class connection;
			attach_key() = default;
		};

		database(attach_key key, connection& owner, schema_kind kind, const schemata::Model& model);

		database(const database&) = delete;
		database& operator=(const database&) = delete;

		// The generated id of an insert that leaves an AUTO_INCREMENT key out (characters.id, player_items.guid); after
		// any other insert it is unspecified - test only for -1, which is failure.
		std::int64_t insert(const std::string& table, const fields& values);

		// Rows MATCHED (the connection sets CLIENT_FOUND_ROWS, so a row already holding the new values
		// still counts), or -1 on failure.
		std::int64_t update(const std::string& table, const fields& values, const where& condition);

		// Rows deleted, or -1 on failure.
		std::int64_t remove(const std::string& table, const where& condition);

		// The read, as one row_set ordered by the model table's primary key. An empty columns list selects *: resolve
		// each column by name once. Empty on none or on failure (the log says which).
		[[nodiscard]] row_set select_rows(const std::string& table, const std::vector<std::string>& columns,
		                                  const where& condition, int limit = 0);

		[[nodiscard]] std::int64_t count(const std::string& table, const where& condition);

		// SELECT MAX over an integer column, for a server numbering new rows from MAX + 1 at boot (db_off_tick C6, Q5): 0
		// when the table is empty (keys start at 1), -1 on failure.
		[[nodiscard]] std::int64_t max_of(const std::string& table, const std::string& column);

		// The legacy .sql chain as this schema records it, oldest first: on a schema built from the model,
		// the one synthetic baseline row (see migration_table). The wrong thing to gate new behaviour on.
		[[nodiscard]] std::vector<applied_migration> migration_history();

		// The data migrations this schema records as completely applied, as their ids (e.g. "0004_seed_world_content"),
		// in id order: what a caller gates on. Empty when the history cannot be read (logged).
		[[nodiscard]] std::vector<std::string> applied_data_migrations() const;

		// Attached and the connection is open.
		[[nodiscard]] bool is_open() const;

		[[nodiscard]] schema_kind kind() const
		{
			return m_kind;
		}

		[[nodiscard]] const std::string& schema_name() const;

		// Why the most recent call on this view's connection failed (connection::last_failure).
		[[nodiscard]] const failure& last_failure() const;

		// RAII transaction on this view's CONNECTION: one guard per connection spans all three schemas, a second is
		// refused; a failed begin refuses every call until the guard goes. Without commit() it rolls back.
		class transaction
		{
		public:
			explicit transaction(database& owner);
			~transaction();

			transaction(const transaction&) = delete;
			transaction& operator=(const transaction&) = delete;

			[[nodiscard]] bool commit();

		private:
			database& m_owner;
			// This guard holds the connection's slot: its transaction is open, or its begin failed.
			bool m_holds_slot = false;
			bool m_open = false;
		};

	private:
		// `<schema>`.`<table>`, quoted for MySQL.
		[[nodiscard]] std::string qualified(const std::string& table) const;

		// A statement for `sql` from the live connection's statement cache (one Prepare per SQL text, then
		// only Executes), or an empty one after logging why not. Given back to the cache when it goes.
		[[nodiscard]] schemata::driver::CachedStatement prepare(const std::string& sql);

		// Binds every field of the maps to `statement`, in order; false after logging and recording the
		// failure (invalid: nothing was sent). Defined in database.cpp, its only user.
		template <class... maps>
		[[nodiscard]] bool bind(schemata::driver::Statement& statement, const std::string& table,
		                        const maps&... values);

		// select_rows' SELECT prepared and bound, and each result column's name and model type, resolved once
		// per call. Defined in database.cpp (it holds schemata types).
		struct prepared_read;
		[[nodiscard]] prepared_read prepare_read(const std::string& table, const std::vector<std::string>& columns,
		                                         const where& condition, int limit);

		connection& m_owner;
		schema_kind m_kind = schema_kind::world;
		const schemata::Model& m_model;
	};

} // namespace hb::shared::db
