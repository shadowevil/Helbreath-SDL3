#pragma once

#include <schemata/core/identifier.h>
#include <schemata/model/model.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::shared::schema::models
{

	// THE SCHEMA, AS CODE: one schemata Model per schema, edited by hand and never replayed from the legacy .sql chain. A
	// column missing here cannot be read back: cells are typed by the model.

	// The case-insensitive collation these schemas name, as a model alias; declare_collations() maps it.
	inline constexpr std::string_view nocase_collation = "nocase";
	inline constexpr std::string_view mysql_nocase_collation = "utf8mb4_0900_as_ci";

	// Key text sizes no wire constant gives (C2a, plan sect. 2.1); measured maxima with room to spare.
	// spells.spell_name, every internal_name, archetype_presets.code (longest today: 25).
	inline constexpr int authored_name_max_length = 64;
	// localization's composite key, 576 bytes in utf8mb4 (longest today: 51 and 4).
	inline constexpr int localization_key_max_length = 128;
	inline constexpr int localization_locale_max_length = 16;
	// The collation alias every table defaults to on MySQL: binary comparison, so a text value compares
	// byte for byte unless its column asks for nocase (P4 brief, "Names and config").
	inline constexpr std::string_view binary_collation = "bin";
	inline constexpr std::string_view mysql_binary_collation = "utf8mb4_0900_bin";

	// Builds one schemata::Table, a chainable line per column. NOT NULL unless null() follows; NULL means unset, never a
	// 0 or '' sentinel. Binding standards: .claude/agents/sql.md.
	class table_builder
	{
	public:
		explicit table_builder(std::string name)
		{
			m_table.name = std::move(name);
		}

		// -- column declaration. Each appends a column and makes it the one the modifiers below act on.

		// Every integer column is a signed BIGINT; a column that refuses negatives says so with check("<column> >= 0").
		table_builder& integer(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::int64);
		}

		table_builder& real(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::real);
		}

		table_builder& text(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::text);
		}

		table_builder& blob(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::blob);
		}

		// -- modifiers, applied to the column declared last.

		table_builder& null()
		{
			last().nullable = true;
			return *this;
		}

		// Part of the primary key. Called on more than one column to declare a composite key.
		table_builder& key()
		{
			last().primary_key = true;
			return *this;
		}

		// A LONE integer primary key the engine fills in (AUTO_INCREMENT): never composite, TEXT or with check() (ER
		// 3818); an explicit key is key() alone (plans/mysql_transition.md sect. 2.3).
		table_builder& rowid()
		{
			last().identity = true;
			return *this;
		}

		// A single-column UNIQUE, built as the unique index UX_<table>_<column>. The index compares under
		// the column's own collation, so a nocase() column is unique case-insensitively.
		table_builder& unique()
		{
			last().unique = true;
			return *this;
		}

		// A CHECK on this column as raw SQL, expression only ("ordinal >= 1"); one per column, a rule over a second
		// column is table_check(). Schemata splits top-level ANDs, not BETWEEN/OR/NOT.
		table_builder& check(std::string expression)
		{
			last().check = std::move(expression);
			return *this;
		}

		// An on/off flag: CHECK (<column> IN (0, 1)), the one binding spelling (the differ would not match `IN (1, 0)`).
		table_builder& flag()
		{
			return check(last().name + " IN (0, 1)");
		}

		table_builder& nocase()
		{
			last().collation = std::string(nocase_collation);
			return *this;
		}

		// VARCHAR(n), required on every key, unique or indexed text column (plan sect. 2.1). The server's
		// writers refuse a longer value before it is sent (C2a).
		table_builder& max_length(int length)
		{
			last().max_length = length;
			return *this;
		}

		// Raw SQL for the column default, verbatim into CREATE TABLE; schemata never diffs a default, so only a fresh
		// database gets it.
		table_builder& defaults(std::string sql)
		{
			last().default_sql = std::move(sql);
			return *this;
		}

		// -- table level.

		// A CHECK over the row rather than one column. `name` is written into a database this model builds and takes no
		// part in matching: schemata recognises the rule by its expression.
		table_builder& table_check(std::string name, std::string expression)
		{
			m_table.checks.push_back(schemata::TableCheck{std::move(name), std::move(expression)});
			return *this;
		}

		// A foreign key (ON UPDATE is NO ACTION everywhere). The NAME is part of the key on MySQL: a rename is a
		// destructive drop + add until schemata R36. FK_<table>_<ref>_<columns>, shortened past 64 chars.
		table_builder& references(std::string column, std::string referenced_table,
		                          std::string referenced_column, schemata::ReferentialAction on_delete)
		{
			std::vector<std::string> columns;
			columns.push_back(std::move(column));
			std::vector<std::string> referenced_columns;
			referenced_columns.push_back(std::move(referenced_column));
			return add_foreign_key(std::move(columns), {}, std::move(referenced_table),
			                       std::move(referenced_columns), on_delete);
		}

		// A foreign key over several columns, named apart since an overload of references() is ambiguous to MSVC (C2668).
		// Ties a redundant character_id + account_id pair to the parent; a NULL column skips the check.
		table_builder& references_composite(std::vector<std::string> columns, std::string referenced_table,
		                                    std::vector<std::string> referenced_columns,
		                                    schemata::ReferentialAction on_delete)
		{
			return add_foreign_key(std::move(columns), {}, std::move(referenced_table),
			                       std::move(referenced_columns), on_delete);
		}

		// A foreign key into ANOTHER schema by its bound alias ("world" or "player", never a physical name, so the
		// fingerprint is the same in hb_* and hb_verify_*); ensure.cpp checks the referenced columns.
		table_builder& references_in(std::string column, std::string schema_alias, std::string referenced_table,
		                             std::string referenced_column, schemata::ReferentialAction on_delete)
		{
			std::vector<std::string> columns;
			columns.push_back(std::move(column));
			std::vector<std::string> referenced_columns;
			referenced_columns.push_back(std::move(referenced_column));
			return add_foreign_key(std::move(columns), std::move(schema_alias), std::move(referenced_table),
			                       std::move(referenced_columns), on_delete);
		}

		// The composite form of references_in(), named apart for the reason references_composite() is.
		table_builder& references_composite_in(std::vector<std::string> columns, std::string schema_alias,
		                                       std::string referenced_table,
		                                       std::vector<std::string> referenced_columns,
		                                       schemata::ReferentialAction on_delete)
		{
			return add_foreign_key(std::move(columns), std::move(schema_alias), std::move(referenced_table),
			                       std::move(referenced_columns), on_delete);
		}

		// A secondary index. Never the primary key's own: key() already says that one.
		table_builder& index(std::string name, std::vector<std::string> columns)
		{
			m_table.indexes.push_back(schemata::Index{std::move(name), std::move(columns), false});
			return *this;
		}

		// A UNIQUE over more than one column, or a unique index by name: an existing constraint over the same columns in
		// the same order satisfies it.
		table_builder& unique_index(std::string name, std::vector<std::string> columns)
		{
			m_table.indexes.push_back(schemata::Index{std::move(name), std::move(columns), true});
			return *this;
		}

		[[nodiscard]] schemata::Table take()
		{
			check_unique_columns_not_nullable();
			check_foreign_keys_indexed();
			return std::move(m_table);
		}

	private:
		table_builder& add(std::string name, schemata::ColumnType type)
		{
			schemata::Column column;
			column.name = std::move(name);
			column.type = type;
			m_table.columns.push_back(std::move(column));
			return *this;
		}

		// The shared body of references(), references_composite() and their _in forms; an empty `schema_alias` is a key
		// into this schema. The name is part of the key (see references()).
		table_builder& add_foreign_key(std::vector<std::string> columns, std::string schema_alias,
		                               std::string referenced_table, std::vector<std::string> referenced_columns,
		                               schemata::ReferentialAction on_delete)
		{
			std::string name = "FK_" + m_table.name + "_" + referenced_table;
			for (const std::string& column : columns)
			{
				name += "_" + column;
			}

			schemata::ForeignKey key;
			key.name = schemata::generated_identifier(std::move(name), schemata::Dialect::mysql);
			key.columns = std::move(columns);
			key.referenced_table = std::move(referenced_table);
			key.referenced_columns = std::move(referenced_columns);
			key.on_delete = on_delete;
			key.referenced_schema = std::move(schema_alias);
			m_table.foreign_keys.push_back(std::move(key));
			return *this;
		}

		[[nodiscard]] schemata::Column& last()
		{
			return m_table.columns.back();
		}

		// The unique-key half of standard (2), checked once the table is complete so declaration order cannot dodge it;
		// validate() already refuses a missing or nullable primary key.
		void check_unique_columns_not_nullable() const
		{
			for (const schemata::Column& column : m_table.columns)
			{
				if (column.unique && column.nullable)
				{
					throw std::runtime_error(
						"table '" + m_table.name + "' column '" + column.name +
						"' is unique() and null(): a UNIQUE index lets any number of NULLs past it, "
						"so a unique key column may never be nullable");
				}
			}

			for (const schemata::Index& index : m_table.indexes)
			{
				if (!index.unique)
				{
					continue;
				}

				for (const std::string& column_name : index.columns)
				{
					const schemata::Column* column = m_table.find_column(column_name);
					if (column != nullptr && column->nullable)
					{
						throw std::runtime_error(
							"table '" + m_table.name + "' unique_index '" + index.name + "' names column '" +
							column_name + "', which is null(): a UNIQUE index lets any number of NULLs past it, "
							"so a unique key column may never be nullable");
					}
				}
			}
		}

		// Standard (3): a foreign key's leading column must lead an index, unique key or the primary key, or a change to
		// the parent scans the whole child table. Leading column only; InnoDB indexes the rest.
		void check_foreign_keys_indexed() const
		{
			for (const schemata::ForeignKey& key : m_table.foreign_keys)
			{
				if (key.columns.empty())
				{
					continue;
				}
				const std::string& leading = key.columns.front();
				if (!is_leftmost_indexed(leading))
				{
					throw std::runtime_error(
						"table '" + m_table.name + "' foreign key '" + key.name + "' stands on column '" +
						leading + "', which leads no index, unique key or primary key: index it, or every "
						"change to '" + key.referenced_table + "' scans this table");
				}
			}
		}

		[[nodiscard]] bool is_leftmost_indexed(const std::string& column_name) const
		{
			const std::vector<const schemata::Column*> key_columns = m_table.key_columns();
			if (!key_columns.empty() && key_columns.front()->name == column_name)
			{
				return true;
			}

			const schemata::Column* column = m_table.find_column(column_name);
			if (column != nullptr && column->unique)
			{
				return true;
			}

			for (const schemata::Index& index : m_table.indexes)
			{
				if (!index.columns.empty() && index.columns.front() == column_name)
				{
					return true;
				}
			}
			return false;
		}

		schemata::Table m_table;
	};

	// Declares the collation aliases and the table default (binary) every model needs before it adds a table; nocase is
	// utf8mb4_0900_as_ci (plans/mysql_transition.md sect. 2.2).
	inline void declare_collations(schemata::Model& model)
	{
		model.collation(nocase_collation, schemata::Dialect::mysql, mysql_nocase_collation);
		model.collation(binary_collation, schemata::Dialect::mysql, mysql_binary_collation);
		model.default_collation(binary_collation);
	}

	// The legacy chain's history table, identical in all three schemas and written only by hb_schema
	// (shared/db/database.h, migration_table); applied_at is Unix seconds.
	[[nodiscard]] inline schemata::Table schema_migrations_table()
	{
		table_builder t("schema_migrations");
		t.integer("version").key().rowid();
		t.text("release_version");
		t.text("description");
		t.text("checksum");
		t.integer("applied_at");
		t.text("applied_by_build");
		t.integer("backfilled").defaults("0").flag();
		return t.take();
	}

	// The table every schema carries naming the channel that created it (DEV, TEST, PROD), so a server never adopts
	// another channel's schema: one row; key() without rowid() lets the CHECK stand.
	inline constexpr std::string_view environment_table = "database_environment";
	inline constexpr std::int64_t environment_row_id = 1;

	[[nodiscard]] inline schemata::Table database_environment_table()
	{
		// BRACES, NOT PARENTHESES: `t(std::string(name))` is the most vexing parse.
		table_builder t{std::string(environment_table)};
		t.integer("id").key().check("id = 1");
		// hb::shared::channel_name(): "DEV", "TEST" or "PROD".
		t.text("channel");
		// Unix seconds.
		t.integer("created_at");
		return t.take();
	}

	// The three models, each built once on first use.
	[[nodiscard]] const schemata::Model& world_model();
	[[nodiscard]] const schemata::Model& gamedata_model();
	[[nodiscard]] const schemata::Model& player_model();

} // namespace hb::shared::schema::models
