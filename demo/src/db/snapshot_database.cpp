#include "snapshot_store.h"

#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <format>
#include <mutex>
#include <utility>

// Stands in for src/shared/db/database.cpp (HB-0568): the facade's reads answered from the snapshot with the same
// contract (key order, -1 / empty on failure), and one write - a single-row insert. The demo saves nothing, so every
// other write is refused loudly: a caller reaching one is a path the demo was not expected to take.

namespace hb::shared::db
{

	namespace
	{
		namespace demo = hb::demo::db;

		// MySQL backquotes an identifier and doubles a backquote inside it.
		constexpr char identifier_quote = '`';
		// The id an insert answers when the table generates none.
		constexpr std::int64_t no_generated_id = 0;

		const value null_cell = nullptr;

		// `condition` as (position, value) pairs; nullopt naming in `missing` a column the table lacks.
		[[nodiscard]] std::optional<std::vector<std::pair<std::size_t, const value*>>> resolve(
			const demo::snapshot_table& table, const where& condition, std::string& missing)
		{
			std::vector<std::pair<std::size_t, const value*>> resolved;
			for (const auto& [name, wanted] : condition)
			{
				const std::optional<std::size_t> found = table.find_column(name);
				if (!found)
				{
					missing = "no column " + name;
					return std::nullopt;
				}
				resolved.emplace_back(*found, &wanted);
			}
			return resolved;
		}

		[[nodiscard]] bool matches(const demo::stored_row& row,
		                           const std::vector<std::pair<std::size_t, const value*>>& condition)
		{
			return std::ranges::all_of(condition, [&row](const auto& term)
			                           { return demo::cells_equal(row[term.first], *term.second); });
		}

		[[nodiscard]] const value& cell_at(const row_set* rows, std::size_t index, column_index column)
		{
			if (rows == nullptr || index >= rows->size() || column >= rows->columns().size())
			{
				return null_cell;
			}
			return (*rows)[index].cell(column);
		}
	}

	std::string quote_name(std::string_view name)
	{
		std::string quoted(1, identifier_quote);
		for (const char c : name)
		{
			quoted.push_back(c);
			if (c == identifier_quote)
			{
				quoted.push_back(c);
			}
		}
		quoted.push_back(identifier_quote);
		return quoted;
	}

	// ---- live_row: the snapshot branch only (the demo links no driver); tolerant, as the driver reads ----

	std::size_t live_row::width() const
	{
		return m_rows != nullptr ? m_rows->columns().size() : 0;
	}

	std::optional<column_index> live_row::find_column(std::string_view name) const
	{
		if (m_rows == nullptr)
		{
			return std::nullopt;
		}
		const std::vector<std::string>& columns = m_rows->columns();
		for (column_index at = 0; at < columns.size(); ++at)
		{
			if (demo::same_ascii(columns[at], name))
			{
				return at;
			}
		}
		return std::nullopt;
	}

	bool live_row::is_null(column_index column) const
	{
		return std::holds_alternative<std::nullptr_t>(cell_at(m_rows, m_index, column));
	}

	std::int64_t live_row::int64(column_index column) const
	{
		const auto* whole = std::get_if<std::int64_t>(&cell_at(m_rows, m_index, column));
		return whole != nullptr ? *whole : 0;
	}

	double live_row::real(column_index column) const
	{
		const value& held = cell_at(m_rows, m_index, column);
		if (const auto* whole = std::get_if<std::int64_t>(&held))
		{
			return static_cast<double>(*whole);
		}
		const auto* number = std::get_if<double>(&held);
		return number != nullptr ? *number : 0.0;
	}

	std::string_view live_row::text(column_index column) const
	{
		const auto* words = std::get_if<std::string>(&cell_at(m_rows, m_index, column));
		return words != nullptr ? std::string_view(*words) : std::string_view{};
	}

	std::span<const std::uint8_t> live_row::blob(column_index column) const
	{
		const auto* bytes = std::get_if<std::vector<std::uint8_t>>(&cell_at(m_rows, m_index, column));
		return bytes != nullptr ? std::span<const std::uint8_t>(*bytes) : std::span<const std::uint8_t>{};
	}

	// ---- database ----

	database::database(attach_key key, connection& owner, schema_kind kind, const schemata::Model& model)
		: m_owner(owner)
		, m_kind(kind)
		, m_model(model)
	{
		static_cast<void>(key);
	}

