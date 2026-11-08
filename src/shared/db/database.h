#pragma once

#include "shared/db/schemas.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace schemata
{
	class Model;
	class RowFilter;
	class RowView;
}

namespace schemata::driver
{
	class Connection;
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

	// A simple AND-combined equality condition set: where{{"name", name}, {"realm", 1}}. A NULL value matches no row
	// (SQL's `= NULL`). (Richer comparisons arrive when a system needs them.)
	using where = std::map<std::string, value>;

	// One integer column strictly below a bound, AND-combined with a read's where: less_than{"expires_at", now}. A NULL
	// cell never matches (SQL's `NULL < n`). Bound into the statement, so an index on the column serves it (HB-0605).
	struct less_than
	{
		std::string column;
		std::int64_t bound = 0;
	};

	// One integer column strictly above a bound, AND-combined with a count's where: greater_than{"id", 41} (HB-0886). A
	// NULL cell never matches. Bound into the statement, so an index whose columns end on it serves it.
	struct greater_than
	{
		std::string column;
		std::int64_t bound = 0;
	};

	// What select_grouped computes over a column (HB-0889). count_all is COUNT(*) and names no column.
	enum class aggregate_kind : std::uint8_t
	{
		sum,
		count,
		count_all,
		minimum,
		maximum,
	};

	// One aggregate of select_grouped: aggregate{aggregate_kind::sum, "quantity"}; column is empty for count_all.
	struct aggregate
	{
		aggregate_kind kind = aggregate_kind::count_all;
		std::string column;
	};

	// One column matching any of a list, AND-combined with a read's where: one_of{"id", {7, 9, 12}} - a whole list of
	// keys resolved in one statement (HB-0624). An empty list matches no row; a NULL in it matches nothing.
	struct one_of
	{
		std::string column;
		std::vector<value> values;
	};

	// One column set and matching NONE of a list, AND-combined with a write's where: not_one_of{"affix_id", {1, 2}}
	// reaches rows whose affix_id is neither NULL nor 1 nor 2 (HB-0840). An empty list reaches every row with the column
	// set; a NULL in the list is ignored (it never equals a stored value, and SQL's NOT IN would then match nothing).
	struct not_one_of
	{
		std::string column;
		std::vector<value> values;
	};

	// One column that must be NULL, AND-combined with a write's where: is_null{"character_id"} (HB-0886). The equality
	// where cannot say it (`= NULL` matches no row).
	struct is_null
	{
		std::string column;
	};

	// One column of a read's ORDER BY (HB-0897), mapped onto Schemata's OrderBy.
	struct order_term
	{
		std::string column;
		bool descending = false;
	};

	// A read's ORDER BY, first column first. Empty is the model table's primary key (the default).
	using row_order = std::vector<order_term>;

	// A bounded delete's batch (R47): at most `limit` rows (0 is refused), taken in `order` ascending, first column
	// first. Empty `order` is the primary key; otherwise it must end on the primary key, so which rows go is decided -
	// remove() refuses any other order (-1, logged).
	struct delete_batch
	{
		std::size_t limit = 0;
		std::vector<std::string> order;
	};

	// JOINS BY NAME (R49, HB-0635): two tables, each named with its schema, read in one statement. Each side's
	// columns come back as "<alias>.<column>", left side first; every filter, order and on_filter column is named that
	// way too. The alias is the table unless set (needed only when both sides are one table name).
	enum class join_kind
	{
		// Only the pairs `on` matches.
		inner,
		// Every left row; where no right row matched, every right cell is NULL.
		left,
	};

	struct join_table
	{
		std::string table;
		// The columns read, in order; empty is every column of the model's table (this view's schema only).
		std::vector<std::string> columns;
		// The schema the table is in; unset is the calling view's own.
		std::optional<schema_kind> schema;
		std::string alias;
	};

	// A left column equal to a right column, each a bare column of its own side.
	struct join_on
	{
		std::string left;
		std::string right;
	};

	struct join_spec
	{
		join_table left;
		join_table right;
		join_kind kind = join_kind::inner;
		// ANDed; empty is refused (a cross join).
		std::vector<join_on> on;
		// More of ON, ANDed after `on`. On a left join a right-side condition belongs HERE: in the read's `where` it runs
		// after the join and drops the left rows nothing matched.
		where on_filter;
		// Ascending, first column first; empty is each side's key, left first, when both sides are in the calling view's
		// schema. A join across schemas has no model to order by, so a limited one without order_by is refused.
		// The across-schemas path is unexercised by any verify (the --self-test boot is world-only): its first caller adds
		// a test that really runs it.
		std::vector<std::string> order_by;
	};

	// One row of a multi-row write: its values in the call's column order.
	using value_row = std::vector<value>;

