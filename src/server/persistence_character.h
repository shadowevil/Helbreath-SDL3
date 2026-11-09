#pragma once

#include "persistence_ledger.h"
#include "persistence_provenance.h"
#include "persistence_unit.h"

#include "shared/db/connection.h"
#include "shared/db/database.h"
#include "shared/db/schemas.h"
#include "shared/game/affix.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::server
{

	// THE CHARACTER A PRELOAD HANDS THE WORLD ENTER (.claude/design/plans/completed/db_off_tick.md P4): read on the writer in
	// queue order, so the enter reads nothing itself. Every type here is a plain value (risk R5).

	// Where a character load reads from: the worker's connection, or the self-test's store.
	class row_source
	{
	public:
		virtual ~row_source() = default;
		// Every row matching `condition`, column i being columns[i]; nullopt when the read failed, which is never
		// "no rows".
		[[nodiscard]] virtual std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::row_order& order = {}) = 0;
		// The join's rows `condition` matches, read through `schema`'s view, columns named "<alias>.<column>" (HB-0635).
		[[nodiscard]] virtual std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join,
			const hb::shared::db::where& condition) = 0;
		// The rows `condition` AND `list` match: a whole list of keys in one statement (HB-0885's entry read).
		[[nodiscard]] virtual std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
			const hb::shared::db::row_order& order = {}) = 0;
		// HB-0889: grouped aggregates, one statement; cells are the group columns, then the aggregates, rows ordered by
		// the group columns. nullopt when the read failed (an empty set is no rows).
		[[nodiscard]] virtual std::optional<hb::shared::db::row_set> select_grouped(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
			const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition) = 0;
	};

	// One character row, cells taken STRICTLY by name: a missing column or a wrong type throws, since a tolerant zero
	// would be saved straight back (shared/db/cell_readers.h). The load turns either into read_failed.
	class strict_row
	{
	public:
		strict_row(const hb::shared::db::row_set& set, hb::shared::db::row_set::row_view row);

		[[nodiscard]] std::int64_t integer(std::string_view column) const;
		[[nodiscard]] std::optional<std::int64_t> nullable_integer(std::string_view column) const;
		[[nodiscard]] const std::string& text(std::string_view column) const;

	private:
		const hb::shared::db::row_set& m_set;
		hb::shared::db::row_set::row_view m_row;
	};

	// The worker's own connection, on the worker's thread.
	class connection_row_source final : public row_source
	{
	public:
		explicit connection_row_source(hb::shared::db::connection& connection);

		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::row_order& order = {}) override;
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join,
			const hb::shared::db::where& condition) override;
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
			const hb::shared::db::row_order& order = {}) override;
		[[nodiscard]] std::optional<hb::shared::db::row_set> select_grouped(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
			const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition) override;

	private:
		hb::shared::db::connection& m_connection;
	};

	// HB-0892 / HB-0893: the boot's own databases (player and gamedata), before the worker serves: the ledger's boot
	// reads go through a row_source so a self-test drives them over a memory_row_store. Any other schema is refused.
	class database_row_source final : public row_source
	{
	public:
		database_row_source(hb::shared::db::database& player, hb::shared::db::database& gamedata);

		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::row_order& order = {}) override;
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join,
			const hb::shared::db::where& condition) override;
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
			const hb::shared::db::row_order& order = {}) override;
		[[nodiscard]] std::optional<hb::shared::db::row_set> select_grouped(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
			const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition) override;

	private:
		[[nodiscard]] hb::shared::db::database* view(hb::shared::db::schema_kind schema) const;
		[[nodiscard]] static std::optional<hb::shared::db::row_set> checked(hb::shared::db::database& db,
		                                                                    hb::shared::db::row_set rows);

		hb::shared::db::database& m_player;
		hb::shared::db::database& m_gamedata;
	};

	enum class stored_character_status
	{
		loaded,
		// No characters row with that id.
		not_found,
		// The row belongs to another account; nothing else of it was read.
		not_owned,
		// A read failed; nothing partial is kept.
		read_failed,
	};

	// hb_player.characters, the columns the world enter restores.
	struct stored_character_row
	{
		std::int64_t account_id = 0;
		std::string name;
		std::int64_t sex = 0;
		std::int64_t skin = 0;
		std::int64_t hair_style = 0;
		std::int64_t hair_color = 0;
		std::int64_t underwear_color = 0;
		std::int64_t strength = 0;
		std::int64_t vitality = 0;
		std::int64_t dexterity = 0;
		std::int64_t intelligence = 0;
		std::int64_t magic = 0;
		std::int64_t spirit = 0;
		std::int64_t agility = 0;
		std::int64_t unspent_stat_points = 0;
		std::int64_t level = 0;
		std::int64_t hunger = 0;
		std::int64_t faction = 0;
		std::int64_t engagement = 0;
		std::optional<std::int64_t> engagement_changed_at; // HB-0519: unix seconds; NULL = never switched
		// HB-0889: unix seconds; a ledger balance written before it belonged to a deleted holder of the same id.
		// nullopt where a stored row lacks it (a scripted store), which trusts every balance.
		std::optional<std::int64_t> created_at;
		std::optional<std::int64_t> archetype_id; // HB-0629: the chosen path (hb_world archetypes); NULL = not chosen
		bool starter_items_granted = false;       // HB-0629: the creation set was granted at a first entry
		// HB-0563: who may see this character's level and map (net::social_visibility values)
		std::int64_t level_visibility = static_cast<std::int64_t>(hb::shared::net::social_visibility_default);
		std::int64_t map_visibility = static_cast<std::int64_t>(hb::shared::net::social_visibility_default);
		std::int64_t criminal_count = 0;
		// NULL = never saved (a fresh character), which starts full.
		std::optional<std::int64_t> cur_hp;
		std::optional<std::int64_t> cur_mp;
		std::optional<std::int64_t> cur_sp;
		std::int64_t critical_strikes = 0; // HB-0424; clamped to the level's cap on load
		std::int64_t experience = 0;
		std::int64_t warehouse_stage = 0; // HB-0896: the bought stage of the Character warehouse tab; 0 = the base
	};

	// hb_player.character_position; absent = the starting map's initial point.
	struct stored_position
	{
		std::int64_t map_id = 0;
		std::int64_t x = 0;
		std::int64_t y = 0;
		std::int64_t direction = 0;
	};

	// hb_player.character_jail (HB-0767); absent = not jailed.
	struct stored_jail
	{
		std::int64_t map_id = 0;
		std::int64_t remaining_seconds = 0;
	};

	// hb_gamedata.special_ability_timers (HB-0868); absent = ready. Unix milliseconds, 0 = not running.
	struct stored_ability_timer
	{
		std::int64_t active_until_unix_ms = 0;
		std::int64_t ready_at_unix_ms = 0;
	};

	// One hb_player.player_items row.
	struct stored_item
	{
		std::int64_t row_id = 0;          // player_items.id
		item_uiid uiid = item_uiid::none; // HB-0898: its provenance link (a whole copy); none = a stack
		std::int64_t item_id = 0;
		std::int64_t quantity = 0;
		std::int64_t location = 0;
		std::int64_t worn_slot = 0; // equip_position occupied while equipped; 0 = not worn (or a pre-column row)
		std::int64_t pos_x = 0;
		std::int64_t pos_y = 0;
		std::int64_t pos_z = 0;
		// NULL = never initialised; the enter makes it concrete from the definition.
		std::optional<std::int64_t> current_durability;
		std::int64_t usage_count = 0;
		bool is_soulbound = false; // HB-0502: a soulbound_on_equip instance first worn
		std::int64_t color_id = 0; // HB-0597: this copy's dye, an appearance_colors usage item id; 0 = the type's own
		std::optional<hb::shared::game::item_affix_roll> affix; // HB-0840: affix_id; nullopt = NULL
		std::int64_t last_updated = 0; // HB-0887: Unix seconds of the row's last write (S6's "held since")
	};

	// One hb_player.character_spells row.
	struct stored_spell
	{
		std::int64_t spell_id = 0;
	};

	// One hb_player.character_masteries row (HB-0489); a mastery with no row is 0.
	struct stored_mastery
	{
		std::int64_t mastery_id = 0;
		std::int64_t mastery = 0;
		std::int64_t progress = 0;
	};

	// One hb_player.character_professions row (HB-0645); a profession with no row is not learned.
	struct stored_profession
	{
		std::int64_t profession_id = 0;
		std::int64_t skill = 0;
		std::int64_t progress = 0;
	};

	// One gamedata buyback_history row of a character's pool, held in the session from world enter on
	// (db_off_tick P3): a sale queued write-behind must show in the very next shop view.
	struct buyback_pool_row
	{
		bool is_soulbound = false; // HB-0502: the sold instance was bound; the buy-back copy stays bound
		std::int64_t id = 0;
		int shop_id = 0; // HB-0538: the shop it was sold at, the only one that buys it back
		int item_id = 0;
		int quantity = 1;
		int sale_value = 0;
		std::optional<int> current_durability; // NULL = never initialised, restores full
		std::int64_t sold_at = 0;
		std::uint16_t color_id = 0; // HB-0603: the sold copy's dye, kept by the buy-back copy; 0 = the type's own
		std::optional<hb::shared::game::item_affix_roll> affix; // HB-0840: the sold copy's affix, kept by the buy-back
		item_uiid uiid = item_uiid::none; // HB-0885/0898: a whole copy's uiid (its link); none = a stack (or unadopted)
	};

	// One hb_player character_friends or character_ignores row, with the listed character's name (HB-0563).
	struct stored_social_entry
	{
		std::int64_t character_id = 0;
		std::string name;
	};

	struct stored_character
	{
		stored_character_status status = stored_character_status::read_failed;
		stored_character_row row;
		std::optional<stored_position> position;
		std::optional<stored_jail> jail; // HB-0767
		std::optional<stored_ability_timer> ability_timer; // HB-0868
		std::vector<stored_item> items;
		std::vector<stored_spell> spells;
		std::vector<stored_mastery> masteries;
		std::vector<stored_profession> professions; // HB-0645
		std::vector<std::int64_t> known_recipe_ids; // HB-0834: hb_player character_recipes, the private book
		item_presence presence; // HB-0885: the bag's and the pool's uiids, as provenance and every holder link them
		std::vector<stored_balance> ledger; // HB-0887: the bag's (kind 1) and the pool rows' (kind 5) balances
		std::vector<buyback_pool_row> buyback;
		// HB-0478: the stored role and the account's gate, both as stored; the enter validates the level against
		// hb_world roles and derives the effective role. A missing character_roles row is level 0.
		std::int64_t role_level = 0;
		bool gm_available = false;
		// HB-0562: accounts.name, read with the gate (no extra query); the chat log names accounts.
		std::string account_name;
		// HB-0563: the friend and ignore lists, each row resolved to the listed character's name.
		std::vector<stored_social_entry> friends;
		std::vector<stored_social_entry> ignores;
		// The job's own timing, for the reservation's log line.
		double queued_milliseconds = 0.0;
		double read_milliseconds = 0.0;
	};

	// The whole character the world enter restores, stopping after a missing or foreign row. Never throws: any
	// failure, a malformed cell included, is read_failed.
	[[nodiscard]] stored_character load_stored_character(row_source& source, std::int64_t character_id,
	                                                     std::int64_t account_id);

	// HB-0896: one hb_player player_items row at location 2 (storage) of an account: a Character tab row (its
	// character_id) or a Shared tab row (character_id NULL).
	struct stored_storage_row
	{
		stored_item item;
		std::optional<std::int64_t> character_id;
		std::optional<std::int64_t> stored_at; // HB-0897: the load's order; NULL on a row from before migration 0010
	};

	// HB-0896: what an account's first warehouse open reads, on the writer in queue order: every storage row of the
	// account (both tabs of every character), the Shared tab's stage, and the ids and balances the checks need.
	struct stored_warehouse
	{
		bool loaded = false;                   // false = a read failed; nothing partial is kept
		std::vector<stored_storage_row> rows;  // in the order the read returned them
		std::int64_t shared_stage = 0;         // accounts.warehouse_stage
		std::optional<std::int64_t> created_at; // accounts.created_at (HB-0889); nullopt where a scripted store lacks it
		item_presence presence;                // the rows' uiids against provenance and every holder
		std::vector<stored_balance> ledger;    // the account's storage balances (ledger kind 2)
	};
	// Never throws: any failure, a malformed cell included, is loaded = false.
	[[nodiscard]] stored_warehouse load_stored_warehouse(row_source& source, std::int64_t account_id);

	// HB-0844: an offline owner's linked copy - their bag or worn player_items row linking the uiid, read for a chat
	// link lookup. loaded = false when the read failed; item empty when no such row (sold, stored, gone).
	struct stored_linked_item
	{
		bool loaded = false;
		std::optional<stored_item> item;
	};
	// Never throws: any failure is loaded = false.
	[[nodiscard]] stored_linked_item load_linked_item(row_source& source, std::int64_t character_id, item_uiid uiid);

	// Rows held in memory: what a scripted or volatile backend committed, as rows a character load can read.
	class memory_row_store final : public row_source
	{
	public:
		// Applies one committed statement: an insert adds its values (a replayed key changes nothing), an update
		// merges into the matching rows, an overwrite does that or adds the row, a remove erases them.
		void apply(const write_op& op);
		// The stored rows an update or remove's condition meets.
		[[nodiscard]] std::size_t matching(const write_op& op) const;

		// A column the stored row lacks reads as NULL, so a NOT NULL reader of it throws as a missing column did.
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::row_order& order = {}) override;
		// Inner and left joins over the held rows, left rows in stored order; an empty column list is refused (no
		// model here to resolve it).
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join,
			const hb::shared::db::where& condition) override;
		// The plain read, held to the rows whose list column holds one of its values.
		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
			const hb::shared::db::row_order& order = {}) override;
		// Integer group columns and SUM, COUNT, COUNT(*) or MIN, as the scripted backend's stand-in for the database's
		// own grouping (NULL skipped as SQL skips it); MAX or a non-integer cell is refused (nullopt).
		[[nodiscard]] std::optional<hb::shared::db::row_set> select_grouped(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
			const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition) override;

	private:
		using table_key = std::pair<hb::shared::db::schema_kind, std::string>;

		[[nodiscard]] static bool matches(const hb::shared::db::row& row, const hb::shared::db::where& condition);
		[[nodiscard]] const std::vector<hb::shared::db::row>* held(hb::shared::db::schema_kind schema,
		                                                           const std::string& table) const;

		std::map<table_key, std::vector<hb::shared::db::row>> m_tables;
	};

