#include "shared/db/database.h"

#include "shared/db/cell_readers.h"
#include "shared/db/connection.h"
#include "shared/util/log.h"

#include <schemata/core/error.h>
#include <schemata/core/identifier.h>
#include <schemata/core/value.h>
#include <schemata/driver/driver.h>
#include <schemata/model/model.h>
#include <schemata/query/materialise.h>
#include <schemata/query/query.h>
#include <schemata/schema/migrate.h>

#include <algorithm>
#include <format>
#include <iterator>
#include <type_traits>
#include <utility>

namespace hb::shared::db
{
	namespace
	{
		constexpr schemata::Dialect dialect = schemata::Dialect::mysql;

		std::string quote_name(std::string_view name)
		{
			return schemata::quote_identifier(name, dialect);
		}

		// The facade's value as schemata's, which is what schemata::bind_params takes.
		schemata::Value to_schemata_value(const value& bound)
		{
			return std::visit(
				[](const auto& held) -> schemata::Value
				{
					using held_type = std::decay_t<decltype(held)>;
					if constexpr (std::is_same_v<held_type, std::vector<std::uint8_t>>)
					{
						const auto* first = reinterpret_cast<const std::byte*>(held.data());
						return schemata::Value(schemata::Blob(first, first + held.size()));
					}
					else
					{
						return schemata::Value(held);
					}
				},
				bound);
		}

		// Binds every field of the maps, in order and in one call, to one statement: an update passes its
		// SET fields, then its WHERE fields. schemata::bind_params does the binding, and refuses a NaN.
		// Empty on success, else why (nothing was sent).
		template <class... maps>
		std::string bind_fields(schemata::driver::Statement& statement, const maps&... values)
		{
			std::vector<schemata::Value> params;
			(params.reserve(params.size() + values.size()), ...);
			(std::ranges::transform(values, std::back_inserter(params),
			                        [](const auto& entry) { return to_schemata_value(entry.second); }),
			 ...);
			try
			{
				schemata::bind_params(statement, params);
				return {};
			}
			catch (const schemata::error& failure)
			{
				return failure.what();
			}
		}

		// A cell as schemata::read_column returns it, in the facade's value. read_column takes the type from
		// the MODEL's column, so an integer column is always int64.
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

		const std::string& name_of(const std::pair<const std::string, value>& entry)
		{
			return entry.first;
		}

		const std::string& name_of(const std::string& name)
		{
			return name;
		}

		const std::string& name_of(const schemata::Column* column)
		{
			return column->name;
		}

		// Joins quoted entry names with `separator`, giving each the same `suffix`:
		//
		//   join_names(values,    ", ",    "")       ->  `a`, `b`              a column list
		//   join_names(values,    ", ",    " = ?")   ->  `a` = ?, `b` = ?      an UPDATE's SET
		//   join_names(condition, " AND ", " = ?")   ->  `a` = ? AND `b` = ?   a WHERE
		//
		// Names come from code and are never user input, and are quoted anyway; every value goes through a
		// bound parameter (bind_fields), which is what keeps a field map from becoming an injection surface.
		template <class container>
		std::string join_names(const container& entries, std::string_view separator, std::string_view suffix)
		{
			std::string text;
			for (const auto& entry : entries)
			{
				if (!text.empty())
				{
					text += separator;
				}
				text += quote_name(name_of(entry));
				text += suffix;
			}
			return text;
		}
	} // namespace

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

	std::string database::qualified(const std::string& table) const
	{
		return std::format("{}.{}", quote_name(schema_name()), quote_name(table));
	}

	template <class... maps>
	bool database::bind(schemata::driver::Statement& statement, const std::string& table, const maps&... values)
	{
		const std::string problem = bind_fields(statement, values...);
		if (problem.empty())
		{
			return true;
		}
		log::error("{}: bind failed for {}: {}", schema_name(), table, problem);
		m_owner.note_failure(failure_kind::invalid, problem);
		return false;
	}

