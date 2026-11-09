#pragma once

#include "persistence_player.h"
#include "persistence_unit.h"

#include "shared/db/database.h"
#include "shared/game/item.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

namespace hb::server
{

	class row_source;

	// HB-0885: a whole item's identity, where it came from and where its one live copy is (hb_player
	// item_provenance), the copies pulled out of play (item_quarantine) and the flags on their holders (flag_events).
	// Every type here is a plain value, read on the writer and applied on the tick.
	inline constexpr std::string_view item_provenance_table = "item_provenance";
	inline constexpr std::string_view item_provenance_key = "id";
	inline constexpr std::string_view uiid_column = "uiid";
	// HB-0898: the link every holder (player_items, ground_items, buyback_history, item_quarantine) carries.
	inline constexpr std::string_view item_provenance_link = "item_provenance_id";
	inline constexpr std::string_view holder_kind_column = "holder_kind";
	inline constexpr std::string_view item_uiid_watermark_key = "id";
	inline constexpr std::string_view reserved_through_column = "reserved_through";

	using item_uiid = hb::shared::game::item_uiid;

	// HB-0898: the world mints a provenance row's id equal to its uiid (legacy rows carried their id over as the
	// uiid, migration 0011), so a copy that knows its uiid names its provenance row and every link to it.
	[[nodiscard]] constexpr std::int64_t provenance_id_of(item_uiid uiid)
	{
		return static_cast<std::int64_t>(uiid);
	}
	// A stored link (or uiid) back to the uiid; NULL, 0 or a value past 32 bits reads as none.
	[[nodiscard]] item_uiid uiid_of_link(std::optional<std::int64_t> link);
	// The link column's cell: NULL for a stack.
	[[nodiscard]] hb::shared::db::value link_cell(item_uiid uiid);

	// HB-0898: the world's one source of uiids, 1..4294967295, never re-issued. Seeded above the highest one any table
	// or the item_uiid_watermark row names, it reserves blocks above the watermark: a take that opens a block reports
	// the new reservation through on_raise, which the world writes before any unit minting from it. Past the last
	// uiid every take is refused; it never wraps.
	class uiid_sequence
	{
	public:
		// Uiids reserved per watermark write: gaps after a restart, no write per mint.
		static constexpr std::uint32_t block = 4096;
		static constexpr std::uint64_t last = std::numeric_limits<std::uint32_t>::max();

		// `stored_high`: the highest uiid issued as read at boot (0 = none), -1 for a failed read (refused).
		[[nodiscard]] bool seed(std::int64_t stored_high);
		// The first block, reserved at boot (the caller writes it before serving): the new reserved_through.
		[[nodiscard]] std::uint32_t reserve_block();
		// The next uiid, or nullopt past the last.
		[[nodiscard]] std::optional<item_uiid> take();
		[[nodiscard]] bool seeded() const
		{
			return m_next > 0;
		}
		// Uiids left to issue.
		[[nodiscard]] std::uint64_t remaining() const
		{
			return m_next > last ? 0 : last - m_next + 1;
		}
		[[nodiscard]] std::uint32_t reserved_through() const
		{
			return static_cast<std::uint32_t>(m_reserved);
		}
		void on_raise(std::function<void(std::uint32_t)> raise)
		{
			m_on_raise = std::move(raise);
		}

	private:
		std::uint64_t m_next = 0;
		std::uint64_t m_reserved = 0;
		std::function<void(std::uint32_t)> m_on_raise;
	};

	// The world's item numbering: player_items row ids (MAX + 1 at boot) and uiids, apart (HB-0898).
	struct item_id_sequences
	{
		row_id_sequence row_ids;
		uiid_sequence uiids;
		std::uint64_t uiid_refusals = 0; // mints refused past the last uiid, for the rate-limited log

