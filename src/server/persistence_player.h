#pragma once

#include "persistence_unit.h"

#include "shared/db/database.h"
#include "shared/game/item.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace hb::server
{

	// THE PLAYER TABLES' STATEMENTS, queued write-behind (.claude/design/plans/completed/db_off_tick.md P3). Each is
	// idempotent (sect. 4.6): an insert carries its key as the replay check, an update is absolute, a remove by key.

	// The tables, named once for the builders below and the boot seed of their id sequences.
	inline constexpr std::string_view player_items_table = "player_items";
	inline constexpr std::string_view player_items_key = "id"; // HB-0898: the row's id, not the item's identity
	inline constexpr std::string_view character_spells_table = "character_spells";
	inline constexpr std::string_view character_masteries_table = "character_masteries";
	inline constexpr std::string_view character_professions_table = "character_professions"; // HB-0645
	inline constexpr std::string_view character_recipes_table = "character_recipes";         // HB-0834
	inline constexpr std::string_view placed_gameobjects_table = "placed_gameobjects"; // HB-0660
	inline constexpr std::string_view placed_gameobjects_key = "id"; // server-assigned, MAX + 1 at boot
	inline constexpr std::string_view characters_table = "characters";
	inline constexpr std::string_view characters_key = "id"; // AUTO_INCREMENT, minted by the login server
	// HB-0889: characters.created_at and accounts.created_at, Unix seconds: an id reused after a counter reset is told
	// from the holder it once named by this.
	inline constexpr std::string_view holder_created_at_column = "created_at";
	// HB-0896: characters.warehouse_stage (the Character tab) and accounts.warehouse_stage (the Shared tab).
	inline constexpr std::string_view warehouse_stage_column = "warehouse_stage";
	// HB-0897: player_items.stored_at, Unix seconds a row entered the warehouse or was last topped up there; NULL
	// outside location 2 (a CHECK refuses it set elsewhere). Player migration 0010.
	inline constexpr std::string_view stored_at_column = "stored_at";
	inline constexpr std::string_view character_position_table = "character_position";
	inline constexpr std::string_view character_jail_table = "character_jail"; // HB-0767
	inline constexpr std::string_view buyback_history_table = "buyback_history";
	inline constexpr std::string_view buyback_history_key = "id";
	inline constexpr std::string_view ground_items_table = "ground_items";
	inline constexpr std::string_view special_ability_timers_table = "special_ability_timers"; // HB-0868, gamedata
	inline constexpr std::string_view town_treasuries_table = "town_treasuries"; // HB-0516, gamedata migration 0001
	// HB-0478: the role a world enter reads, and the chat command audit the world writes.
	inline constexpr std::string_view accounts_table = "accounts";
	inline constexpr std::string_view accounts_key = "id"; // AUTO_INCREMENT, minted by the login server
	inline constexpr std::string_view character_roles_table = "character_roles";
	inline constexpr std::string_view chat_command_log_table = "chat_command_log";
	inline constexpr std::string_view chat_command_log_key = "id"; // server-assigned (HB-0479), MAX + 1 at boot
	inline constexpr std::string_view chat_command_log_items_table = "chat_command_log_items";

	// Row ids the world numbers itself, from MAX + 1 at boot (C6 fallback, user decision Q5: one writer per
	// table). Never reused within a run, so a replayed or refused unit cannot collide with a later one.
	class row_id_sequence
	{
	public:
		// `stored_max` is database::max_of's answer: 0 for an empty table, -1 for a failed read (refused).
		[[nodiscard]] bool seed(std::int64_t stored_max);
		// The next id; only after a successful seed.
		[[nodiscard]] std::int64_t take();
		[[nodiscard]] bool seeded() const
		{
			return m_next > 0;
		}

	private:
		std::int64_t m_next = 0;
	};

	// A unit that lands whole or not at all: every player write goes in one, so a sale or a purchase is never
	// half-applied (sect. 3d).
	[[nodiscard]] write_unit atomic_unit(std::string_view label);

	// --- hb_player.player_items, keyed by id (the row id) ---
	// `values` must carry neither the id nor the link; the builder adds both (the link NULL for item_uiid::none, a
	// stack) and keys the replay check on the id. Call it through world_runtime::queue_item_row_insert, which holds
	// the stack rule (check_link_rule).
	[[nodiscard]] write_op item_row_insert(std::int64_t row_id, hb::shared::game::item_uiid link,
	                                       hb::shared::db::fields values);
	// An update never changes the link: a link entry in `values` is dropped and logged. item_row_link changes it.
	[[nodiscard]] write_op item_row_update(std::uint64_t row_id, hb::shared::db::fields values);
	// HB-0898: the row's item_provenance_id set (or, for item_uiid::none, cleared): the boot's S6 split only.
	[[nodiscard]] write_op item_row_link(std::uint64_t row_id, hb::shared::game::item_uiid link);
	[[nodiscard]] write_op item_row_remove(std::uint64_t row_id);

	// --- hb_player.character_spells: the id is generated, so the replay check keys on the unique pair ---
	[[nodiscard]] write_op spell_row_insert(std::int64_t account_id, std::int64_t character_id, int spell_id);
	// HB-0732: the GM /forgetspell's delete, by the same unique pair.
	[[nodiscard]] write_op spell_row_remove(std::int64_t character_id, int spell_id);

	// --- hb_player.character_masteries, keyed by (character_id, mastery_id): the row's whole state, an upsert ---
	[[nodiscard]] write_op mastery_row_overwrite(std::int64_t character_id, int mastery_id, int mastery,
	                                             std::int64_t progress);

	// --- hb_player.character_professions, keyed by (character_id, profession_id) (HB-0645) ---
	// A learn: the new row (learned_at whole Unix seconds); the key is the replay check.
	[[nodiscard]] write_op profession_row_insert(std::int64_t character_id, std::int64_t profession_id, int skill,
	                                             std::int64_t progress, std::int64_t learned_at);
	// A gain: the row's skill and progress, absolute.
	[[nodiscard]] write_op profession_row_update(std::int64_t character_id, std::int64_t profession_id, int skill,
	                                             std::int64_t progress);
	// An unlearn: the row goes, and its skill with it.
	[[nodiscard]] write_op profession_row_remove(std::int64_t character_id, std::int64_t profession_id);

	// --- hb_player.character_recipes, keyed by (character_id, recipe_id) (HB-0834): one private recipe known ---
	// A recipe learned (starter, discovery or note; learned_at whole Unix seconds); the key is the replay check.
	[[nodiscard]] write_op recipe_row_insert(std::int64_t character_id, std::int64_t recipe_id, std::int64_t learned_at);

	// --- hb_player.placed_gameobjects, keyed by id (HB-0660); one row per (owner, source item) ---
	[[nodiscard]] write_op placed_object_row_insert(std::int64_t id, std::int64_t owner_character_id,
	                                                std::int64_t gameobject_id, std::int64_t map_id, int x, int y,
	                                                std::int64_t source_item_id, std::int64_t expires_at);
	// The row an owner's earlier placement from the same source item left, by that pair (replaced by a new placement).
	[[nodiscard]] write_op placed_object_rows_remove_for(std::int64_t owner_character_id, std::int64_t source_item_id);
	[[nodiscard]] write_op placed_object_row_remove(std::int64_t id);

	// --- hb_player.characters and character_position, one row per character ---
	[[nodiscard]] write_op character_row_update(std::int64_t character_id, hb::shared::db::fields values);
	// HB-0896: hb_player.accounts by id (the Shared warehouse tab's stage).
	[[nodiscard]] write_op account_row_update(std::int64_t account_id, hb::shared::db::fields values);
	[[nodiscard]] write_op position_row_update(std::int64_t character_id, hb::shared::db::fields values);
	// The whole position row as an upsert: also puts back a row a character lacks (HB-0483's recall).
	[[nodiscard]] write_op position_row_overwrite(std::int64_t character_id, std::int64_t map_id, std::int64_t x,
	                                              std::int64_t y, std::int64_t direction);

	// --- hb_player.character_jail (HB-0767): one row per jailed character, absent when free ---
	[[nodiscard]] write_op jail_row_overwrite(std::int64_t character_id, std::int64_t map_id,
	                                          std::int64_t remaining_seconds);
	[[nodiscard]] write_op jail_row_remove(std::int64_t character_id);

	// --- hb_gamedata.special_ability_timers (HB-0868): one row per character that has activated; absent = ready ---
	// The whole row as an upsert, Unix milliseconds (wall clock, so it runs on while the character is offline).
	[[nodiscard]] write_op ability_timer_row_overwrite(std::int64_t character_id, std::int64_t active_until_unix_ms,
	                                                   std::int64_t ready_at_unix_ms);
	[[nodiscard]] write_op ability_timer_row_remove(std::int64_t character_id);

	// --- hb_gamedata.buyback_history, keyed by id ---
	[[nodiscard]] write_op buyback_row_insert(std::int64_t id, hb::shared::db::fields values);
	// HB-0840 F.10: ONE update per carrier (player_items, ground_items, buyback_history) that clears every affix_id
	// outside `live_affix_ids`. The carriers hold no key to affixes, so the server passes the ids it knows.
	[[nodiscard]] std::vector<write_op> dead_affix_cleanup_ops(const std::vector<std::int64_t>& live_affix_ids);
	[[nodiscard]] write_op buyback_row_update(std::int64_t id, hb::shared::db::fields values);
	[[nodiscard]] write_op buyback_row_remove(std::int64_t id);

	// --- hb_gamedata.ground_items, keyed by ground_instance_id ---
	[[nodiscard]] write_op ground_row_insert(std::int64_t instance_id, hb::shared::db::fields values);
	[[nodiscard]] write_op ground_row_update(std::int64_t instance_id, hb::shared::db::fields values);
	[[nodiscard]] write_op ground_row_remove(std::int64_t instance_id);

} // namespace hb::server
