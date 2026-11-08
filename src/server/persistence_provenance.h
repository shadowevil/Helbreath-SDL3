#pragma once

#include "persistence_unit.h"

#include "shared/db/database.h"
#include "shared/game/item.h"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

namespace hb::server
{

	class row_source;

	// HB-0885: a whole item's stable id, where it came from and where its one live copy is (hb_player
	// item_provenance), the copies pulled out of play (item_quarantine) and the flags on their holders (flag_events).
	// Every type here is a plain value, read on the writer and applied on the tick.
	inline constexpr std::string_view item_provenance_table = "item_provenance";
	inline constexpr std::string_view item_uid_column = "item_uid";
	inline constexpr std::string_view holder_kind_column = "holder_kind";
	inline constexpr std::string_view item_quarantine_table = "item_quarantine";
	inline constexpr std::string_view item_quarantine_key = "id"; // server-assigned, MAX + 1 at boot
	inline constexpr std::string_view flag_events_table = "flag_events";
	inline constexpr std::string_view flag_events_key = "id"; // server-assigned, MAX + 1 at boot

	// item_provenance.holder_kind (shared: the login server's character delete writes it too).
	using item_holder = hb::shared::game::item_holder;

	// item_provenance.origin_kind; NULL is origin unknown. Never renumber a value.
	enum class item_origin_kind : std::int64_t
	{
		creature_drop = 1,   // ref creatures.id
		shop_buy = 2,        // ref shops.id
		alchemy = 3,         // ref recipes.id
		cooking = 4,         // ref recipes.id
		fishing = 5,         // ref the spot's gameobjects.id, or none
		herb_gather = 6,     // ref gameobjects.id
		resource_gather = 7, // ref gameobjects.id (rocks, trees)
		spell = 8,           // ref spells.id
		gm_command = 9,      // ref chat_command_log.id (none when no audit row is written)
		creation_set = 10,   // ref none
		path_grant = 11,     // ref archetypes.id
		system_mail = 12,    // ref mail_letters.id
	};

	// flag_events.flag_kind. Never renumber a value.
	enum class flag_kind : std::int64_t
	{
		dupe_quarantine = 1,
		stack_correction = 2, // HB-0887: names its stack_corrections row
	};

	// How a whole item was made; every field unset is origin unknown (a backfill, an adoption).
	struct item_creation
	{
		std::optional<item_origin_kind> kind;
		std::optional<std::int64_t> ref;
		std::optional<std::int64_t> maker;  // the character; nullopt = the game
		std::optional<std::int64_t> map_id; // where; nullopt with a kind = the holder's map, filled by the mint
	};

	// A new item's provenance row. A creation with no kind writes every origin column NULL, created_at included.
	[[nodiscard]] write_op provenance_row_insert(std::int64_t uid, std::int64_t item_id, const item_creation& creation,
	                                             item_holder holder, std::int64_t now);
	// THE HAND-OFF'S COMPARE-AND-SWAP: holder_kind from `from` to `to`, only while it still reads `from` (must_match
	// refuses the whole unit otherwise). A toucher stamps last_touched_*; none leaves them.
	[[nodiscard]] write_op provenance_handoff(std::int64_t uid, item_holder from, item_holder to,
	                                          std::optional<std::int64_t> toucher, std::int64_t now);
	// Unguarded: a destroyed piece of equipment (5), a quarantine (4), a repair to where the one copy really is.
	[[nodiscard]] write_op provenance_set_holder(std::int64_t uid, item_holder holder);
	[[nodiscard]] write_op provenance_row_remove(std::int64_t uid);
	// A destruction, only while the holder still reads `expected`: a quarantined (4) id is never overwritten. Not
	// must_match: a holder changed meanwhile leaves the provenance and lets the rest of the unit land.
	[[nodiscard]] write_op provenance_destroyed(std::int64_t uid, item_holder expected);
	[[nodiscard]] write_op provenance_row_remove(std::int64_t uid, item_holder expected);
	// One pulled copy: `values` are load_item_copies' columns; the builder adds the id and the instant.
	[[nodiscard]] write_op quarantine_row_insert(std::int64_t id, hb::shared::db::fields values, std::int64_t now);
	// `connection_id`: the holder's session's connection_ledger row (HB-0886), nullopt when no session holds the item.
	[[nodiscard]] write_op flag_event_insert(std::int64_t id, std::int64_t account_id,
	                                         std::optional<std::int64_t> character_id, flag_kind kind, std::int64_t uid,
	                                         std::optional<std::int64_t> quarantine_id,
	                                         std::optional<std::int64_t> connection_id, std::int64_t now);

	// One live row holding an item_uid, as the verdict read found it.
	struct item_copy
	{
		item_holder source = item_holder::player_items;
		std::int64_t row_id = 0; // guid, ground_instance_id or buyback id
		std::optional<std::int64_t> account_id;
		std::optional<std::int64_t> character_id;
		// The copy's item_quarantine columns (source_kind, source_row_id, holder and state); no id, no instant.
		hb::shared::db::fields quarantine_values;
	};

	// Everything the database holds of one item_uid: its provenance and every live copy.
	struct item_copies
	{
		bool read_failed = false;
		std::optional<item_holder> provenance_holder; // nullopt = no provenance row
		std::int64_t item_id = 0;
		std::vector<item_copy> copies;
	};

	// The verdict read (worker side): the provenance row and every row in player_items, ground_items and
	// buyback_history holding `uid`. A ground copy's holder is its last toucher, resolved against characters (a deleted
	// one reads as no holder). Never throws.
	[[nodiscard]] item_copies load_item_copies(row_source& source, std::int64_t uid);

	// What a world entry's read finds of the character's item ids beyond its own rows.
	struct item_presence
	{
		std::map<std::int64_t, item_holder> provenance; // uid -> holder_kind, for the uids that have a row
		std::map<std::int64_t, int> ground_rows;        // uid -> ground_items rows holding it
		std::map<std::int64_t, int> buyback_rows;       // uid -> buyback_history rows holding it (its own included)
		std::set<std::int64_t> bag_rows;                // buy-back uids also held as a player_items guid
	};

	// The entry read: `uids` (bag guids and buy-back uids) against provenance, ground and buy-back, and `buyback_uids`
	// against player_items. Four IN-list reads at most; false when one failed.
	[[nodiscard]] bool read_item_presence(row_source& source, const std::vector<std::int64_t>& uids,
	                                      const std::vector<std::int64_t>& buyback_uids, item_presence& into);

} // namespace hb::server
