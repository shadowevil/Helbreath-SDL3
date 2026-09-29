#pragma once

#include "shared/db/schemas.h"
#include "shared/util/claude_testing.h"

#include <schemata/core/identifier.h>
#include <schemata/model/model.h>

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::shared::db::models
{

	// THE SCHEMA, AS CODE. One schemata Model per database, and between them the only statement of
	// what these three files hold. `database::open` hands the matching model to
	// schemata::ensure_schema, which builds every table that is missing and widens every column that
	// has moved; anything destructive it refuses by name rather than applying
	// (.claude/docs/versioning/, .claude/design/decisions.md server data architecture).
	//
	// WHERE THIS CAME FROM. These models were generated ONCE from the live dev databases, not from the
	// 139 .sql migrations, because the live file is what a running server actually has - a chain of
	// ALTERs replayed from scratch does not always land on the same bytes. From here on the model is
	// the source of truth and is edited by hand; the .sql files stay in the tree as history and are
	// never replayed.
	//
	// A COLUMN'S TYPE IS ALSO READ BACK THROUGH THIS. `database::select` reads each cell with
	// schemata::read_column, which takes the type the MODEL declares rather than the storage class
	// SQLite happens to hold. A column missing from the model is therefore a column that cannot be
	// read correctly - which is the right pressure, since the model is meant to BE the schema.

	// The one collation these schemas name. Declared as an alias because collation names do not
	// correspond across engines; `NOCASE` is what SQLite calls it.
	inline constexpr std::string_view nocase_collation = "nocase";

	// Key text sizes no wire constant gives (C2a, plan sect. 2.1); measured maxima with room to spare.
	// spells.spell_name, every internal_name, archetype_presets.code (longest today: 25).
	inline constexpr int authored_name_max_length = 64;
	// localization's composite key, 576 bytes in utf8mb4 (longest today: 51 and 4).
	inline constexpr int localization_key_max_length = 128;
	inline constexpr int localization_locale_max_length = 16;
	// A data migration's filename stem (longest today: 23).
	inline constexpr int data_migration_id_max_length = 128;

	// Builds one schemata::Table. Deliberately tiny and deliberately chainable: a table reads as one
	// line per column, which is the only way 39 tables and 368 columns stay reviewable.
	//
	// EVERY COLUMN IS NOT NULL UNLESS null() FOLLOWS. That is the shape of these schemas - a nullable
	// column is the rare exception - so the default is the common case and the exception is visible.
	// NULL MEANS UNSET, and nothing else does: a column that can be genuinely absent is null(), never a
	// 0, -1 or '' standing in for it. A 0 or -1 that names a real state (items.effect_id = 0 "no
	// effect", creature_spawns.facing = -1 "random") is a value, not a sentinel, and stays NOT NULL.
	//
	// EVERY TABLE IS STRICT (user decision, 2026-09-16), and the builder makes that the default rather
	// than something a table remembers to ask for: a STRICT table refuses a value of the wrong storage
	// class from ANY writer - a fixture, a hand-typed UPDATE, a script - where an ordinary SQLite table
	// would keep 'abc' in an INTEGER column and hand it back later as a silent 0.
	//
	// THE BINDING SCHEMA STANDARDS (user, 2026-09-16; `.claude/agents/sql.md`, Binding rules):
	//   1. Every table has a primary key.
	//   2. No key column is ever NULL, whatever SQLite allows - every primary-key column, and every
	//      column named by unique() or unique_index().
	//   3. Every foreign-key column is indexed: it is the leftmost column of some index, of a unique
	//      key, or of the primary key.
	//   4. Every on/off flag carries flag() - CHECK (<column> IN (0, 1)).
	//   5. Every stored timestamp is INTEGER Unix seconds; a duration carries its unit in its name.
	// Schemata's Model::validate() already refuses a table with no primary key and a nullable
	// primary-key column, which covers (1) and the primary-key half of (2); not duplicated here. It does
	// NOT refuse a nullable UNIQUE column, since that is legal SQL in general - SQLite lets any number of
	// NULLs past a UNIQUE constraint - so the unique-key half of (2) is this project's own rule, and so is
	// (3). table_builder::take() checks both. (4) and (5) are about what a column MEANS, which no builder
	// can see; they are held by review.
	class table_builder
	{
	public:
		explicit table_builder(std::string name)
		{
			m_table.name = std::move(name);
			m_table.strict = true;
		}

		// -- column declaration. Each appends a column and makes it the one the modifiers below act on.

		// Every integer column is a SIGNED 64-bit integer, which is what SQLite stores. A column that
		// refuses negatives says so with check("<column> >= 0") - the same clause its CREATE TABLE
		// carries - rather than by being declared unsigned.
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

		// SQLite's rowid alias: a LONE primary key column declared exactly INTEGER, which the engine
		// fills in when an insert leaves it out. Never on a composite key, and never on a TEXT key -
		// the engine generates neither, and claiming it would have the differ see drift for ever.
		//
		// Written as a plain `INTEGER PRIMARY KEY`. The engine hands out max(id) + 1, so the id of a
		// deleted top row CAN come back for the next insert. That is fine for a key nothing outside its
		// own database points at - within one file a foreign key removes or refuses the rows that would
		// dangle - and for authored content whose ids are written out explicitly by the seed.
		// AUTO_INCREMENT on MySQL, so never with check() (ER 3818); a key always written explicitly is
		// key() alone (plan sect. 2.3).
		table_builder& rowid()
		{
			last().identity = true;
			return *this;
		}

		// A rowid alias that is NEVER handed out twice: `INTEGER PRIMARY KEY AUTOINCREMENT`, which keeps
		// the high-water mark in sqlite_sequence so deleting the top row does not free its id.
		//
		// FOR A KEY ANOTHER DATABASE POINTS AT. SQLite cannot enforce a foreign key between files, so a
		// reference from gamedata.db into player.db is only guarded, never tied (`.claude/agents/sql.md`,
		// Binding rules) - and a reused id would make a stale reference silently resolve to somebody
		// else's character. AUTOINCREMENT is what closes that.
		//
		// It decides how a table is WRITTEN, not how one is compared: schemata matches a live key with or
		// without the keyword, so adding it here never rebuilds an existing table. Only a database built
		// from the model gets it - which, for player.db, is every one (it is rebuilt, not migrated).
		table_builder& autoincrement()
		{
			last().identity = true;
			last().autoincrement = true;
			return *this;
		}

		// A single-column UNIQUE.
		//
		// The legacy chain wrote every UNIQUE INSIDE a CREATE TABLE, which SQLite backs with an automatic
		// index (sqlite_autoindex_<table>_N) that cannot be dropped while the constraint stands. schemata
		// matches a model's uniqueness against that index by its columns, so a table that still has one
		// keeps it until something rebuilds the table. A table BUILT or REBUILT from this model - every
		// table since the 2026-09-16 STRICT pass - carries the same guarantee as a separate
		// `CREATE UNIQUE INDEX UX_<table>_<column>` instead: equal enforcement, and the collation the index
		// compares under is the column's own, so a NOCASE column stays case-insensitively unique either way.
		table_builder& unique()
		{
			last().unique = true;
			return *this;
		}

		// A CHECK on this column, as raw SQL: the expression alone, without the CHECK keyword or its
		// parentheses - "ordinal >= 1", never "CHECK (ordinal >= 1)".
		//
		// COPIED FROM THE STORED CREATE TABLE, NOT FROM THE MIGRATION FILES. A file's CREATE TABLE may
		// belong to a table that was rebuilt since, and a guard table's CHECK is an assertion that never
		// reached a real table; `sqlite_master` is what the database actually enforces. schemata
		// compares the expression on its normalised tokens, so spacing, quoting and keyword case do not
		// have to match the stored text - only the rule does.
		//
		// `.check()` holds ONE expression per column. Two rules on the same column may be AND-joined
		// into that one expression, or split into a column check here plus a table_check() below - since
		// rc.4 either spelling here matches either spelling the table stores. It splits a CHECK at
		// its top-level AND on both sides, and counts a declared CHECK as present once every one of its
		// AND-split terms is found among the stored ones, so an AND-joined model expression compares
		// equal to the same rule stored as two separate CHECK clauses, and the reverse compares equal
		// too - a stored AND-joined CHECK against a column check plus a table_check(). Measured both
		// ways, with no drift and 0 applied. BETWEEN, OR and NOT are NOT split: `x BETWEEN 0 AND 10`
		// against `x >= 0 AND x <= 10` is a destructive rebuild in both directions, so a rule stored
		// in one of those shapes has to be declared in that same shape.
		// None does today: every column in the three databases carries at most one CHECK clause.
		//
		// `<column> >= 0` on an integer is ALSO how schemata spells an unsigned column on SQLite, and
		// its reader, having no model, takes every such clause back as one. rc.4 widened the differ's rule:
		// the model now decides what `x >= 0` means wherever it appears, including inside a table_check()
		// or folded into a larger AND, and a signed member declaring the same CHECK shows no drift there
		// too, not only as a plain column check.
		// The hazard, measured: a signed member whose model declares NO check, against a stored plain
		// column `CHECK (x >= 0)`, is reported as widening - `[   widening] rebuild table 't' (alter
		// column 't.x': uint64 -> int64 (drops the CHECK that kept it unsigned))` - and a DEFAULT
		// ensure_schema() APPLIES it, dropping the CHECK; widening is not destructive, so it needs no
		// opt-in. The same rule written as a table constraint, or folded into a conjunction, is left alone
		// when the model omits it - only the plain column-level form triggers the rebuild. So every stored
		// column-level `>= 0` CHECK must be declared in the model: a guard added in SQL and forgotten here
		// is silently dropped at startup. All 40 such columns in world.db declare theirs today.
		//
		// A rule naming a second column is not a column's: it goes through table_check() below.
		table_builder& check(std::string expression)
		{
			last().check = std::move(expression);
			return *this;
		}

		// An on/off flag: CHECK (<column> IN (0, 1)), the binding shape for every one of them. Spelled
		// once here so no table can write `IN (1, 0)` or `BETWEEN 0 AND 1`, neither of which the differ
		// would match against the other.
		table_builder& flag()
		{
			return check(last().name + " IN (0, 1)");
		}

		table_builder& nocase()
		{
			last().collation = std::string(nocase_collation);
			return *this;
		}

		// VARCHAR(n) on MySQL, required on every key, unique or indexed text column (plan sect. 2.1).
		// STRICT SQLite keeps TEXT and does not enforce it, so the writer refuses longer values.
		table_builder& max_length(int length)
		{
			last().max_length = length;
			return *this;
		}

		// Raw SQL for the column default, emitted verbatim into CREATE TABLE. Schemata deliberately
		// never DIFFS a default - engines rewrite them on the way in - so this decides what a fresh
		// database gets and changes nothing about one that already exists.
		table_builder& defaults(std::string sql)
		{
			last().default_sql = std::move(sql);
			return *this;
		}

		// -- table level.

		// A CHECK over the row rather than one column: any rule that names a second column.
		//
		// `name` is written into a database this model builds (CONSTRAINT <name> CHECK (...)) and takes
		// no part in matching - schemata recognises the rule by its expression - so a table whose stored
		// CREATE TABLE carries the same rule unnamed, or on one of its columns, matches it as it is.
		table_builder& table_check(std::string name, std::string expression)
		{
			m_table.checks.push_back(schemata::TableCheck{std::move(name), std::move(expression)});
			return *this;
		}

		// A foreign key. ON UPDATE is NO ACTION everywhere in these schemas, so it is not a parameter.
		//
		// THE NAME IS ONLY A LABEL ON SQLITE, BUT IT MUST BE ONE validate() ACCEPTS. The legacy chain
		// wrote every key inline and unnamed; a table built or rebuilt from this model stores it as
		// CONSTRAINT "<name>". schemata matches a key on its columns and target either way - never on a
		// name - so the name chosen here cannot cause drift.
		//
		// LEFT-EMPTY DOES NOT WORK HERE, EVEN AT v0.1.0-rc.4. Model::resolve_references() will fill an
		// empty ForeignKey::name, but only on the branch where it ALSO resolves referenced_table from
		// a std::type_index left by the entity-based belongs_to() path; it skips a key whose
		// referenced_table is already set ("continue; // already resolved") before it ever looks at
		// the name. This builder sets referenced_table directly, never through an entity, so that
		// fill-in never runs for us and an empty name reaches validate() unfilled, which still refuses
		// it: "identifier is empty" (checked directly against rc.4).
		//
		// So the name is generated here, but through schemata::generated_identifier() (now public,
		// <schemata/core/identifier.h>) rather than a hand-rolled cut - the same call
		// resolve_references() itself would have made on the path that does reach it, on the same
		// FK_<table>_<referenced table>_<column> text. A name that fits is returned unchanged; the one
		// key here that does not (status_effect_damage_modifiers -> status_effects on
		// status_effect_id, 65 characters) is shortened to 55 characters plus `_` and eight hex digits
		// of the whole name's hash rather than a blind substr, so two long names that happen to share a
		// start still come out different.
		table_builder& references(std::string column, std::string referenced_table,
		                          std::string referenced_column, schemata::ReferentialAction on_delete)
		{
			std::vector<std::string> columns;
			columns.push_back(std::move(column));
			std::vector<std::string> referenced_columns;
			referenced_columns.push_back(std::move(referenced_column));
			return add_foreign_key(std::move(columns), std::move(referenced_table),
			                       std::move(referenced_columns), on_delete);
		}

		// A foreign key over more than one column: `FOREIGN KEY (a, b) REFERENCES t (x, y)`.
		//
		// A DIFFERENT NAME, NOT AN OVERLOAD OF references(). Both would take four arguments whose first
		// three convert from a braced list or a string literal, and MSVC refuses `references({"a", "b"},
		// ...)` as ambiguous (C2668) - a braced list of two literals is also a valid std::string (the
		// iterator-pair constructor). A name the call site cannot mistake removes the question.
		//
		// WHAT IT IS FOR HERE: a table carrying a REDUNDANT copy of a relationship - character_id AND
		// account_id - ties the two together through the parent, `(character_id, account_id) ->
		// characters(id, account_id)`, so the database refuses a row whose account is not the
		// character's (`.claude/agents/sql.md`, Binding rules). The parent must hold a unique key over
		// exactly those columns (unique_index), or SQLite refuses every write to the child with
		// "foreign key mismatch".
		//
		// A child row with a NULL in ANY of the columns is not checked at all - SQLite's MATCH SIMPLE -
		// which is what lets player_items keep account storage as character_id NULL.
		table_builder& references_composite(std::vector<std::string> columns, std::string referenced_table,
		                                    std::vector<std::string> referenced_columns,
		                                    schemata::ReferentialAction on_delete)
		{
			return add_foreign_key(std::move(columns), std::move(referenced_table),
			                       std::move(referenced_columns), on_delete);
		}

		// An index the schema created with CREATE INDEX. Never the index SQLite makes for a PRIMARY
		// KEY: that one is the key, not a separate object, and key() already says it.
		table_builder& index(std::string name, std::vector<std::string> columns)
		{
			m_table.indexes.push_back(schemata::Index{std::move(name), std::move(columns), false});
			return *this;
		}

		// A UNIQUE over more than one column - the table constraint `UNIQUE (a, b)` - or a unique index
		// the schema created by name. Matched like unique() above: an existing table's constraint over
		// the same columns IN THE SAME ORDER satisfies it, and a database this model builds gets a
		// unique index under `name`. Composite names follow schemata's own UX_<table>_<column>... form.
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

		// The shared body of references() and references_composite().
		//
		// THE NAME IS ONLY A LABEL ON SQLITE, BUT IT MUST BE ONE validate() ACCEPTS - see references().
		// A composite key's name joins every column, so it is the likeliest to pass 64 characters, and
		// generated_identifier() shortens it the same deterministic way.
		table_builder& add_foreign_key(std::vector<std::string> columns, std::string referenced_table,
		                               std::vector<std::string> referenced_columns,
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
			m_table.foreign_keys.push_back(std::move(key));
			return *this;
		}

		[[nodiscard]] schemata::Column& last()
		{
			return m_table.columns.back();
		}

		// The unique-key half of the standard block above: a unique() column or a column named by
		// unique_index() must never be nullable, in whichever order unique()/null() were called and
		// regardless of whether the column was declared before or after the unique_index() call - this
		// runs once the table is complete, not per call, so declaration order cannot dodge it.
		//
		// Schemata's own validate() already refuses a missing primary key and a nullable primary-key
		// column, so neither is repeated here.
		void check_unique_columns_not_nullable() const
		{
			for (const schemata::Column& column : m_table.columns)
			{
				if (column.unique && column.nullable)
				{
					throw std::runtime_error(
						"table '" + m_table.name + "' column '" + column.name +
						"' is unique() and null(): SQLite lets any number of NULLs past a UNIQUE, "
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
							column_name + "', which is null(): SQLite lets any number of NULLs past a UNIQUE, "
							"so a unique key column may never be nullable");
					}
				}
			}
		}

		// Standard (3): a foreign key's leading column is the leftmost column of an index, of a unique
		// key, or of the primary key. Without one, every DELETE or key change on the PARENT scans the
		// whole child table to enforce the key - which is quadratic the day somebody deletes a parent's
		// rows in bulk, and invisible until then.
		//
		// The leading column is enough: SQLite probes the child with the key's columns in order, and an
		// index that starts with the first of them narrows the probe to the rows that can match.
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

	// Declares the one collation alias these schemas use. Called by each model before it adds a table,
	// because a model naming a collation it has not mapped is refused by validate().
	// MySQL: utf8mb4_0900_as_ci - case-insensitive, accent-sensitive like NOCASE (plan sect. 2.2).
	inline void declare_collations(schemata::Model& model)
	{
		model.collation(nocase_collation, schemata::Dialect::sqlite, "NOCASE");
		model.collation(nocase_collation, schemata::Dialect::mysql, "utf8mb4_0900_as_ci");
	}

	// The legacy chain's history table, identical in all three databases and so declared once. Written
	// only by database.cpp (the synthetic baseline row); see database.h, migration_table.
	//
	// applied_at IS UNIX SECONDS (standard 5). It was UTC text, "YYYY-MM-DD HH:MM:SS", and a database
	// that still holds text is converted by database::open before the schema pass rebuilds the column -
	// a STRICT INTEGER column would refuse the text outright.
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

	// The data-migration table, identical in all three databases and so also declared once.
	inline constexpr std::string_view data_migration_checksum_table = "data_migration_checksums";

	// WHAT A DATA MIGRATION'S FILE LOOKED LIKE THE LAST TIME THIS DATABASE VERIFIED IT: the FNV-1a 64
	// of the file's BYTES, keyed on the migration's id (its filename stem). Written only by
	// database::apply_data_migrations.
	//
	// IT EXISTS SO THAT A BOOT WITH NOTHING TO APPLY DOES NO WORK. The authority on whether a migration
	// has run, and on whether its content changed since, is still schemata's own `__schemata_migrations`
	// - but the checksum recorded there is of the migration's STATEMENTS, and reproducing it means
	// splitting a 2 MB seed file into 260 of them. That cost 354 ms of every single boot in Debug (45 ms
	// in Release) to reach the answer "nothing to do". Hashing the bytes costs 2 ms, so the runner
	// compares bytes first and hands schemata only a file whose bytes are not the ones already accepted.
	//
	// A CACHE, NOT A RECORD. A row is written after schemata has accepted the file, so a missing or
	// stale row costs exactly one split and is corrected on the spot, and deleting every row is safe.
	// THE GUARD DOES NOT LIVE HERE: a file whose bytes differ is split and handed over, and it is still
	// schemata that compares its STATEMENTS against what it recorded and refuses the edited ones. So an
	// edit that changes only comments or whitespace is accepted here exactly as it was before, at the
	// cost of one split, and an edit that changes a statement is refused exactly as it was before.
	[[nodiscard]] inline schemata::Table data_migration_checksums_table()
	{
		// BRACES, NOT PARENTHESES: `t(std::string(name))` is the most vexing parse - it declares a
		// function taking a std::string called `name`, and the first use of `t` then fails to compile.
		table_builder t{std::string(data_migration_checksum_table)};
		t.text("migration_id").key().max_length(data_migration_id_max_length);
		t.text("file_checksum");
		return t.take();
	}

	// The three models, each built once on first use.
	[[nodiscard]] const schemata::Model& world_model();
	[[nodiscard]] const schemata::Model& gamedata_model();
	[[nodiscard]] const schemata::Model& player_model();

	[[nodiscard]] inline const schemata::Model& model_for(schema_kind kind)
	{
		switch (kind)
		{
		case schema_kind::world:
			return world_model();
		case schema_kind::gamedata:
			return gamedata_model();
		case schema_kind::player:
			return player_model();
		}
		return world_model();
	}

} // namespace hb::shared::db::models

namespace hb::shared::db
{

#ifdef DEF_CLAUDE_TESTING
	// Every validate(Dialect::mysql) problem in the three models, prefixed "world: " etc.; empty is clean.
	// Test hook for the world self-test (plan P3); validate() does not catch ER 3818.
	[[nodiscard]] inline std::vector<std::string> mysql_model_problems()
	{
		std::vector<std::string> problems;
		for (const schema_kind kind : {schema_kind::world, schema_kind::player, schema_kind::gamedata})
		{
			for (const std::string& problem : models::model_for(kind).validate(schemata::Dialect::mysql))
			{
				problems.push_back(std::string(database_key(kind)) + ": " + problem);
			}
		}
		return problems;
	}
#endif

} // namespace hb::shared::db
