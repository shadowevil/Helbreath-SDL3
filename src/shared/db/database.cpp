#include "shared/db/database.h"

#include "shared/db/connection.h"
#include "shared/util/log.h"

#include <schemata/core/identifier.h>
#include <schemata/core/value.h>
#include <schemata/driver/driver.h>
#include <schemata/model/model.h>
#include <schemata/query/bulk.h>
#include <schemata/query/rows.h>
#include <schemata/schema/migrate.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <format>
#include <type_traits>
#include <utility>

namespace hb::shared::db
{
	std::string quote_name(std::string_view name)
	{
		constexpr schemata::Dialect dialect = schemata::Dialect::mysql;
		return schemata::quote_identifier(name, dialect);
	}

	// Helpers over schemata types the header only forward-declares: no class owns them.
	namespace
	{
		// The facade's value as schemata's; a text value handed over by move is not copied.
		schemata::Value to_schemata_value(value bound)
		{
			return std::visit(
				[](auto&& held) -> schemata::Value
				{
					using held_type = std::decay_t<decltype(held)>;
					if constexpr (std::is_same_v<held_type, std::vector<std::uint8_t>>)
					{
						const auto* first = reinterpret_cast<const std::byte*>(held.data());
						return schemata::Value(schemata::Blob(first, first + held.size()));
					}
					else
					{
						return schemata::Value(std::move(held));
					}
				},
				std::move(bound));
		}

		std::vector<std::vector<schemata::Value>> to_schemata_rows(std::vector<value_row> rows)
		{
			std::vector<std::vector<schemata::Value>> bound;
			bound.reserve(rows.size());
			for (value_row& row : rows)
			{
				std::vector<schemata::Value>& cells = bound.emplace_back();
				cells.reserve(row.size());
				for (value& cell : row)
				{
					cells.push_back(to_schemata_value(std::move(cell)));
				}
			}
			return bound;
		}

		// A value Schemata typed (max_of, a column of a type the models do not use), in the facade's value.
		value to_facade_value(const schemata::Value& cell)
		{
			return std::visit(
				[](const auto& held) -> value
				{
					using held_type = std::decay_t<decltype(held)>;
					if constexpr (std::is_same_v<held_type, std::monostate>)
					{
						return nullptr;
					}
					else if constexpr (std::is_same_v<held_type, bool> || std::is_same_v<held_type, std::uint64_t>)
					{
						return static_cast<std::int64_t>(held);
					}
					else if constexpr (std::is_same_v<held_type, schemata::Blob>)
					{
						const auto* first = reinterpret_cast<const std::uint8_t*>(held.data());
						return std::vector<std::uint8_t>(first, first + held.size());
					}
					else
					{
						return held;
					}
				},
				cell.storage());
		}

		std::span<const std::uint8_t> as_bytes(std::span<const std::byte> bytes)
		{
			return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
		}

		// One cell of the row being read, built in place at the end of `cells`: copied ONCE out of the driver's row for
		// the models' four types (text and blobs through their views); any other column is typed by Schemata.
		void append_cell(std::vector<value>& cells, const schemata::RowView& row, std::size_t column,
		                 const schemata::Column* declared)
		{
			if (row.is_null(column))
			{
				cells.emplace_back(nullptr);
				return;
			}
			if (declared == nullptr)
			{
				cells.push_back(to_facade_value(row.get_value(column)));
				return;
			}
			switch (declared->type)
			{
			case schemata::ColumnType::int64:
				cells.emplace_back(row.get_int64(column));
				return;
			case schemata::ColumnType::real:
				cells.emplace_back(row.get_double(column));
				return;
			case schemata::ColumnType::text:
				cells.emplace_back(std::in_place_type<std::string>, row.get_text(column));
				return;
			case schemata::ColumnType::blob:
			{
				const std::span<const std::uint8_t> bytes = as_bytes(row.get_blob(column));
				cells.emplace_back(std::in_place_type<std::vector<std::uint8_t>>, bytes.begin(), bytes.end());
				return;
			}
			default:
				cells.push_back(to_facade_value(row.get_value(column)));
				return;
			}
		}

