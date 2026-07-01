#include "shared/db/database.h"

#include "shared/util/log.h"

#include <sqlite/sqlite3.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <format>
#include <iterator>
#include <vector>

namespace hb::shared::db
{
namespace
{

// Binds a value to a prepared statement parameter (1-based index).
bool bind_value(sqlite3_stmt* statement, int index, const value& bound)
{
	int status = SQLITE_OK;
	if (std::holds_alternative<std::nullptr_t>(bound))
	{
		status = sqlite3_bind_null(statement, index);
	}
	else if (std::holds_alternative<std::int64_t>(bound))
	{
		status = sqlite3_bind_int64(statement, index, std::get<std::int64_t>(bound));
	}
	else if (std::holds_alternative<double>(bound))
	{
		status = sqlite3_bind_double(statement, index, std::get<double>(bound));
	}
	else if (std::holds_alternative<std::string>(bound))
	{
		const std::string& text = std::get<std::string>(bound);
		status = sqlite3_bind_text(statement, index, text.c_str(), static_cast<int>(text.size()),
		                           SQLITE_TRANSIENT);
	}
	else
	{
		const std::vector<std::uint8_t>& blob = std::get<std::vector<std::uint8_t>>(bound);
		status = sqlite3_bind_blob(statement, index, blob.data(), static_cast<int>(blob.size()),
		                           SQLITE_TRANSIENT);
	}
	return status == SQLITE_OK;
}

value read_column(sqlite3_stmt* statement, int column)
{
	switch (sqlite3_column_type(statement, column))
	{
	case SQLITE_INTEGER:
		return sqlite3_column_int64(statement, column);
	case SQLITE_FLOAT:
		return sqlite3_column_double(statement, column);
	case SQLITE_TEXT:
		return std::string(reinterpret_cast<const char*>(sqlite3_column_text(statement, column)));
	case SQLITE_BLOB:
	{
		const auto* data = static_cast<const std::uint8_t*>(sqlite3_column_blob(statement, column));
		const int size = sqlite3_column_bytes(statement, column);
		return std::vector<std::uint8_t>(data, data + size);
	}
	default:
		return nullptr;
	}
}

// Binds every field of a map in iteration order, advancing the shared 1-based
// index across calls (update binds its SET fields, then its WHERE fields).
bool bind_fields(sqlite3_stmt* statement, const fields& values, int& index,
                 const std::string& database_name, const std::string& table)
{
	for (const auto& [name, bound] : values)
	{
		if (!bind_value(statement, index++, bound))
		{
			log::error("{}: bind failed for {}.{}", database_name, table, name);
			return false;
		}
	}
	return true;
}

// Builds "name1 = ?, name2 = ?" / "name1 = ? AND name2 = ?" fragments. Field names
// come from code (never user input), values always go through bound parameters.
std::string placeholder_list(const fields& values, const char* separator)
{
	std::string text;
	for (const auto& [name, bound] : values)
	{
		if (!text.empty())
		{
			text += separator;
		}
		text += name;
		text += " = ?";
	}
	return text;
}

// Joins bare column names into "name1, name2, name3". Names come from code (never user input).
std::string column_name_list(const fields& values)
{
	std::string text;
	for (const auto& [name, bound] : values)
	{
		if (!text.empty())
		{
			text += ", ";
		}
		text += name;
	}
	return text;
}

std::string column_name_list(const std::vector<std::string>& columns)
{
	std::string text;
	for (const std::string& name : columns)
	{
		if (!text.empty())
		{
			text += ", ";
		}
		text += name;
	}
	return text;
}

class prepared
{
public:
	prepared(sqlite3* handle, const std::string& sql, const std::string& context)
	{
		if (sqlite3_prepare_v2(handle, sql.c_str(), -1, &m_statement, nullptr) != SQLITE_OK)
		{
			log::error("{}: prepare failed: {}", context, sqlite3_errmsg(handle));
		}
	}

	~prepared()
	{
		sqlite3_finalize(m_statement);
	}

	prepared(const prepared&) = delete;
	prepared& operator=(const prepared&) = delete;