	// Every call's frame: refused under a failed begin or when closed, then `call(table, problem)` under the store's
	// lock; a problem it reports is logged and recorded, and the call answers `failed`.
	template <class result, class work>
	result database::attempt(std::string_view action, std::string_view subject, bool writing, result failed,
	                         const work& call)
	{
		m_owner.begin_call();
		if (m_owner.refused_by_failed_begin())
		{
			return failed;
		}
		std::string problem;
		result answer = failed;
		if (!m_owner.is_open())
		{
			problem = "the connection is closed";
		}
		else
		{
			demo::snapshot_store& store = demo::snapshot_store::instance();
			std::lock_guard lock(store.mutex());
			demo::snapshot_schema* schema = store.schema(m_kind);
			const auto found = schema != nullptr ? schema->tables.find(std::string(subject))
			                                     : std::map<std::string, demo::snapshot_table>::iterator{};
			if (schema == nullptr || found == schema->tables.end())
			{
				problem = "no such table in the demo snapshot";
			}
			else
			{
				answer = call(found->second, problem);
			}
		}
		if (problem.empty())
		{
			return answer;
		}
		m_owner.note_failure(writing ? failure_kind::refused : failure_kind::invalid,
		                     std::format("{} {}.{} failed: {}", action, database_key(m_kind), subject, problem));
		return failed;
	}

	std::int64_t database::insert(const std::string& table, const fields& values)
	{
		return attempt<std::int64_t>("insert", table, true, failed_call,
			[&values](demo::snapshot_table& stored, std::string& problem) -> std::int64_t
			{
				// every column starts at its DEFAULT, as MySQL fills a column an insert leaves out
				demo::stored_row row = stored.defaults;
				std::vector<bool> given(stored.columns.size(), false);
				for (const auto& [name, cell] : values)
				{
					const std::optional<std::size_t> at = stored.find_column(name);
					if (!at)
					{
						problem = "no column " + name;
						return failed_call;
					}
					row[*at] = cell;
					given[*at] = true;
				}
				for (std::size_t at = 0; at < given.size(); ++at)
				{
					if (!given[at] && stored.default_is_expression[at])
					{
						problem = "column " + stored.columns[at] + " defaults to an expression the snapshot cannot run";
						return failed_call;
					}
				}
				std::int64_t generated = no_generated_id;
				if (stored.auto_column && std::holds_alternative<std::nullptr_t>(row[*stored.auto_column]))
				{
					generated = stored.next_auto_value;
					row[*stored.auto_column] = generated;
				}
				if (stored.collides(row, nullptr))
				{
					problem = "duplicate key";
					return failed_call;
				}
				if (stored.auto_column)
				{
					if (const auto* whole = std::get_if<std::int64_t>(&row[*stored.auto_column]))
					{
						stored.next_auto_value = std::max(stored.next_auto_value, *whole + 1);
					}
				}
				stored.rows.insert(stored.position_for(row), std::move(row));
				return generated;
			});
	}

	namespace
	{
		// The writes the demo never makes: reaching one is a path it was not expected to take, so it says so.
		[[nodiscard]] std::string unsupported_write(std::string_view action)
		{
			return std::format("{} is not supported - the demo snapshot takes single-row inserts only", action);
		}
	}

	std::int64_t database::update(const std::string& table, const fields& values, const where& condition)
	{
		static_cast<void>(values);
		static_cast<void>(condition);
		return attempt<std::int64_t>("update", table, true, failed_call,
			[](demo::snapshot_table&, std::string& problem) -> std::int64_t
			{
				problem = unsupported_write("update");
				return failed_call;
			});
	}

	std::int64_t database::remove(const std::string& table, const where& condition)
	{
		static_cast<void>(condition);
		return attempt<std::int64_t>("remove", table, true, failed_call,
			[](demo::snapshot_table&, std::string& problem) -> std::int64_t
			{
				problem = unsupported_write("remove");
				return failed_call;
			});
	}

	std::int64_t database::insert_many(const std::string& table, const std::vector<std::string>& columns,
	                                   std::vector<value_row> rows)
	{
		static_cast<void>(columns);
		static_cast<void>(rows);
		return attempt<std::int64_t>("insert_many", table, true, failed_call,
			[](demo::snapshot_table&, std::string& problem) -> std::int64_t
			{
				problem = unsupported_write("insert_many");
				return failed_call;
			});
	}

	std::int64_t database::upsert_many(const std::string& table, const std::vector<std::string>& columns,
	                                   std::vector<value_row> rows, existing_row existing,
	                                   const std::vector<std::string>& key_columns)
	{
		static_cast<void>(columns);
		static_cast<void>(rows);
		static_cast<void>(existing);
		static_cast<void>(key_columns);
		return attempt<std::int64_t>("upsert_many", table, true, failed_call,
			[](demo::snapshot_table&, std::string& problem) -> std::int64_t
			{
				problem = unsupported_write("upsert_many");
				return failed_call;
			});
	}