		// The columns a read answers, in order: those asked for, or every column of the model's table.
		std::vector<std::string> read_columns(const schemata::Table* modelled, const std::vector<std::string>& asked)
		{
			if (!asked.empty() || modelled == nullptr)
			{
				return asked;
			}
			std::vector<std::string> names;
			names.reserve(modelled->columns.size());
			for (const schemata::Column& column : modelled->columns)
			{
				names.push_back(column.name);
			}
			return names;
		}

		// The model's column behind each name, resolved once per read; nullptr where the model has none.
		std::vector<const schemata::Column*> declared_columns(const schemata::Table* modelled,
		                                                      const std::vector<std::string>& names)
		{
			std::vector<const schemata::Column*> declared;
			declared.reserve(names.size());
			for (const std::string& name : names)
			{
				declared.push_back(modelled != nullptr ? modelled->find_column(name) : nullptr);
			}
			return declared;
		}

		// One side of a join as Schemata's, aimed at `schema`. Its columns are resolved here (empty is the model's), so
		// a modelled side keeps its columns on the model-less path too; each is appended to `names` as "<alias>.<column>"
		// and its model column (or nullptr) to `declared`.
		schemata::JoinTable resolve_side(const join_table& asked, const std::string& schema, const schemata::Table* modelled,
		                                 std::vector<std::string>& names, std::vector<const schemata::Column*>& declared)
		{
			schemata::JoinTable aimed;
			aimed.target.schema = schema;
			aimed.table = asked.table;
			aimed.columns = read_columns(modelled, asked.columns);
			aimed.alias = asked.alias;
			const std::string& alias = asked.alias.empty() ? asked.table : asked.alias;
			for (const std::string& column : aimed.columns)
			{
				names.push_back(std::format("{}.{}", alias, column));
			}
			const std::vector<const schemata::Column*> typed = declared_columns(modelled, aimed.columns);
			declared.insert(declared.end(), typed.begin(), typed.end());
			return aimed;
		}

		// The rows a condition names. No condition is every row to a read; a NULL value matches no row, as `= NULL`.
		schemata::RowFilter matching(const where& condition)
		{
			schemata::RowFilter filter;
			for (const auto& [column, bound] : condition)
			{
				if (std::holds_alternative<std::nullptr_t>(bound))
				{
					return !schemata::where::all();
				}
				filter = filter && schemata::where::eq(column, to_schemata_value(bound));
			}
			return filter;
		}

		// The equalities and the range, as one filter: Schemata binds `column < bound` into the statement.
		schemata::RowFilter matching(const where& condition, const less_than& range)
		{
			return matching(condition) && schemata::where::lt(range.column, range.bound);
		}

		// The equalities and the IN list, as one filter; an empty list matches no row rather than reaching Schemata.
		schemata::RowFilter matching(const where& condition, const one_of& list)
		{
			if (list.values.empty())
			{
				return !schemata::where::all();
			}
			std::vector<schemata::Value> bound;
			bound.reserve(list.values.size());
			for (const value& held : list.values)
			{
				bound.push_back(to_schemata_value(held));
			}
			return matching(condition) && schemata::where::in(list.column, std::move(bound));
		}