	[[nodiscard]] sqlite3_stmt* get() const
	{
		return m_statement;
	}

private:
	sqlite3_stmt* m_statement = nullptr;
};

// One discovered migration file: version parsed from its NNNN_ filename prefix.
struct migration_file
{
	int version = 0;
	std::filesystem::path path;
	std::string description;
};

// Parses the leading decimal version from a stem like "0003_character_position".
// Returns false when there is no leading digit (the file is skipped, not fatal).
bool parse_migration_stem(const std::string& stem, migration_file& out)
{
	std::size_t i = 0;
	long long version = 0;
	while (i < stem.size() && std::isdigit(static_cast<unsigned char>(stem[i])) != 0)
	{
		version = version * 10 + (stem[i] - '0');
		++i;
	}
	if (i == 0)
	{
		return false;
	}
	out.version = static_cast<int>(version);
	out.description = (i < stem.size() && stem[i] == '_') ? stem.substr(i + 1) : stem.substr(i);
	return true;
}

bool read_text_file(const std::filesystem::path& path, std::string& out)
{
	std::ifstream file(path, std::ios::binary);
	if (!file.is_open())
	{
		return false;
	}
	out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	return !file.bad();
}

} // namespace

database::~database()
{
	close();
}

bool database::exec_raw(const char* sql)
{
	char* error_text = nullptr;
	if (sqlite3_exec(m_handle, sql, nullptr, nullptr, &error_text) != SQLITE_OK)
	{
		log::error("{}: exec failed: {}", m_name, (error_text != nullptr) ? error_text : "?");
		sqlite3_free(error_text);
		return false;
	}
	return true;
}

int database::get_schema_version()
{
	prepared statement(m_handle, "PRAGMA user_version", m_name);
	if (statement.get() != nullptr && sqlite3_step(statement.get()) == SQLITE_ROW)
	{
		return sqlite3_column_int(statement.get(), 0);
	}
	return 0;
}

bool database::open(const std::filesystem::path& path, const std::filesystem::path& migrations_dir)
{
	close();
	m_name = path.filename().string();

	if (path.has_parent_path())
	{
		std::error_code ignored;
		std::filesystem::create_directories(path.parent_path(), ignored);
	}

	if (sqlite3_open(path.string().c_str(), &m_handle) != SQLITE_OK)
	{
		log::error("{}: open failed: {}", m_name,
		           (m_handle != nullptr) ? sqlite3_errmsg(m_handle) : "out of memory");
		close();
		return false;
	}

	if (!exec_raw("PRAGMA journal_mode = WAL") || !exec_raw("PRAGMA foreign_keys = ON"))
	{
		close();
		return false;
	}

	if (!apply_migrations(migrations_dir))
	{
		close();
		return false;
	}

	log::info("{}: open (schema {})", m_name, get_schema_version());
	return true;
}

bool database::apply_migrations(const std::filesystem::path& migrations_dir)
{
	std::error_code ec;
	if (!std::filesystem::is_directory(migrations_dir, ec))
	{
		// No directory == no migrations. Legitimate for a database whose tables have not
		// been authored yet; a server that needs tables will fail later, loudly.
		log::warning("{}: migrations directory not found: {} (no migrations applied)", m_name,
		             migrations_dir.string());
		return true;
	}

	std::vector<migration_file> steps;
	for (const auto& entry : std::filesystem::directory_iterator(migrations_dir))
	{
		if (!entry.is_regular_file())
		{
			continue;
		}
		std::string extension = entry.path().extension().string();
		std::ranges::transform(extension, extension.begin(),
		                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (extension != ".sql")
		{
			continue;
		}

		migration_file step;
		if (!parse_migration_stem(entry.path().stem().string(), step))
		{
			log::warning("{}: skipping migration without version prefix: {}", m_name,
			             entry.path().filename().string());
			continue;
		}
		step.path = entry.path();
		steps.push_back(std::move(step));
	}

	std::ranges::sort(steps, {}, &migration_file::version);
	for (std::size_t i = 1; i < steps.size(); ++i)
	{
		if (steps[i].version == steps[i - 1].version)
		{
			log::error("{}: duplicate migration version {} ({} and {})", m_name, steps[i].version,
			           steps[i - 1].path.filename().string(), steps[i].path.filename().string());
			return false;
		}
	}

	const int current = get_schema_version();
	for (const migration_file& step : steps)
	{
		if (step.version <= current)
		{
			continue;
		}

		std::string sql;
		if (!read_text_file(step.path, sql))
		{
			log::error("{}: cannot read migration {}", m_name, step.path.filename().string());
			return false;
		}

		transaction guard(*this);
		if (!exec_raw(sql.c_str()) ||
		    !exec_raw(std::format("PRAGMA user_version = {}", step.version).c_str()) || !guard.commit())
		{
			log::error("{}: migration {} ({}) failed - refusing to run", m_name, step.version,
			           step.description);
			return false;
		}
		log::info("{}: migrated to schema {} ({})", m_name, step.version, step.description);
	}
	return true;
}

void database::close()
{
	if (m_handle != nullptr)
	{
		sqlite3_close(m_handle);
		m_handle = nullptr;
	}
}

std::int64_t database::insert(const std::string& table, const fields& values)
{
	const std::string names = column_name_list(values);
	std::string marks;
	for (std::size_t i = 0; i < values.size(); ++i)
	{
		if (i != 0)
		{
			marks += ", ";
		}
		marks += "?";
	}
	const std::string sql = std::format("INSERT INTO {} ({}) VALUES ({})", table, names, marks);

	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), values, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_DONE)
	{
		log::error("{}: insert into {} failed: {}", m_name, table, sqlite3_errmsg(m_handle));
		return -1;
	}
	return sqlite3_last_insert_rowid(m_handle);
}

