#pragma once

#include "shared/game/affix.h"
#include "shared/game/map_file.h"
#include "shared/net/protocol.h"
#include "shared/util/password.h"

#include <schemata/model/model.h>

#include <cstdint>
#include <format>
#include <limits>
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

	// player: sized by their wire fields (C2a); the login server refuses anything longer.
	inline constexpr int account_name_max_length = static_cast<int>(hb::shared::net::account_name_size);
	inline constexpr int account_email_max_length = static_cast<int>(hb::shared::net::account_email_size);
	inline constexpr int character_name_max_length = static_cast<int>(hb::shared::net::character_name_size);

	// world: chat commands (HB-0478); localization keys and the invoker word.
	inline constexpr int role_name_key_max_length = 64;
	inline constexpr int chat_command_invoker_max_length = 32;
	inline constexpr int chat_command_name_key_max_length = 64;
	inline constexpr int chat_command_description_key_max_length = 96;

	// logistics: chat_messages.message, the chat wire cap in bytes (HB-0562).
	inline constexpr int chat_message_max_length = static_cast<int>(hb::shared::net::chat_wire_text_size);

	// player: chat_command_log.arguments, the joined argument values (HB-0478).
	inline constexpr int chat_command_log_arguments_max_length = 255;

	// player: the connection ledger and bans (HB-0886). A machine part, generic set or account-machine id is an
	// HMAC-SHA256 digest; the account token is 16 random bytes; an IP is text up to the longest IPv6 form.
	inline constexpr int machine_digest_bytes = static_cast<int>(hb::shared::password::sha256_digest_bytes);
	inline constexpr int account_token_bytes = 16;
	inline constexpr int ip_address_max_length = 45;
	inline constexpr int ban_reason_max_length = 200;
	inline constexpr int ban_note_max_length = 500;

	// player: mail_letters (HB-0605), the letter's byte caps on the wire; the visible caps (64 and 512) are the server's.
	inline constexpr int mail_subject_max_length = 256;
	inline constexpr int mail_body_max_length = 2048;

	// world: a map's internal name is the .map file's fixed field less its NUL: 31 characters.
	inline constexpr int map_internal_name_max_length = static_cast<int>(hb::shared::game::map_internal_name_size) - 1;

	// world: the highest character level. Mirrors the shipped setting experience.max_level (160), not a shared constant;
	// any level limit a table states (an item's required level, a map's level cap) is bounded by it.
	inline constexpr int character_level_max = 160;

	// world: items.required_* limits (HB-0775). The stat cap mirrors the per-stat cap (stat_cap_per, 200).
	inline constexpr int item_required_level_max = character_level_max;
	inline constexpr int item_required_stat_max = 200;

	// world: a placed object's tile travels as int16 (object_appeared), so gameobject_spawns refuses a wider one.
	inline constexpr std::int64_t gameobject_tile_max = std::numeric_limits<std::int16_t>::max();
	// world: a footprint offset from the placement tile. The widest object art (1134x1110 px) reaches 18 tiles from
	// its anchor; 32 leaves room without admitting a typo of hundreds.
	inline constexpr std::int64_t gameobject_footprint_offset_limit = 32;
	// world: a harvest drop chance is stated in permille (parts per thousand), so 1000 is certain.
	inline constexpr int drop_chance_permille_max = 1000;

	// world (HB-0676): a map's rock spawner settings. rock_density is a percentage of the full rock cap (0 = no rocks);
	// rock_tier is the map's top rock tier (0 = none), and the tier weights roll every tier from 1 up to it.
	inline constexpr int rock_density_max = 100;
	inline constexpr int rock_tier_max = 5;
	// world (HB-0815): a map's herb spawner density, a percentage of the full herb cap (0 = no herbs).
	inline constexpr int herb_density_max = 100;
	// world (HB-0834): a map's herb regrowth player count. 0 = herbs regrow on the clock; N = regrowth runs at min(players, N) / N
	// of the clock (alchemy_contracts.md C.9).
	inline constexpr int herb_regrow_players_max = 50;
	// world: a tier weight is stated in permille, so 1000 is certain (as drop_chance_permille_max).
	inline constexpr int rock_weight_permille_max = 1000;

	// world: a recipe's inputs and outputs are counts of one item each; the cap is a cook count's wire bound (HB-0661).
	inline constexpr std::int64_t recipe_item_qty_max = net::brew_slot_qty_max; // one source: the wire's slot cap (HB-0834)

	// The design rules every model is held to at ensure and in the self-test, beyond what validate() always checks:
	// no nullable unique-key column (standard 2), and every foreign key's columns lead a declared index, in order
	// (standard 3) - so InnoDB never makes an index of its own that the model does not state.
	inline constexpr schemata::ValidateOptions model_rules{.unique_columns_not_null = true, .foreign_keys_indexed = true};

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

		// An integer column is a signed BIGINT (small_unsigned and unsigned32 are the exceptions); a column that refuses
		// negatives says so with check("<column> >= 0").
		table_builder& integer(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::int64);
		}

		// TINYINT UNSIGNED, 0..255, for a value the wire carries as a u8 (items.damage_dice, HB-0840 G.6). It reads back
		// through the facade as an int64 like every integer.
		table_builder& small_unsigned(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::uint8);
		}

		// INT UNSIGNED, 0..4294967295, for a value the wire carries as a u32 (an item's uiid, HB-0898). It reads back
		// through the facade as an int64 like every integer; MySQL refuses a value out of range.
		table_builder& unsigned32(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::uint32);
		}

		table_builder& real(std::string name)
		{
			return add(std::move(name), schemata::ColumnType::real);
		}

		// An exact DECIMAL(precision, scale), for an authored fraction that must compare as written (a roll chance,
		// HB-0840). It reads back as a double, exact up to schemata::max_exact_decimal_digits; validate() refuses wider.
		table_builder& decimal(std::string name, int precision, int scale)
		{
			add(std::move(name), schemata::ColumnType::decimal);
			last().precision = precision;
			last().scale = scale;
			return *this;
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
		// 3818); an explicit key is key() alone (plans/completed/mysql_transition.md sect. 2.3).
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

		// With max_length(n) <= 255: CHAR(n) for text, BINARY(n) for a blob, every value exactly n (HB-0886 digests).
		table_builder& fixed_length()
		{
			last().fixed_length = true;
			return *this;
		}

		// Raw SQL for the column default, verbatim into CREATE TABLE; schemata never diffs a default, so only a fresh
		// database gets it.
		table_builder& defaults(std::string sql)
		{
			last().default_sql = std::move(sql);
			return *this;
		}

		// The column's old name: ensure_schema renames it in place (RENAME COLUMN, rows kept, not destructive) and the
		// declaration is a no-op once it has run (Schemata rc.20, SCH-0041).
		table_builder& renamed_from(std::string old_name)
		{
			last().renamed_from = std::move(old_name);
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

		// A CHECK the database may still hold and the model no longer declares, by expression or constraint name;
		// ensure_schema drops it (widening). A changed CHECK is the new one declared plus the old one retired here.
		table_builder& retire_check(std::string name_or_expression)
		{
			m_table.retired_checks.push_back(std::move(name_or_expression));
			return *this;
		}

		// A foreign key (ON UPDATE is NO ACTION everywhere). Schemata names it: FK_<table>_<referenced table>_<first
		// column>, shortened past 64 characters. Its columns must lead a declared index, in order (model_rules).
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
		// into this schema. The name is left empty: Schemata generates it (see references()).
		table_builder& add_foreign_key(std::vector<std::string> columns, std::string schema_alias,
		                               std::string referenced_table, std::vector<std::string> referenced_columns,
		                               schemata::ReferentialAction on_delete)
		{
			schemata::ForeignKey key;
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

		schemata::Table m_table;
	};

	// Declares the collation aliases and the table default (binary) every model needs before it adds a table; nocase is
	// utf8mb4_0900_as_ci (plans/completed/mysql_transition.md sect. 2.2).
	inline void declare_collations(schemata::Model& model)
	{
		model.collation(nocase_collation, schemata::Dialect::mysql, mysql_nocase_collation);
		model.collation(binary_collation, schemata::Dialect::mysql, mysql_binary_collation);
		model.default_collation(binary_collation);
	}

	// The SQLite-era chain's history table, retired by every model (HB-0227): the history is Schemata's
	// __schemata_migrations since P4, so ensure_schema drops it under the DEV destructive opt-in.
	inline constexpr std::string_view retired_history_table = "schema_migrations";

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

	// player (HB-0898): the one-row high-water mark of issued item uiids, and its one id.
	inline constexpr std::string_view item_uiid_watermark_table = "item_uiid_watermark";
	inline constexpr std::int64_t item_uiid_watermark_row_id = 1;

	// HB-0840: a chance stored as a fraction 0..1 to 1/10000 (0.0001 = 0.01%, the 1999 resolution):
	// affix_store_entries.roll_chance and item_effects.proc_chance, both DECIMAL(5,4).
	inline constexpr int chance_precision = 5;
	inline constexpr int chance_scale = 4;
	// HB-0840 (design review #2): an affix's 1999 value (affixes.version) travels as a u8.
	inline constexpr std::int64_t affix_version_max = std::numeric_limits<std::uint8_t>::max();

	// HB-0840: a copy's affix on every item carrier (player_items, ground_items, buyback_history), declared where the call
	// stands. Affixes are FIXED (user rule, 2026-11-03): the values live on the affix, so a copy holds only its id; NULL =
	// no affix. NO key and NO CHECK (contract F.10, user 2026-11-03: "Duplications are not acceptable"): a write the
	// database refused after an affix was deleted would leave the server's memory and the rows apart (a sale keeping the
	// item and the gold). The server holds the rules: a dead id reads as the base item and is nulled at boot and on every
	// content sweep, and an affixed copy is one row of quantity 1 (it mints one row per copy, never tops one up).
	inline void affix_copy_columns(table_builder& t, const std::string& table)
	{
		t.integer("affix_id").null();
		t.index(std::format("idx_{}_affix_id", table), {"affix_id"});
	}

	// The four models, each built once on first use.
	[[nodiscard]] const schemata::Model& world_model();
	[[nodiscard]] const schemata::Model& gamedata_model();
	[[nodiscard]] const schemata::Model& player_model();
	[[nodiscard]] const schemata::Model& logistics_model();

} // namespace hb::shared::schema::models
