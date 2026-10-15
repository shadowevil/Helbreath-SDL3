#pragma once

#include "shared/db/database.h"
#include "shared/db/schemas.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The offline demo's database (HB-0568): the baked snapshot of the three schemas (demo/tools/bake_snapshot.ps1 ->
// content/snapshot.json), held in memory. snapshot_connection.cpp and snapshot_database.cpp replace
// src/shared/db/connection.cpp and database.cpp at link time. The demo saves nothing (persistence runs on
// volatile_persistence_backend), so the snapshot is read-only but for single-row inserts: the boot's character
// creation and the sky's first rows. Every other write fails loudly.

namespace hb::demo::db
{

	// The facade's four cell types (the server models use no other).
	enum class cell_type
	{
		int64,
		real,
		text,
		blob,
	};

	using stored_row = std::vector<hb::shared::db::value>;

	struct snapshot_table
	{
		std::string name;
		std::vector<std::string> columns;
		std::vector<cell_type> types;
		// What an insert that leaves a column out stores there: its DEFAULT (NULL when it has none). A column whose
		// default is an expression is marked, and an insert leaving it out is refused.
		std::vector<hb::shared::db::value> defaults;
		std::vector<bool> default_is_expression;
		std::optional<std::size_t> auto_column; // the AUTO_INCREMENT column, if any
		std::int64_t next_auto_value = 1;       // only ever grows: a generated id is never reused
		std::vector<std::size_t> primary_key;
		std::vector<std::vector<std::size_t>> unique_keys;
		std::vector<stored_row> rows; // kept in primary-key order

		// The position of `name`, compared without regard to ASCII case (MySQL's column names).
		[[nodiscard]] std::optional<std::size_t> find_column(std::string_view name) const;
		// Where `row` belongs in primary-key order (the first row not ordered before it).
		[[nodiscard]] std::vector<stored_row>::iterator position_for(const stored_row& row);
		// True when a stored row other than `self` holds `row`'s primary key or one of its unique keys.
		[[nodiscard]] bool collides(const stored_row& row, const stored_row* self) const;
	};

	struct snapshot_schema
	{
		std::string name;
		std::vector<std::string> applied_data_migrations;
		std::map<std::string, snapshot_table> tables;
	};

	// The process's one snapshot, shared by every connection; every table access holds mutex().
	class snapshot_store
	{
	public:
		[[nodiscard]] static snapshot_store& instance();

		// Loads the file once; later calls answer whether the first load succeeded. False after logging.
		[[nodiscard]] bool load();
		[[nodiscard]] snapshot_schema* schema(hb::shared::db::schema_kind kind);
		[[nodiscard]] std::mutex& mutex()
		{
			return m_mutex;
		}

	private:
		std::mutex m_mutex;
		bool m_attempted = false;
		bool m_loaded = false;
		std::array<snapshot_schema, hb::shared::db::schema_kind_count> m_schemas;
	};

	// ASCII case-insensitive equality: MySQL's column names and its text collation.
	[[nodiscard]] bool same_ascii(std::string_view a, std::string_view b);
	// A WHERE equality: text compared case-insensitively, and NULL equal to nothing.
	[[nodiscard]] bool cells_equal(const hb::shared::db::value& a, const hb::shared::db::value& b);

} // namespace hb::demo::db

// The driver types the facade headers only forward-declare. The demo links no Schemata, so these are their only
// definitions in the exe: empty, since the snapshot needs nothing of either.
namespace schemata
{
	class Model
	{
	};

	class RowView
	{
	};
}

namespace schemata::driver
{
	class Connection
	{
	};
}