std::int64_t database::update(const std::string& table, const fields& values, const where& condition)
{
	std::string sql = std::format("UPDATE {} SET {}", table, placeholder_list(values, ", "));
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", placeholder_list(condition, " AND "));
	}

	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), values, index, m_name, table) ||
	    !bind_fields(statement.get(), condition, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_DONE)
	{
		log::error("{}: update {} failed: {}", m_name, table, sqlite3_errmsg(m_handle));
		return -1;
	}
	return sqlite3_changes64(m_handle);
}

std::int64_t database::remove(const std::string& table, const where& condition)
{
	std::string sql = std::format("DELETE FROM {}", table);
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", placeholder_list(condition, " AND "));
	}

	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), condition, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_DONE)
	{
		log::error("{}: delete from {} failed: {}", m_name, table, sqlite3_errmsg(m_handle));
		return -1;
	}
	return sqlite3_changes64(m_handle);
}

std::vector<row> database::select(const std::string& table, const std::vector<std::string>& columns,
                                  const where& condition, int limit)
{
	const std::string column_list = columns.empty() ? "*" : column_name_list(columns);

	std::string sql = std::format("SELECT {} FROM {}", column_list, table);
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", placeholder_list(condition, " AND "));
	}
	if (limit > 0)
	{
		sql += std::format(" LIMIT {}", limit);
	}

	std::vector<row> results;
	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return results;
	}
	int index = 1;
	if (!bind_fields(statement.get(), condition, index, m_name, table))
	{
		return results;
	}

	while (sqlite3_step(statement.get()) == SQLITE_ROW)
	{
		row current;
		const int count = sqlite3_column_count(statement.get());
		for (int column = 0; column < count; ++column)
		{
			current[sqlite3_column_name(statement.get(), column)] = read_column(statement.get(), column);
		}
		results.push_back(std::move(current));
	}
	return results;
}

std::int64_t database::count(const std::string& table, const where& condition)
{
	std::string sql = std::format("SELECT COUNT(*) FROM {}", table);
	if (!condition.empty())
	{
		sql += std::format(" WHERE {}", placeholder_list(condition, " AND "));
	}
	prepared statement(m_handle, sql, m_name);
	if (statement.get() == nullptr)
	{
		return -1;
	}
	int index = 1;
	if (!bind_fields(statement.get(), condition, index, m_name, table))
	{
		return -1;
	}
	if (sqlite3_step(statement.get()) != SQLITE_ROW)
	{
		return -1;
	}
	return sqlite3_column_int64(statement.get(), 0);
}

database::transaction::transaction(database& owner)
	: m_owner(owner)
{
	if (!m_owner.exec_raw("BEGIN"))
	{
		m_done = true; // nothing to roll back
	}
}

database::transaction::~transaction()
{
	if (!m_done)
	{
		static_cast<void>(m_owner.exec_raw("ROLLBACK"));
	}
}

bool database::transaction::commit()
{
	if (m_done)
	{
		return false;
	}
	m_done = true;
	return m_owner.exec_raw("COMMIT");
}

} // namespace hb::shared::db