		// The next uiid; nullopt once the last was issued (logged once, then once per uiid_refusal_log_every).
		static constexpr std::uint64_t uiid_refusal_log_every = 1000;
		[[nodiscard]] std::optional<item_uiid> take_uiid();
#ifdef DEF_CLAUDE_TESTING
		// Self-tests: both from one floor, the uiids far above it so a row id read as a uiid never matches.
		static constexpr std::int64_t self_test_uiid_offset = 7000000;
		[[nodiscard]] bool self_test_seed(std::int64_t row_floor)
		{
			return row_ids.seed(row_floor) && uiids.seed(row_floor + self_test_uiid_offset);
		}
#endif
	};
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
	// It writes the id and the uiid, both from `uiid`; it goes ahead of every row that links to it (immediate keys).
	[[nodiscard]] write_op provenance_row_insert(item_uiid uiid, std::int64_t item_id, const item_creation& creation,
	                                             item_holder holder, std::int64_t now);
	// THE HAND-OFF'S COMPARE-AND-SWAP: holder_kind from `from` to `to`, only while it still reads `from` (must_match
	// refuses the whole unit otherwise). A toucher stamps last_touched_*; none leaves them.
	[[nodiscard]] write_op provenance_handoff(item_uiid uiid, item_holder from, item_holder to,
	                                          std::optional<std::int64_t> toucher, std::int64_t now);
	// Unguarded: a destroyed piece of equipment (5), a quarantine (4), a repair to where the one copy really is.
	[[nodiscard]] write_op provenance_set_holder(item_uiid uiid, item_holder holder);
	// Goes after every row linking to it is removed or unlinked (immediate keys).
	[[nodiscard]] write_op provenance_row_remove(item_uiid uiid);
	// A destruction, only while the holder still reads `expected`: a quarantined (4) id is never overwritten. Not
	// must_match: a holder changed meanwhile leaves the provenance and lets the rest of the unit land.
	[[nodiscard]] write_op provenance_destroyed(item_uiid uiid, item_holder expected);
	[[nodiscard]] write_op provenance_row_remove(item_uiid uiid, item_holder expected);
	// HB-0898: the uiid high-water mark raised to `reserved_through` (the one item_uiid_watermark row).
	[[nodiscard]] write_op uiid_watermark_raise(std::uint32_t reserved_through, std::int64_t now);
	// One pulled copy: `values` are load_item_copies' columns; the builder adds the id and the instant.
	[[nodiscard]] write_op quarantine_row_insert(std::int64_t id, hb::shared::db::fields values, std::int64_t now);
	// `connection_id`: the holder's session's connection_ledger row (HB-0886), nullopt when no session holds the item.
	// The flag stores the uiid as a value (no key), so it outlives the provenance row.
	[[nodiscard]] write_op flag_event_insert(std::int64_t id, std::int64_t account_id,
	                                         std::optional<std::int64_t> character_id, flag_kind kind, item_uiid uiid,
	                                         std::optional<std::int64_t> quarantine_id,
	                                         std::optional<std::int64_t> connection_id, std::int64_t now);

	// One live row linking to a provenance row, as the verdict read found it.
	struct item_copy
	{
		item_holder source = item_holder::player_items;
		std::int64_t row_id = 0; // player_items.id, ground_instance_id or buyback id
		std::optional<std::int64_t> account_id;
		std::optional<std::int64_t> character_id;
		// The copy's item_quarantine columns (source_kind, source_row_id, holder and state); no id, no instant.
		hb::shared::db::fields quarantine_values;
	};

	// Everything the database holds of one uiid: its provenance and every live copy.
	struct item_copies
	{
		bool read_failed = false;
		std::optional<item_holder> provenance_holder; // nullopt = no provenance row
		std::int64_t item_id = 0;
		std::vector<item_copy> copies;
	};

	// The verdict read (worker side): the provenance row and every row in player_items, ground_items and
	// buyback_history linking to it. A ground copy's holder is its last toucher, resolved against characters (a
	// deleted one reads as no holder). Never throws.
	[[nodiscard]] item_copies load_item_copies(row_source& source, item_uiid uiid);

	// What a world entry's read finds of the character's uiids, its own rows included.
	struct item_presence
	{
		std::map<item_uiid, item_holder> provenance; // uiid -> holder_kind, for the uiids that have a row
		std::map<item_uiid, int> ground_rows;        // uiid -> ground_items rows linking to it
		std::map<item_uiid, int> buyback_rows;       // uiid -> buyback_history rows linking to it (its own included)
		std::map<item_uiid, int> bag_rows;           // uiid -> player_items rows linking to it (its own included)
	};

	// The entry read: `uiids` (bag, worn, stored and buy-back copies) against provenance and the links of ground,
	// buy-back and player_items. Four IN-list reads at most; false when one failed. A provenance row whose uiid is
	// not its id is logged (the world mints them equal).
	[[nodiscard]] bool read_item_presence(row_source& source, const std::vector<item_uiid>& uiids, item_presence& into);

	// HB-0898: one player_items row breaking the stack rule, as the boot sweep found it.
	struct link_breach
	{
		std::int64_t row_id = 0;
		std::int64_t item_id = 0;
		std::int64_t account_id = 0;
		std::optional<std::int64_t> character_id;
		item_uiid link = item_uiid::none; // none: a whole row with no provenance; else a stack row naming one
		// The row's item_quarantine columns (source kind and row, the item state); the link added for a linked row.
		hb::shared::db::fields quarantine_values;
	};

	// The sweep's read: the database counts each type's rows, links and affixes (one grouped read), and only a type
	// with a breach is read row by row - a `whole_types` row with no link, a `stack_types` row with a link and no
	// affix (an affixed copy is whole; the database's CHECK keeps it linked). nullopt when a read failed.
	[[nodiscard]] std::optional<std::vector<link_breach>> read_link_breaches(row_source& source,
	                                                                         const std::set<std::int64_t>& whole_types,
	                                                                         const std::set<std::int64_t>& stack_types);

} // namespace hb::server