		// The one ASCII case rule for column names, as the live RowView lookup applies it.
		bool equal_ignoring_ascii_case(std::string_view left, std::string_view right)
		{
			return std::ranges::equal(left, right, [](char a, char b)
			                          { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
		}

		// The rows a write reaches: no condition is every row, which Schemata has a write say outright.
		schemata::RowFilter reaching(const where& condition)
		{
			if (condition.empty())
			{
				return schemata::where::all();
			}
			return matching(condition);
		}

		// The rows a write reaches past the equalities: the column set and outside the list. An empty list is the column
		// set at all (Schemata writes `IN ()` as 1 = 0, so its negation is every row); a NULL in the list is dropped, since
		// `NOT IN (..., NULL)` is unknown for every row and would reach none.
		schemata::RowFilter reaching(const where& condition, const not_one_of& excluded)
		{
			schemata::RowFilter outside = schemata::where::is_not_null(excluded.column);
			std::vector<schemata::Value> bound;
			bound.reserve(excluded.values.size());
			for (const value& held : excluded.values)
			{
				if (!std::holds_alternative<std::nullptr_t>(held))
				{
					bound.push_back(to_schemata_value(held));
				}
			}
			if (!bound.empty())
			{
				outside = outside && !schemata::where::in(excluded.column, std::move(bound));
			}
			if (condition.empty())
			{
				return outside;
			}
			return matching(condition) && outside;
		}

		// A write's SET list, in the facade's field order.
		schemata::ColumnValues column_values(const fields& values)
		{
			schemata::ColumnValues set;
			set.reserve(values.size());
			for (const auto& [name, held] : values)
			{
				set.emplace_back(name, to_schemata_value(held));
			}
			return set;
		}

		// A call's options aimed at one schema by name: the session's default schema is never switched.
		template <class options>
		options aimed_at(const std::string& schema)
		{
			options aimed;
			aimed.schema = schema;
			return aimed;
		}

		// True when the last columns of `order` are exactly the modelled table's primary key, so a batch's rows are
		// decided. An unmodelled table has no key to check against and is refused.
		bool ends_on_primary_key(const schemata::Table* modelled, const std::vector<std::string>& order)
		{
			if (modelled == nullptr)
			{
				return false;
			}
			std::vector<std::string> key;
			for (const schemata::Column& column : modelled->columns)
			{
				if (column.primary_key)
				{
					key.push_back(column.name);
				}
			}
			if (key.empty() || order.size() < key.size())
			{
				return false;
			}
			std::vector<std::string> tail(order.end() - static_cast<std::ptrdiff_t>(key.size()), order.end());
			std::ranges::sort(tail);
			std::ranges::sort(key);
			return tail == key;
		}
	} // namespace

	std::size_t live_row::width() const
	{
		if (m_row == nullptr)
		{
			return (*m_rows)[m_index].width();
		}
		return m_row->size();
	}

	std::optional<column_index> live_row::find_column(std::string_view name) const
	{
		if (m_row == nullptr)
		{
			const std::vector<std::string>& names = m_rows->columns();
			for (column_index at = 0; at < names.size(); ++at)
			{
				if (equal_ignoring_ascii_case(names[at], name))
				{
					return at;
				}
			}
			return std::nullopt;
		}
		return m_row->column_index(name);
	}

	bool live_row::is_null(column_index column) const
	{
		if (m_row == nullptr)
		{
			return (*m_rows)[m_index].is_null(column);
		}
		return m_row->is_null(column);
	}

	std::int64_t live_row::int64(column_index column) const
	{
		if (m_row == nullptr)
		{
			const value& cell = (*m_rows)[m_index].cell(column);
			if (std::holds_alternative<std::nullptr_t>(cell))
			{
				return 0;
			}
			return std::get<std::int64_t>(cell);
		}
		return m_row->get_int64(column);
	}

	double live_row::real(column_index column) const
	{
		if (m_row == nullptr)
		{
			const value& cell = (*m_rows)[m_index].cell(column);
			if (std::holds_alternative<std::nullptr_t>(cell))
			{
				return 0.0;
			}
			if (const std::int64_t* whole = std::get_if<std::int64_t>(&cell))
			{
				return static_cast<double>(*whole);
			}
			return std::get<double>(cell);
		}
		return m_row->get_double(column);
	}

	std::string_view live_row::text(column_index column) const
	{
		if (m_row == nullptr)
		{
			const value& cell = (*m_rows)[m_index].cell(column);
			if (std::holds_alternative<std::nullptr_t>(cell))
			{
				return {};
			}
			return std::get<std::string>(cell);
		}
		return m_row->get_text(column);
	}

	std::span<const std::uint8_t> live_row::blob(column_index column) const
	{
		if (m_row == nullptr)
		{
			const value& cell = (*m_rows)[m_index].cell(column);
			if (std::holds_alternative<std::nullptr_t>(cell))
			{
				return {};
			}
			return std::get<std::vector<std::uint8_t>>(cell);
		}
		return as_bytes(m_row->get_blob(column));
	}

	database::database(attach_key, connection& owner, schema_kind kind, const schemata::Model& model)
		: m_owner(owner)
		, m_kind(kind)
		, m_model(model)
	{
	}

	const std::string& database::schema_name() const
	{
		return m_owner.schema_name(m_kind);
	}

	bool database::is_open() const
	{
		return m_owner.is_open() && m_owner.attached(m_kind);
	}

	const failure& database::last_failure() const
	{
		return m_owner.last_failure();
	}

	template <class result, class work>
	result database::attempt(std::string_view action, std::string_view subject, bool writing, result failed,
	                         const work& call)
	{
		m_owner.begin_call();
		schemata::driver::Connection* live = m_owner.usable();
		if (live == nullptr)
		{
			log::error("{}: no usable database connection", schema_name());
			return failed;
		}
		try
		{
			return call(*live);
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure,
			                     writing ? connection::failure_point::writing : connection::failure_point::reading);
			log::error("{}: {} {} failed: {}", schema_name(), action, subject, failure.what());
			return failed;
		}
	}

