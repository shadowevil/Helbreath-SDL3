#pragma once

#include "drop_tables.h"
#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/entity.h"
#include "shared/game/gameobject.h"
#include "shared/game/herbalism.h"
#include "shared/game/object_footprint.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// One hb_world gameobject_use_rules row (HB-0326): the gates every click-to-use object type shares. nullopt
	// faction = any faction; nullopt required_item_id = no item.
	struct gameobject_use_rule
	{
		int use_range = 1;            // Chebyshev tiles from the player's tile to the object's anchor
		int cooldown_seconds = 0;     // per player per placed object; 0 = none
		int min_level = 1;            // 1 = every character
		std::optional<hb::shared::game::faction> faction;
		std::optional<std::int64_t> required_item_id; // hb_world items(id), carried in the bag or worn
	};

	// One tier of a node's yield (HB-0662): a drop table rolled with a chance that climbs linearly with the player's
	// skill, from the first value at required_skill to the second at the skill cap, in permille.
	struct resource_yield
	{
		std::int64_t drop_table_id = 0; // hb_world drop_tables(id)
		int chance_at_requirement_permille = 0;
		int chance_at_max_permille = 0;
	};

	// One hb_world gameobject_resource_rules row (HB-0645): what striking a resource node needs and how many landed
	// strikes deplete it. Generic over gathering (ore today, trees next).
	struct gameobject_resource_rule
	{
		std::int64_t profession_id = 0; // hb_world professions(id) the node trains
		int required_item_type = 0;     // the EQUIPPED tool's items.item_type
		int required_item_sub_type = 0; // and items.item_sub_type
		int required_skill = 1;         // the least profession skill (1..400)
		int hits_to_deplete = 1;        // the most charges (drops; a tree's logs, HB-0750) before the node vanishes
		// HB-0662: the yield tiers, RAREST FIRST. A landed strike rolls them in order; the first to hit drops its table
		// and ends the strike (a strike never yields two tiers), and a miss falls through to the next. Today the
		// rule's own columns fill the single rare tier; a common tier (ore) is a later entry with chance 1000.
		std::vector<resource_yield> yields;
	};

	// HB-0815: one hb_world herbs row with its world variants (gameobject_herbs): what picking it yields and needs,
	// and how often the spawner draws it within its group.
	struct herb_definition
	{
		std::int64_t id = 0;
		std::string internal_name;
		hb::shared::game::herb_group group = hb::shared::game::herb_group::flower;
		std::int64_t item_id = 0; // hb_world items(id), granted yield_qty at a time
		int yield_qty = 1;
		int required_skill = 1; // the least Herbalism skill (the rank's step)
		int spawn_weight = 1;
		int min_map_tier = 1; // HB-0834 C.8: the easiest map tier it grows on (game::map_difficulty_tier)
		std::vector<std::int64_t> gameobject_ids; // its variants, ascending
	};

	// One hb_world gameobjects row (the object-type catalog): the client art id the server streams and what kind
	// of object it is. Keyed by the catalog's own id, never the display id: variants share art, so several rows
	// may carry one display_id. A type is click-to-use when it has use rules AND an action (today: a dialog).
	struct gameobject_definition
	{
		std::uint16_t display_id = 0;
		std::uint16_t color_id = 0; // gameobjects.color_id (HB-0662): appearance_colors usage `object`; 0 = untinted
		hb::shared::game::gameobject_category category = hb::shared::game::gameobject_category::tree;
		std::optional<gameobject_use_rule> use_rule;
		std::optional<hb::shared::game::gameobject_dialog_kind> dialog;
		// HB-0661: set on a station-category type with a gameobject_stations row; its window follows the station type
		std::optional<hb::shared::game::station_type> station;
		// HB-0645: set on a resource-category type with a gameobject_resource_rules row (struck, not used); HB-0750: or a
		// tree-category type, whose static placements are felled and return in place
		std::optional<gameobject_resource_rule> resource;
		// hb_world gameobject_footprints (HB-0321): the tiles a placement blocks, sorted by (dy, dx); empty = none.
		std::vector<hb::shared::game::footprint_offset> footprint;
		// HB-0815: set on a resource-category type with a gameobject_herbs row: a plant picked by hand, never struck.
		std::optional<std::int64_t> herb_id;
		// hb_world gameobjects.no_see_through (HB-0655): the player's see-through fade never applies behind it.
		bool no_see_through = false;

		[[nodiscard]] bool interactive() const
		{
			return use_rule.has_value() && (dialog.has_value() || station.has_value());
		}

		// The window a use opens: the dialog row's, or the station type's.
		[[nodiscard]] std::optional<hb::shared::game::gameobject_dialog_kind> dialog_kind() const
		{
			if (dialog.has_value())
			{
				return dialog;
			}
			if (station.has_value())
			{
				return hb::shared::game::station_dialog_kind(*station);
			}
			return std::nullopt;
		}
	};

	// THE OBJECT-TYPE CATALOG: hb_world gameobjects, gameobject_use_rules, gameobject_dialog and gameobject_footprints,
	// loaded as one unit. map_service applies it to its placements, the content check reloads it whole (HB-0330,
	// HB-0334), and cache resources 7 and 8 are serialized from it, so a client is served exactly what the server
	// applies and never a second read of the tables.
	class gameobject_catalog
	{
	public:
		// Reads the four tables whole. False (logged) on a footprint offset outside the wire's i8; a row outside its
		// table's CHECKs is a fault, logged and left out.
		[[nodiscard]] bool load(hb::shared::db::database& world);

		// nullptr when the id is not in the catalog.
		[[nodiscard]] const gameobject_definition* definition_of(std::int64_t gameobject_id) const;
		[[nodiscard]] const std::unordered_map<std::int64_t, gameobject_definition>& definitions() const
		{
			return m_definitions;
		}
		// HB-0659: the shared drop tables, loaded with the catalog so a reload swaps rules and tables together.
		[[nodiscard]] const drop_table_catalog& drop_tables() const
		{
			return m_drop_tables;
		}
		[[nodiscard]] std::size_t size() const
		{
			return m_definitions.size();
		}
		// HB-0815: the herbs by id (each with its variants), and one herb; nullptr when the id is not a herb.
		[[nodiscard]] const std::map<std::int64_t, herb_definition>& herbs() const
		{
			return m_herbs;
		}
		[[nodiscard]] const herb_definition* herb_of(std::int64_t herb_id) const;
		// Types that are click-to-use (use rules + an action), and types that block at least one tile.
		[[nodiscard]] std::size_t interactive_count() const;
		[[nodiscard]] std::size_t footprint_type_count() const;

		// Cache resource 7 (object_footprints): every type with a tile, by id, its tiles by (dy, dx).
		[[nodiscard]] std::vector<std::uint8_t> footprints_blob() const;
		// Cache resource 8 (gameobject_interactions): every click-to-use type, by id.
		[[nodiscard]] std::vector<std::uint8_t> interactions_blob() const;

		// What the last load dropped, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const
		{
			return m_report;
		}

#ifdef DEF_CLAUDE_TESTING
		// A synthetic type for the self-tests, which build a catalog without hb_world.
		void self_test_define(std::int64_t gameobject_id, gameobject_definition definition);
		void self_test_define_drop_table(std::int64_t drop_table_id, std::vector<drop_list_entry> entries);
		// A synthetic herb; each of its gameobject_ids must already be defined (their herb_id is set here).
		void self_test_define_herb(herb_definition herb);
#endif

	private:
		// The world data migration that fills gameobject_footprints (HB-0321); named in the warning when it is empty.
		static constexpr std::string_view required_footprint_data = "0010_object_footprints";

		// A row with an out-of-range display id or category is a fault (the table's CHECKs make it unreachable).
		void load_types(hb::shared::db::database& world);
		// Each row outside the catalog or its table's CHECKs is a fault; use rules with no action row are logged as
		// inert (an authoring step in progress, not a fault).
		void load_use_rules(hb::shared::db::database& world);
		void load_dialogs(hb::shared::db::database& world);
		// HB-0645: a rule on a type that is not resource-category, or outside the table's CHECKs, is a fault.
		void load_resource_rules(hb::shared::db::database& world);
		// HB-0661: a station row on a type that is not station-category or has no use rules is a fault (left out).
		void load_stations(hb::shared::db::database& world);
		// HB-0815: herbs, then gameobject_herbs; a herb outside its table's CHECKs, or a variant whose type is not
		// resource-category, is a fault (left out). A herb with no variant is kept (it never spawns).
		void load_herbs(hb::shared::db::database& world);
		// Each footprint sorted by (dy, dx). False on an offset outside the wire's i8; an empty table is a warning.
		[[nodiscard]] bool load_footprints(hb::shared::db::database& world);

		// A gameobject_use_rules.faction value a player can hold: traveler, aresden or elvine (the table's CHECK).
		[[nodiscard]] static bool is_player_faction(std::int64_t stored);

		std::unordered_map<std::int64_t, gameobject_definition> m_definitions; // every gameobjects row
		drop_table_catalog m_drop_tables;
		std::map<std::int64_t, herb_definition> m_herbs; // HB-0815, by herbs.id
		load_report m_report;
	};

} // namespace hb::server