	// What an upsert does to a row its key already holds.
	enum class existing_row
	{
		// Every column written that is not a key column takes the new value.
		overwrite,
		// The stored row stays as it is: an insert that is safe to replay.
		keep,
	};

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

	// ONE ROW WHILE IT IS BEING READ (database::for_each_row): the statement's current row, nothing copied. Tolerant, as
	// the driver reads: a NULL is 0 or empty (ask is_null). Valid only until the visitor returns.
	class live_row
	{
	public:
		// The live path: the driver's current row (database.cpp only).
		explicit live_row(const schemata::RowView& row)
			: m_row(&row)
		{
		}

		// The snapshot path (offline demo): row `row` of `rows`, held by reference, which must outlive this view.
		live_row(const row_set& rows, std::size_t row)
			: m_rows(&rows)
			, m_index(row)
		{
		}

		[[nodiscard]] std::size_t width() const;
		// The position of `name`, compared without regard to ASCII case; resolve it once, not per row.
		[[nodiscard]] std::optional<column_index> find_column(std::string_view name) const;

		[[nodiscard]] bool is_null(column_index column) const;
		[[nodiscard]] std::int64_t int64(column_index column) const;
		[[nodiscard]] double real(column_index column) const;
		// Views of the row as the driver holds it: copy what must outlive the visitor's return.
		[[nodiscard]] std::string_view text(column_index column) const;
		[[nodiscard]] std::span<const std::uint8_t> blob(column_index column) const;

	private:
		// Exactly one of the two sources is set: m_row (live) or m_rows + m_index (snapshot).
		const schemata::RowView* m_row = nullptr;
		const row_set* m_rows = nullptr;
		std::size_t m_index = 0;
	};

	// Called with each row of a for_each_row read, in order; false stops the read after that row.
	using row_visitor = std::function<bool(const live_row&)>;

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

		// What every counting call (insert, update, remove, count, max_of, ...) answers when it failed.
		static constexpr std::int64_t failed_call = -1;

		// The generated id of an insert that leaves an AUTO_INCREMENT key out (characters.id, player_items.guid); after
		// any other insert it is unspecified - test only for -1, which is failure.
		std::int64_t insert(const std::string& table, const fields& values);

		// Rows MATCHED (the connection sets CLIENT_FOUND_ROWS, so a row already holding the new values
		// still counts), or -1 on failure.
		std::int64_t update(const std::string& table, const fields& values, const where& condition);

		// The same update, held to the rows whose `excluded.column` is set and outside the list: `condition` AND column
		// IS NOT NULL AND column NOT IN (values). An empty list reaches every row with the column set (HB-0840: null
		// the affix ids no live affix holds).
		std::int64_t update(const std::string& table, const fields& values, const where& condition,
		                    const not_one_of& excluded);

		// The same update, held to the rows whose `unset.column` IS NULL: a compare-and-swap that claims a row once (HB-0886:
		// a ledger row takes its character; 0 = already taken).
		std::int64_t update(const std::string& table, const fields& values, const where& condition, const is_null& unset);

		// Rows deleted, or -1 on failure.
		std::int64_t remove(const std::string& table, const where& condition);

		// One bounded batch of a purge (R47): `condition` AND `range.column < range.bound`, at most batch.limit rows in
		// batch.order. Rows deleted - 0 once nothing matches, so loop until 0 - or -1 on failure.
		std::int64_t remove(const std::string& table, const where& condition, const less_than& range,
		                    const delete_batch& batch);

		// MULTI-ROW WRITES (db_off_tick C3/C4): cut into statements by Schemata (4,096 parameters each, kept prepared by
		// shape), all of them or none - in a transaction of the call's own, or under a savepoint inside an open guard.
		// Rows are consumed (move them in). Generated keys are not read back: rows carry their own.

		// Every row inserted, its values in `columns` order. Rows inserted, or -1 on failure.
		std::int64_t insert_many(const std::string& table, const std::vector<std::string>& columns,
		                         std::vector<value_row> rows);

		// Every row inserted, or - where its key already holds a row - overwritten or kept. `key_columns` empty is the
		// primary key, else the columns of one unique index. >= 0 is success (MySQL's own count, not a row count:
		// 1 a row inserted or left alone, 2 a row overwritten), -1 failure.
		std::int64_t upsert_many(const std::string& table, const std::vector<std::string>& columns,
		                         std::vector<value_row> rows, existing_row existing = existing_row::overwrite,
		                         const std::vector<std::string>& key_columns = {});

		// upsert_many for one row given as fields: one Execute a call once its statement is cached (HB-0245).
		std::int64_t upsert(const std::string& table, const fields& values,
		                    existing_row existing = existing_row::overwrite,
		                    const std::vector<std::string>& key_columns = {});