	std::int64_t database::insert(const std::string& table, const fields& values)
	{
		return attempt("insert into", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			std::vector<std::string> columns;
			std::vector<schemata::Value> bound;
			columns.reserve(values.size());
			bound.reserve(values.size());
			for (const auto& [name, held] : values)
			{
				columns.push_back(name);
				bound.push_back(to_schemata_value(held));
			}
			// A table with no generated key answers 0, as the engine's own insert id does.
			constexpr std::int64_t no_generated_key = 0;
			return schemata::insert_row(live, m_model, table, columns, bound,
			                            aimed_at<schemata::TableTarget>(schema_name()))
				.value_or(no_generated_key);
		});
	}

	std::int64_t database::update(const std::string& table, const fields& values, const where& condition)
	{
		return attempt("update", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			return schemata::update_rows(live, m_model, table, column_values(values), reaching(condition),
			                             aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::update(const std::string& table, const fields& values, const where& condition,
	                              const not_one_of& excluded)
	{
		return attempt("update", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			return schemata::update_rows(live, m_model, table, column_values(values), reaching(condition, excluded),
			                             aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::update(const std::string& table, const fields& values, const where& condition,
	                              const is_null& unset)
	{
		return attempt("update", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			return schemata::update_rows(live, m_model, table, column_values(values),
			                             matching(condition) && schemata::where::is_null(unset.column),
			                             aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::remove(const std::string& table, const where& condition)
	{
		return attempt("delete from", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			return schemata::delete_rows(live, m_model, table, reaching(condition),
			                             aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::remove(const std::string& table, const where& condition, const less_than& range,
	                             const delete_batch& batch)
	{
		if (!batch.order.empty() && !ends_on_primary_key(m_model.find_table(table), batch.order))
		{
			log::error("{}: bounded delete from {} refused: its order must end on the primary key", schema_name(),
			           table);
			return failed_call;
		}
		return attempt("bounded delete from", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			std::vector<schemata::OrderBy> order;
			order.reserve(batch.order.size());
			for (const std::string& column : batch.order)
			{
				order.push_back(schemata::OrderBy::asc(column));
			}
			const schemata::DeleteLimit limit{batch.limit, std::move(order)};
			return schemata::delete_rows(live, m_model, table, matching(condition, range), limit,
			                             aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::insert_many(const std::string& table, const std::vector<std::string>& columns,
	                                   std::vector<value_row> rows)
	{
		return attempt("insert into", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			const schemata::BulkOptions options = aimed_at<schemata::BulkOptions>(schema_name());
			return schemata::insert_rows(live, m_model, table, columns, to_schemata_rows(std::move(rows)), options);
		});
	}

	std::int64_t database::upsert_many(const std::string& table, const std::vector<std::string>& columns,
	                                   std::vector<value_row> rows, existing_row existing,
	                                   const std::vector<std::string>& key_columns)
	{
		return attempt("upsert into", table, true, failed_call, [&](schemata::driver::Connection& live)
		{
			schemata::BulkOptions options = aimed_at<schemata::BulkOptions>(schema_name());
			options.key_columns = key_columns;
			if (existing == existing_row::keep)
			{
				// An empty list, not an unset one: nothing of a stored row is overwritten.
				options.update_columns.emplace();
			}
			return schemata::upsert_rows(live, m_model, table, columns, to_schemata_rows(std::move(rows)), options);
		});
	}

	std::int64_t database::upsert(const std::string& table, const fields& values, existing_row existing,
	                              const std::vector<std::string>& key_columns)
	{
		std::vector<std::string> columns;
		value_row row;
		columns.reserve(values.size());
		row.reserve(values.size());
		for (const auto& [name, held] : values)
		{
			columns.push_back(name);
			row.push_back(held);
		}
		std::vector<value_row> rows;
		rows.push_back(std::move(row));
		return upsert_many(table, columns, std::move(rows), existing, key_columns);
	}

	template <class visitor>
	std::int64_t database::read(schemata::driver::Connection& live, const std::string& table,
	                            const std::vector<std::string>& columns, const schemata::RowFilter& filter, int limit,
	                            const row_order& order, const visitor& visit)
	{
		schemata::ReadOptions options = aimed_at<schemata::ReadOptions>(schema_name());
		if (limit > 0)
		{
			options.limit = static_cast<std::size_t>(limit);
		}
		options.order_by.reserve(order.size());
		for (const order_term& term : order)
		{
			options.order_by.push_back(term.descending ? schemata::OrderBy::desc(term.column)
			                                           : schemata::OrderBy::asc(term.column));
		}
		// No order named: Schemata reads a table the model holds by its primary key.
		return schemata::for_each_row(live, m_model, table, columns, filter, options, visit);
	}

	row_set database::select_filtered(const std::string& table, const std::vector<std::string>& columns,
	                                  const schemata::RowFilter& filter, int limit, const row_order& order)
	{
		return attempt("select from", table, false, row_set{}, [&](schemata::driver::Connection& live)
		{
			const schemata::Table* modelled = m_model.find_table(table);
			if (modelled == nullptr)
			{
				log::warning("{}: {} is not in the model - read in no particular order, typed by the server",
				             schema_name(), table);
			}
			row_set results(read_columns(modelled, columns));
			const std::vector<const schemata::Column*> declared = declared_columns(modelled, results.columns());
			read(live, table, columns, filter, limit, order, [&](const schemata::RowView& row)
			{
				for (std::size_t column = 0; column < declared.size(); ++column)
				{
					append_cell(results.m_cells, row, column, declared[column]);
				}
				++results.m_row_count;
			});
			return results;
		});
	}

	std::int64_t database::for_each_filtered(const std::string& table, const std::vector<std::string>& columns,
	                                         const schemata::RowFilter& filter, const row_visitor& visit, int limit,
	                                         const row_order& order)
	{
		return attempt("select from", table, false, failed_call, [&](schemata::driver::Connection& live)
		{
			return read(live, table, columns, filter, limit, order, [&](const schemata::RowView& row)
			{
				return visit(live_row(row));
			});
		});
	}

	row_set database::select_rows(const std::string& table, const std::vector<std::string>& columns,
	                              const where& condition, int limit, const row_order& order)
	{
		return select_filtered(table, columns, matching(condition), limit, order);
	}

	row_set database::select_rows(const std::string& table, const std::vector<std::string>& columns,
	                              const where& condition, const less_than& range, int limit, const row_order& order)
	{
		return select_filtered(table, columns, matching(condition, range), limit, order);
	}

	std::int64_t database::for_each_row(const std::string& table, const std::vector<std::string>& columns,
	                                    const where& condition, const row_visitor& visit, int limit,
	                                    const row_order& order)
	{
		return for_each_filtered(table, columns, matching(condition), visit, limit, order);
	}

	std::int64_t database::for_each_row(const std::string& table, const std::vector<std::string>& columns,
	                                    const where& condition, const less_than& range, const row_visitor& visit,
	                                    int limit, const row_order& order)
	{
		return for_each_filtered(table, columns, matching(condition, range), visit, limit, order);
	}

	row_set database::select_rows(const std::string& table, const std::vector<std::string>& columns,
	                              const where& condition, const one_of& list, int limit, const row_order& order)
	{
		return select_filtered(table, columns, matching(condition, list), limit, order);
	}

	std::int64_t database::for_each_row(const std::string& table, const std::vector<std::string>& columns,
	                                    const where& condition, const one_of& list, const row_visitor& visit,
	                                    int limit, const row_order& order)
	{
		return for_each_filtered(table, columns, matching(condition, list), visit, limit, order);
	}

	row_set database::select_rows(const join_spec& join, const where& condition, int limit)
	{
		const std::string subject = std::format("{} join {}", join.left.table, join.right.table);
		return attempt("select from", subject, false, row_set{}, [&](schemata::driver::Connection& live)
		{
			std::vector<std::string> names;
			std::vector<const schemata::Column*> declared;
			const bool left_own = !join.left.schema.has_value() || *join.left.schema == m_kind;
			const bool right_own = !join.right.schema.has_value() || *join.right.schema == m_kind;
			const bool both_own = left_own && right_own;
			if (!both_own && limit > 0 && join.order_by.empty())
			{
				throw std::invalid_argument("a limited join across schemas needs an order_by: no model key orders it");
			}
			schemata::JoinSpec spec;
			spec.left = resolve_side(join.left, left_own ? schema_name() : m_owner.schema_name(*join.left.schema),
			                         left_own ? m_model.find_table(join.left.table) : nullptr, names, declared);
			spec.right = resolve_side(join.right, right_own ? schema_name() : m_owner.schema_name(*join.right.schema),
			                          right_own ? m_model.find_table(join.right.table) : nullptr, names, declared);
			spec.kind = join.kind == join_kind::left ? schemata::JoinKind::left : schemata::JoinKind::inner;
			for (const join_on& term : join.on)
			{
				spec.on.push_back({term.left, term.right});
			}
			if (!join.on_filter.empty())
			{
				spec.on_filter = matching(join.on_filter);
			}
			schemata::JoinReadOptions options;
			for (const std::string& column : join.order_by)
			{
				options.order_by.push_back(schemata::OrderBy::asc(column));
			}
			if (limit > 0)
			{
				options.limit = static_cast<std::size_t>(limit);
			}
			row_set results(std::move(names));
			const auto append = [&](const schemata::RowView& row)
			{
				for (std::size_t column = 0; column < declared.size(); ++column)
				{
					append_cell(results.m_cells, row, column, declared[column]);
				}
				++results.m_row_count;
			};
			// The model only where it holds both sides: a table of another schema may share a name with one of ours.
			if (both_own)
			{
				schemata::for_each_row(live, m_model, spec, matching(condition), options, append);
			}
			else
			{
				schemata::for_each_row(live, spec, matching(condition), options, append);
			}
			return results;
		});
	}

	row_set database::select_grouped(const std::string& table, const std::vector<std::string>& group_columns,
	                                 const std::vector<aggregate>& aggregates, const where& condition)
	{
		return attempt("grouped read of", table, false, row_set{}, [&](schemata::driver::Connection& live)
		{
			std::vector<schemata::RowAggregate> computed;
			computed.reserve(aggregates.size());
			for (const aggregate& wanted : aggregates)
			{
				switch (wanted.kind)
				{
				case aggregate_kind::sum:
					computed.push_back(schemata::RowAggregate::sum(wanted.column));
					break;
				case aggregate_kind::count:
					computed.push_back(schemata::RowAggregate::count(wanted.column));
					break;
				case aggregate_kind::count_all:
					computed.push_back(schemata::RowAggregate::count_all());
					break;
				case aggregate_kind::minimum:
					computed.push_back(schemata::RowAggregate::minimum(wanted.column));
					break;
				case aggregate_kind::maximum:
					computed.push_back(schemata::RowAggregate::maximum(wanted.column));
					break;
				}
			}
			schemata::RowSet read_back = schemata::aggregate_rows(live, m_model, table, group_columns, computed,
			                                                      matching(condition),
			                                                      aimed_at<schemata::TableTarget>(schema_name()));
			row_set results(std::move(read_back.columns));
			for (std::vector<schemata::Value>& cells : read_back.rows)
			{
				std::vector<value> row;
				row.reserve(cells.size());
				for (const schemata::Value& cell : cells)
				{
					row.push_back(to_facade_value(cell));
				}
				results.append(std::move(row));
			}
			return results;
		});
	}

	std::int64_t database::count(const std::string& table, const where& condition)
	{
		return attempt("count of", table, false, failed_call, [&](schemata::driver::Connection& live)
		{
			return schemata::count_rows(live, m_model, table, matching(condition),
			                            aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::count(const std::string& table, const where& condition, const greater_than& range)
	{
		return attempt("count of", table, false, failed_call, [&](schemata::driver::Connection& live)
		{
			return schemata::count_rows(live, m_model, table,
			                            matching(condition) && schemata::where::gt(range.column, range.bound),
			                            aimed_at<schemata::TableTarget>(schema_name()));
		});
	}

	std::int64_t database::max_of(const std::string& table, const std::string& column)
	{
		return max_of(table, column, where{});
	}

	std::int64_t database::max_of(const std::string& table, const std::string& column, const where& condition)
	{
		const std::string subject = std::format("{}.{}", table, column);
		return attempt("max of", subject, false, failed_call, [&](schemata::driver::Connection& live)
		{
			const value largest = to_facade_value(schemata::max_of(live, m_model, table, column, matching(condition),
			                                                       aimed_at<schemata::TableTarget>(schema_name())));
			// MAX over no row is NULL: nothing is numbered yet.
			constexpr std::int64_t nothing_numbered = 0;
			if (std::holds_alternative<std::nullptr_t>(largest))
			{
				return nothing_numbered;
			}
			// A column that is not an integer throws, and the call fails as any other.
			return std::get<std::int64_t>(largest);
		});
	}

	std::vector<std::string> database::applied_data_migrations() const
	{
		std::vector<std::string> ids;
		if (!is_open())
		{
			return ids;
		}
		try
		{
			for (const schemata::AppliedMigration& recorded :
			     schemata::applied_migrations(m_owner.native(), schema_name()))
			{
				if (recorded.complete)
				{
					ids.push_back(recorded.id);
				}
			}
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::reading);
			log::error("{}: cannot read the data migration history: {}", schema_name(), failure.what());
			ids.clear();
		}
		return ids;
	}

	database::transaction::transaction(database& owner)
		: m_owner(owner)
	{
		const connection::guard_start started = m_owner.m_owner.begin_transaction(m_owner.schema_name());
		m_holds_slot = started != connection::guard_start::nested;
		m_open = started == connection::guard_start::opened;
	}

	database::transaction::~transaction()
	{
		if (m_holds_slot)
		{
			m_owner.m_owner.end_transaction(m_owner.schema_name());
		}
	}

	bool database::transaction::commit()
	{
		if (!m_open || !m_owner.m_owner.commit_transaction(m_owner.schema_name()))
		{
			return false;
		}
		m_open = false;
		m_holds_slot = false;
		return true;
	}

} // namespace hb::shared::db