	std::int64_t database::upsert(const std::string& table, const fields& values, existing_row existing,
	                              const std::vector<std::string>& key_columns)
	{
		static_cast<void>(values);
		static_cast<void>(existing);
		static_cast<void>(key_columns);
		return attempt<std::int64_t>("upsert", table, true, failed_call,
			[](demo::snapshot_table&, std::string& problem) -> std::int64_t
			{
				problem = unsupported_write("upsert");
				return failed_call;
			});
	}

	row_set database::select_rows(const std::string& table, const std::vector<std::string>& columns,
	                              const where& condition, int limit)
	{
		return attempt<row_set>("select", table, false, row_set{},
			[&](demo::snapshot_table& stored, std::string& problem) -> row_set
			{
				const std::vector<std::string>& names = columns.empty() ? stored.columns : columns;
				std::vector<std::size_t> at;
				for (const std::string& name : names)
				{
					const std::optional<std::size_t> found = stored.find_column(name);
					if (!found)
					{
						problem = "no column " + name;
						return {};
					}
					at.push_back(*found);
				}
				const auto terms = resolve(stored, condition, problem);
				if (!terms)
				{
					return {};
				}
				row_set result(names);
				for (const demo::stored_row& row : stored.rows)
				{
					if (limit > 0 && std::cmp_greater_equal(result.size(), limit))
					{
						break;
					}
					if (!matches(row, *terms))
					{
						continue;
					}
					std::vector<value> cells;
					cells.reserve(at.size());
					for (const std::size_t column : at)
					{
						cells.push_back(row[column]);
					}
					result.append(std::move(cells));
				}
				return result;
			});
	}

	std::int64_t database::for_each_row(const std::string& table, const std::vector<std::string>& columns,
	                                    const where& condition, const row_visitor& visit, int limit)
	{
		// Copied out under the lock and visited after it, so a visitor may call the facade again.
		const row_set rows = select_rows(table, columns, condition, limit);
		if (m_owner.last_failure().kind != failure_kind::none)
		{
			return failed_call;
		}
		std::int64_t visited = 0;
		try
		{
			for (std::size_t at = 0; at < rows.size(); ++at)
			{
				++visited;
				if (!visit(live_row(rows, at)))
				{
					break;
				}
			}
		}
		catch (const std::exception& error)
		{
			m_owner.note_failure(failure_kind::invalid, std::format("read {} failed: {}", table, error.what()));
			return failed_call;
		}
		return visited;
	}

	std::int64_t database::count(const std::string& table, const where& condition)
	{
		return attempt<std::int64_t>("count", table, false, failed_call,
			[&condition](demo::snapshot_table& stored, std::string& problem) -> std::int64_t
			{
				const auto terms = resolve(stored, condition, problem);
				if (!terms)
				{
					return failed_call;
				}
				return static_cast<std::int64_t>(std::ranges::count_if(
					stored.rows, [&](const demo::stored_row& row) { return matches(row, *terms); }));
			});
	}

	std::int64_t database::max_of(const std::string& table, const std::string& column)
	{
		return attempt<std::int64_t>("max_of", table, false, failed_call,
			[&column](demo::snapshot_table& stored, std::string& problem) -> std::int64_t
			{
				const std::optional<std::size_t> at = stored.find_column(column);
				if (!at)
				{
					problem = "no column " + column;
					return failed_call;
				}
				std::int64_t highest = 0;
				for (const demo::stored_row& row : stored.rows)
				{
					if (const auto* whole = std::get_if<std::int64_t>(&row[*at]))
					{
						highest = std::max(highest, *whole);
					}
				}
				return highest;
			});
	}

	std::vector<std::string> database::applied_data_migrations() const
	{
		demo::snapshot_store& store = demo::snapshot_store::instance();
		std::lock_guard lock(store.mutex());
		const demo::snapshot_schema* schema = store.schema(m_kind);
		return schema != nullptr ? schema->applied_data_migrations : std::vector<std::string>{};
	}

	bool database::is_open() const
	{
		return m_owner.is_open();
	}

	const std::string& database::schema_name() const
	{
		return m_owner.schema_name(m_kind);
	}

	const failure& database::last_failure() const
	{
		return m_owner.last_failure();
	}

	database::transaction::transaction(database& owner)
		: m_owner(owner)
	{
		const connection::guard_start start = m_owner.m_owner.begin_transaction("transaction");
		m_holds_slot = start != connection::guard_start::nested;
		m_open = start == connection::guard_start::opened;
	}

	database::transaction::~transaction()
	{
		if (m_holds_slot)
		{
			m_owner.m_owner.end_transaction("transaction");
		}
	}

	bool database::transaction::commit()
	{
		if (!m_open)
		{
			return false;
		}
		const bool committed = m_owner.m_owner.commit_transaction("transaction");
		m_open = !committed;
		return committed;
	}

} // namespace hb::shared::db