		// The read, as one row_set ordered by the model table's primary key. An empty columns list is every column of
		// the model's table, in the model's order: resolve each by name once. Empty on none or on failure (the log
		// says which).
		// A non-empty `order` (HB-0897) replaces the key order on every read below; the caller names a unique one.
		[[nodiscard]] row_set select_rows(const std::string& table, const std::vector<std::string>& columns,
		                                  const where& condition, int limit = 0, const row_order& order = {});

		// The same read handed to `visit` a row at a time, text and blobs as views (no copy). Rows visited, or -1 on
		// failure - an exception out of `visit` included.
		std::int64_t for_each_row(const std::string& table, const std::vector<std::string>& columns,
		                          const where& condition, const row_visitor& visit, int limit = 0,
		                          const row_order& order = {});

		// The two reads with a range besides the equalities: `condition` AND `range.column < range.bound`.
		[[nodiscard]] row_set select_rows(const std::string& table, const std::vector<std::string>& columns,
		                                  const where& condition, const less_than& range, int limit = 0,
		                                  const row_order& order = {});
		std::int64_t for_each_row(const std::string& table, const std::vector<std::string>& columns,
		                          const where& condition, const less_than& range, const row_visitor& visit,
		                          int limit = 0, const row_order& order = {});

		// The two reads with an IN list besides the equalities: `condition` AND `list.column IN (list.values)`.
		[[nodiscard]] row_set select_rows(const std::string& table, const std::vector<std::string>& columns,
		                                  const where& condition, const one_of& list, int limit = 0,
		                                  const row_order& order = {});
		std::int64_t for_each_row(const std::string& table, const std::vector<std::string>& columns,
		                          const where& condition, const one_of& list, const row_visitor& visit,
		                          int limit = 0, const row_order& order = {});

		// The join's rows `condition` matches (its columns named "<alias>.<column>"), one statement. Cells are typed by
		// the model on a side in this view's schema, otherwise by Schemata. Empty on none or on failure (logged).
		[[nodiscard]] row_set select_rows(const join_spec& join, const where& condition, int limit = 0);

		// Grouped aggregates over the rows `condition` matches, one statement (HB-0889). Cells are the group columns, then
		// the aggregates, in the order given; an integer SUM is int64; rows come ordered by the group columns. Columns are
		// named as Schemata names them ("SUM(quantity)", "COUNT(*)"). Empty on none or on failure (logged).
		[[nodiscard]] row_set select_grouped(const std::string& table, const std::vector<std::string>& group_columns,
		                                     const std::vector<aggregate>& aggregates, const where& condition);

		[[nodiscard]] std::int64_t count(const std::string& table, const where& condition);
		// The rows `condition` AND `range.column > range.bound` matches, one statement; -1 on failure.
		[[nodiscard]] std::int64_t count(const std::string& table, const where& condition, const greater_than& range);

		// SELECT MAX over an integer column, for a server numbering new rows from MAX + 1 at boot (db_off_tick C6, Q5): 0
		// when the table is empty (keys start at 1), -1 on failure.
		[[nodiscard]] std::int64_t max_of(const std::string& table, const std::string& column);
		// The same over the rows `condition` matches (HB-0886: an account's newest admitted login): 0 when none match.
		[[nodiscard]] std::int64_t max_of(const std::string& table, const std::string& column, const where& condition);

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
		// Every call's frame: the owning-thread check, the live connection, then `call(live)`; `failed` after logging
		// "<action> <subject> failed" and recording why. Defined in database.cpp, its only user.
		template <class result, class work>
		[[nodiscard]] result attempt(std::string_view action, std::string_view subject, bool writing, result failed,
		                             const work& call);

		// The reads' one statement: `filter`'s rows of `columns`, key-ordered, each handed to `visit`. Rows read.
		template <class visitor>
		std::int64_t read(schemata::driver::Connection& live, const std::string& table,
		                  const std::vector<std::string>& columns, const schemata::RowFilter& filter, int limit,
		                  const row_order& order, const visitor& visit);

		// select_rows' body over a built filter, shared by its two forms.
		[[nodiscard]] row_set select_filtered(const std::string& table, const std::vector<std::string>& columns,
		                                      const schemata::RowFilter& filter, int limit, const row_order& order);

		// for_each_row's body over a built filter, shared by its two forms.
		std::int64_t for_each_filtered(const std::string& table, const std::vector<std::string>& columns,
		                               const schemata::RowFilter& filter, const row_visitor& visit, int limit,
		                               const row_order& order);

		connection& m_owner;
		schema_kind m_kind = schema_kind::world;
		const schemata::Model& m_model;
	};

} // namespace hb::shared::db