	schemata::driver::CachedStatement database::prepare(const std::string& sql)
	{
		schemata::driver::Connection* live = m_owner.usable();
		if (live == nullptr)
		{
			log::error("{}: no live database connection", schema_name());
			return {};
		}
		try
		{
			return live->prepare_cached(sql);
		}
		catch (const schemata::error& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::reading);
			log::error("{}: prepare failed: {}", schema_name(), failure.what());
			return {};
		}
	}

	std::int64_t database::insert(const std::string& table, const fields& values)
	{
		m_owner.begin_call();
		std::string marks;
		for (std::size_t i = 0; i < values.size(); ++i)
		{
			marks += (i == 0) ? "?" : ", ?";
		}
		const std::string sql =
			std::format("INSERT INTO {} ({}) VALUES ({})", qualified(table), join_names(values, ", ", ""), marks);

		const schemata::driver::CachedStatement statement = prepare(sql);
		if (!statement || !bind(*statement, table, values))
		{
			return -1;
		}
		try
		{
			while (statement->step())
			{
				// An INSERT yields no rows; stepping to exhaustion is what runs it.
			}
			return m_owner.m_native->last_insert_id();
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::writing);
			log::error("{}: insert into {} failed: {}", schema_name(), table, failure.what());
			return -1;
		}
	}

	std::int64_t database::update(const std::string& table, const fields& values, const where& condition)
	{
		m_owner.begin_call();
		std::string sql = std::format("UPDATE {} SET {}", qualified(table), join_names(values, ", ", " = ?"));
		if (!condition.empty())
		{
			sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
		}

		const schemata::driver::CachedStatement statement = prepare(sql);
		if (!statement || !bind(*statement, table, values, condition))
		{
			return -1;
		}
		try
		{
			while (statement->step())
			{
			}
			return m_owner.m_native->affected_rows();
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::writing);
			log::error("{}: update {} failed: {}", schema_name(), table, failure.what());
			return -1;
		}
	}

	std::int64_t database::remove(const std::string& table, const where& condition)
	{
		m_owner.begin_call();
		std::string sql = std::format("DELETE FROM {}", qualified(table));
		if (!condition.empty())
		{
			sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
		}

		const schemata::driver::CachedStatement statement = prepare(sql);
		if (!statement || !bind(*statement, table, condition))
		{
			return -1;
		}
		try
		{
			while (statement->step())
			{
			}
			return m_owner.m_native->affected_rows();
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::writing);
			log::error("{}: delete from {} failed: {}", schema_name(), table, failure.what());
			return -1;
		}
	}

	struct database::prepared_read
	{
		schemata::driver::CachedStatement statement;
		std::vector<std::string> names;
		std::vector<schemata::ColumnType> types;
	};

	database::prepared_read database::prepare_read(const std::string& table, const std::vector<std::string>& columns,
	                                               const where& condition, int limit)
	{
		const schemata::Table* modelled = m_model.find_table(table);

		const std::string column_list = columns.empty() ? "*" : join_names(columns, ", ", "");
		std::string sql = std::format("SELECT {} FROM {}", column_list, qualified(table));
		if (!condition.empty())
		{
			sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
		}
		if (modelled != nullptr)
		{
			const std::vector<const schemata::Column*> key = modelled->key_columns();
			if (!key.empty())
			{
				sql += std::format(" ORDER BY {}", join_names(key, ", ", ""));
			}
		}
		else
		{
			log::warning("{}: {} is not in the model - selected in no particular order", schema_name(), table);
		}
		if (limit > 0)
		{
			sql += std::format(" LIMIT {}", limit);
		}

		prepared_read read;
		read.statement = prepare(sql);
		if (!read.statement || !bind(*read.statement, table, condition))
		{
			read.statement = {};
			return read;
		}

		// Names and types are resolved ONCE, not per row: schemata::read_column takes each column's type
		// from the model.
		const int column_count = read.statement->column_count();
		read.names.reserve(static_cast<std::size_t>(column_count));
		read.types.reserve(static_cast<std::size_t>(column_count));
		for (int column = 0; column < column_count; ++column)
		{
			read.names.push_back(read.statement->column_name(column));
			const schemata::Column* declared =
				(modelled != nullptr) ? modelled->find_column(read.names.back()) : nullptr;
			if (declared == nullptr)
			{
				// A column the schema has and the model does not. Read as text DELIBERATELY: a wrong guess of
				// int64 hands back a silent 0 a caller may write straight back, where text makes the strict
				// readers throw at the first row. The warning names what to add to the model.
				log::warning("{}: {}.{} is not in the model - reading it as text", schema_name(), table,
				             read.names.back());
				read.types.push_back(schemata::ColumnType::text);
				continue;
			}
			read.types.push_back(declared->type);
		}
		return read;
	}

	std::vector<row> database::select(const std::string& table, const std::vector<std::string>& columns,
	                                  const where& condition, int limit)
	{
		m_owner.begin_call();
		std::vector<row> results;
		prepared_read read = prepare_read(table, columns, condition, limit);
		if (!read.statement)
		{
			return results;
		}

		const std::size_t column_count = read.names.size();
		try
		{
			while (read.statement->step())
			{
				row current;
				for (std::size_t column = 0; column < column_count; ++column)
				{
					current[read.names[column]] = to_facade_value(
						schemata::read_column(*read.statement, static_cast<int>(column), read.types[column]));
				}
				results.push_back(std::move(current));
			}
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::reading);
			log::error("{}: select from {} failed: {}", schema_name(), table, failure.what());
			results.clear();
		}
		return results;
	}

	row_set database::select_rows(const std::string& table, const std::vector<std::string>& columns,
	                              const where& condition, int limit)
	{
		m_owner.begin_call();
		prepared_read read = prepare_read(table, columns, condition, limit);
		if (!read.statement)
		{
			return {};
		}

		const std::size_t column_count = read.names.size();
		row_set results(std::move(read.names));
		try
		{
			while (read.statement->step())
			{
				for (std::size_t column = 0; column < column_count; ++column)
				{
					results.m_cells.push_back(to_facade_value(
						schemata::read_column(*read.statement, static_cast<int>(column), read.types[column])));
				}
				++results.m_row_count;
			}
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::reading);
			log::error("{}: select from {} failed: {}", schema_name(), table, failure.what());
			return {};
		}
		return results;
	}

	std::int64_t database::count(const std::string& table, const where& condition)
	{
		m_owner.begin_call();
		std::string sql = std::format("SELECT COUNT(*) FROM {}", qualified(table));
		if (!condition.empty())
		{
			sql += std::format(" WHERE {}", join_names(condition, " AND ", " = ?"));
		}
		const schemata::driver::CachedStatement statement = prepare(sql);
		if (!statement || !bind(*statement, table, condition))
		{
			return -1;
		}
		try
		{
			if (!statement->step())
			{
				m_owner.note_failure(failure_kind::refused, "COUNT(*) returned no row");
				return -1;
			}
			return statement->get_int64(0);
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::reading);
			log::error("{}: count of {} failed: {}", schema_name(), table, failure.what());
			return -1;
		}
	}

	std::int64_t database::max_of(const std::string& table, const std::string& column)
	{
		m_owner.begin_call();
		const std::string sql = std::format("SELECT MAX({}) FROM {}", quote_name(column), qualified(table));
		const schemata::driver::CachedStatement statement = prepare(sql);
		if (!statement)
		{
			return -1;
		}
		try
		{
			if (!statement->step())
			{
				m_owner.note_failure(failure_kind::refused, "MAX() returned no row");
				return -1;
			}
			// MAX over no row is NULL: nothing is numbered yet.
			if (statement->is_null(0))
			{
				return 0;
			}
			return statement->get_int64(0);
		}
		catch (const std::exception& failure)
		{
			m_owner.note_failure(failure, connection::failure_point::reading);
			log::error("{}: max of {}.{} failed: {}", schema_name(), table, column, failure.what());
			return -1;
		}
	}

	std::vector<applied_migration> database::migration_history()
	{
		std::vector<applied_migration> history;
		if (!is_open())
		{
			return history;
		}

		const row_set rows = select_rows(std::string(migration_table), {}, {});
		const std::optional<column_index> version = rows.find_column("version");
		const std::optional<column_index> release_version = rows.find_column("release_version");
		const std::optional<column_index> description = rows.find_column("description");
		const std::optional<column_index> checksum = rows.find_column("checksum");
		const std::optional<column_index> applied_at = rows.find_column("applied_at");
		const std::optional<column_index> applied_by_build = rows.find_column("applied_by_build");
		const std::optional<column_index> backfilled = rows.find_column("backfilled");
		for (const row_set::row_view entry : rows)
		{
			applied_migration record;
			record.version = static_cast<int>(cell_int(entry, version));
			record.release_version = cell_text(entry, release_version);
			record.description = cell_text(entry, description);
			record.checksum = cell_text(entry, checksum);
			record.applied_at = cell_int(entry, applied_at);
			record.applied_by_build = cell_text(entry, applied_by_build);
			record.backfilled = cell_int(entry, backfilled) != 0;
			history.push_back(std::move(record));
		}
		return history;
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
		m_done = !m_owner.m_owner.begin_transaction(m_owner.schema_name());
	}

	database::transaction::~transaction()
	{
		if (!m_done)
		{
			m_owner.m_owner.end_transaction(m_owner.schema_name());
		}
	}

	bool database::transaction::commit()
	{
		if (m_done)
		{
			return false;
		}
		m_done = m_owner.m_owner.commit_transaction(m_owner.schema_name());
		return m_done;
	}

} // namespace hb::shared::db