#ifdef DEF_CLAUDE_TESTING

	// A source over another that counts its reads and fails one table, to see what a load asked for.
	class probing_row_source final : public row_source
	{
	public:
		probing_row_source(row_source& inner, std::string_view failing_table)
			: m_inner(inner), m_failing_table(failing_table)
		{
		}

		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::row_order& order = {}) override
		{
			++m_reads;
			if (table == m_failing_table)
			{
				return std::nullopt;
			}
			return m_inner.select(schema, table, columns, condition, order);
		}

		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const hb::shared::db::join_spec& join,
			const hb::shared::db::where& condition) override
		{
			++m_reads;
			if (join.left.table == m_failing_table || join.right.table == m_failing_table)
			{
				return std::nullopt;
			}
			return m_inner.select(schema, join, condition);
		}

		[[nodiscard]] std::optional<hb::shared::db::row_set> select(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& columns,
			const hb::shared::db::where& condition, const hb::shared::db::one_of& list,
			const hb::shared::db::row_order& order = {}) override
		{
			++m_reads;
			if (table == m_failing_table)
			{
				return std::nullopt;
			}
			return m_inner.select(schema, table, columns, condition, list, order);
		}

		[[nodiscard]] std::optional<hb::shared::db::row_set> select_grouped(
			hb::shared::db::schema_kind schema, const std::string& table, const std::vector<std::string>& group_columns,
			const std::vector<hb::shared::db::aggregate>& aggregates, const hb::shared::db::where& condition) override
		{
			++m_reads;
			if (table == m_failing_table)
			{
				return std::nullopt;
			}
			return m_inner.select_grouped(schema, table, group_columns, aggregates, condition);
		}

		[[nodiscard]] std::size_t reads() const
		{
			return m_reads;
		}

	private:
		row_source& m_inner;
		std::string m_failing_table;
		std::size_t m_reads = 0;
	};

	// HB-0635: the social lists' join, run against the real player schema inside a never-committed guard; a verify
	// run's full world boot calls it (the --self-test boot is world-only).
	[[nodiscard]] bool self_test_social_join(hb::shared::db::connection& shared);
	// HB-0840 F.10: a dangling affix_id in each carrier (player_items, ground_items, buyback_history) is cleared by
	// dead_affix_cleanup_ops and a live one kept, inside a never-committed guard; called beside the social join.
	[[nodiscard]] bool self_test_affix_cleanup(hb::shared::db::connection& shared);
#endif

} // namespace hb::server
