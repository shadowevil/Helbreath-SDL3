#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace hb::shared::game
{

	// hb_world gameobjects.category: what kind of static map object a catalog row is. The values are stored, so
	// they never renumber (the table's CHECK is gameobject_category_first..gameobject_category_last).
	enum class gameobject_category : std::uint8_t
	{
		tree = 1,
		building = 2,
		prop = 3,
		decal = 4,
		// HB-0645: a harvestable node (an ore rock) - struck, depleted, respawned by a spawn area; a tree with a resource
		// rule is struck too (HB-0750), but stays a static placement
		resource = 5,
		// HB-0661: a crafting station (a campfire); usable, with a gameobject_stations row naming its station_type
		station = 6,
	};

	inline constexpr std::int64_t gameobject_category_first = static_cast<std::int64_t>(gameobject_category::tree);
	inline constexpr std::int64_t gameobject_category_last = static_cast<std::int64_t>(gameobject_category::station);

	// --- object streaming (HB-0340) ---
	// A placed object is streamed to a player within (view half-extent + the category's largest art extent + a margin)
	// tiles of its anchor, so its art can reach the view while the anchor is still outside it.
	// The client view at the locked default zoom 1.25 is 25x19 tiles (client graphics_settings.h, camera-zoom.md).
	inline constexpr int gameobject_view_half_extent_tiles = 13;
	// Overhang margin past the art extent, so an object is already known when its art edge crosses the view.
	inline constexpr int gameobject_stream_margin_tiles = 3;

	// The largest art extent per category, Chebyshev tiles from the anchor, measured 2026-10-04 from the footprint
	// editor's art cache (the editor's --report flags any type that outgrows its category's row).
	struct gameobject_category_extent
	{
		gameobject_category category;
		int art_extent_tiles;
	};

	inline constexpr std::size_t gameobject_category_count =
		static_cast<std::size_t>(gameobject_category_last - gameobject_category_first + 1);

	// Indexed by category - gameobject_category_first, in enum order.
	inline constexpr std::array<gameobject_category_extent, gameobject_category_count> gameobject_category_extents = {{
		{gameobject_category::tree, 12},
		{gameobject_category::building, 21},
		{gameobject_category::prop, 13},
		{gameobject_category::decal, 0},
		// a rock is about one tile tall over its anchor (minable_rocks_masked_worldsize.png, 2026-10-19)
		{gameobject_category::resource, 2},
		// a campfire is about one tile tall over its anchor (estimate until the bake is measured, HB-0661)
		{gameobject_category::station, 2},
	}};

	[[nodiscard]] constexpr bool gameobject_category_extents_in_enum_order()
	{
		for (std::size_t i = 0; i < gameobject_category_extents.size(); ++i)
		{
			if (static_cast<std::int64_t>(gameobject_category_extents[i].category) !=
			    gameobject_category_first + static_cast<std::int64_t>(i))
			{
				return false;
			}
		}
		return true;
	}

	static_assert(gameobject_category_extents_in_enum_order(),
	              "gameobject_category_extents needs one row per category, in enum order");

	// The streaming radius of a category, Chebyshev tiles from an anchor: view + art + margin.
	[[nodiscard]] constexpr int gameobject_category_stream_radius_tiles(gameobject_category category)
	{
		const std::size_t index = static_cast<std::size_t>(static_cast<std::int64_t>(category) - gameobject_category_first);
		return gameobject_view_half_extent_tiles + gameobject_category_extents[index].art_extent_tiles +
		       gameobject_stream_margin_tiles;
	}

	// What an object streams at: its category's radius, widened to its own use range so a player who may use it
	// (a range is measured to the anchor) always has it. use_range 0 = the type is not click-to-use.
	[[nodiscard]] constexpr int gameobject_stream_radius_tiles(gameobject_category category, int use_range)
	{
		return std::max(gameobject_category_stream_radius_tiles(category), use_range);
	}

	static_assert(gameobject_category_stream_radius_tiles(gameobject_category::building) == 37 &&
	              gameobject_category_stream_radius_tiles(gameobject_category::prop) == 29 &&
	              gameobject_category_stream_radius_tiles(gameobject_category::tree) == 28 &&
	              gameobject_category_stream_radius_tiles(gameobject_category::decal) == 16 &&
	              gameobject_category_stream_radius_tiles(gameobject_category::resource) == 18 &&
	              gameobject_category_stream_radius_tiles(gameobject_category::station) == 18,
	              "the per-category object streaming radii of HB-0340");

	// hb_world gameobjects.display_id is the client art id and travels as a uint16, so its CHECK is 1..65535.
	inline constexpr std::int64_t gameobject_display_id_first = 1;
	inline constexpr std::int64_t gameobject_display_id_last = 65535;

	// hb_world gameobject_dialog.dialog_id: which CLIENT window a click-to-use object opens (HB-0326). Stored and sent
	// as a byte, so the values never renumber; the window's text is client-side (lang.json).
	enum class gameobject_dialog_kind : std::uint8_t
	{
		mailbox = 1,
		// HB-0661: a crafting station's window; sent for a `station` action, mapped from the station_type (never stored)
		cooking_station = 2,
	};

	inline constexpr std::int64_t gameobject_dialog_kind_first = static_cast<std::int64_t>(gameobject_dialog_kind::mailbox);
	inline constexpr std::int64_t gameobject_dialog_kind_last = static_cast<std::int64_t>(gameobject_dialog_kind::mailbox);

	// hb_world gameobject_stations.station_type (HB-0661): what a station lets a player craft. Stored and sent as a
	// byte (gameobject_interactions action_kind, recipes cache), so the values never renumber.
	enum class station_type : std::uint8_t
	{
		cooking = 1,
		alchemy = 2, // HB-0834: brewed in an alchemy bowl, an ITEM; no gameobject carries it
	};

	inline constexpr std::int64_t station_type_first = static_cast<std::int64_t>(station_type::cooking);
	inline constexpr std::int64_t station_type_last = static_cast<std::int64_t>(station_type::alchemy);

	// A gameobject_stations row (a placed station) takes cooking only; the alchemy bowl is an item (HB-0834).
	inline constexpr std::int64_t gameobject_station_type_last = static_cast<std::int64_t>(station_type::cooking);

	// A recipe's station_type: every station type, the bowl included.
	[[nodiscard]] constexpr bool is_valid_station_type(std::int64_t stored)
	{
		return stored >= station_type_first && stored <= station_type_last;
	}

	// A gameobject_stations.station_type: a type a placed object can be.
	[[nodiscard]] constexpr bool is_valid_gameobject_station_type(std::int64_t stored)
	{
		return stored >= station_type_first && stored <= gameobject_station_type_last;
	}

	// The window a station type opens (the dialog row is not stored: a station's dialog follows its type).
	[[nodiscard]] constexpr gameobject_dialog_kind station_dialog_kind(station_type type)
	{
		switch (type)
		{
		case station_type::cooking:
		case station_type::alchemy: // unreachable: a gameobject station is validated to cooking
			break;
		}
		return gameobject_dialog_kind::cooking_station;
	}

	// What a click on an interactive object type does, as the gameobject_interactions cache tells the client (the
	// cursor and the walk-in); the server derives it from which action table holds the type's row. The cache row's
	// action_kind narrows it: for `dialog` the gameobject_dialog_kind; 0 = the action has no kind.
	enum class gameobject_action : std::uint8_t
	{
		dialog = 1,
		// HB-0645: a resource node, struck with attack_request; action_kind = the professions id it trains
		strike = 2,
		// HB-0661: a crafting station; action_kind = the station_type
		station = 3,
		// HB-0815: a herb, picked by hand; action_kind = the professions id
		gather = 4,
	};

	// gameobject_use_rules.use_range bounds, in Chebyshev tiles from the player's tile to the object's anchor. The
	// anchor itself becomes blocked once footprints land, so 0 would be unusable. The top is the widest streaming
	// radius an object may be given: gameobject_stream_radius_tiles widens a usable object to its use range, since a
	// client cannot click an object it was never sent.
	// HB-0645: a resource node is struck from an adjacent tile, like a basic swing (Chebyshev to its anchor).
	inline constexpr int resource_strike_range_tiles = 1;
	// One landed strike spends this many of the node's hits_to_deplete (attack_event.damage shows it).
	inline constexpr int resource_strike_charges = 1;
	// A node's charges (drops until it vanishes) roll in [this, hits_to_deplete]: a rock always yields at least two
	// drops (user 2026-10-23); a ceiling below it clamps, so a ceiling of 1 is exactly 1.
	inline constexpr int resource_min_charges = 2;

	// The categories a gameobject_resource_rules row may make strikable: a resource node placed at runtime, or (HB-0750)
	// a static map tree, felled by Wood Gathering and returned at its own spot.
	[[nodiscard]] constexpr bool is_strikable_category(gameobject_category category)
	{
		return category == gameobject_category::resource || category == gameobject_category::tree;
	}

	// HB-0660: an item effect places_gameobject's lifetime_seconds is 1..this.
	inline constexpr std::int64_t placed_gameobject_lifetime_max_s = 86400;

	inline constexpr std::int64_t gameobject_use_range_min = 1;
	inline constexpr int gameobject_use_range_max = 30;

	[[nodiscard]] constexpr bool is_valid_gameobject_category(std::int64_t stored)
	{
		return stored >= gameobject_category_first && stored <= gameobject_category_last;
	}

	[[nodiscard]] constexpr bool is_valid_gameobject_display_id(std::int64_t stored)
	{
		return stored >= gameobject_display_id_first && stored <= gameobject_display_id_last;
	}

	[[nodiscard]] constexpr bool is_valid_gameobject_dialog_kind(std::int64_t stored)
	{
		return stored >= gameobject_dialog_kind_first && stored <= gameobject_dialog_kind_last;
	}

	[[nodiscard]] constexpr bool is_valid_gameobject_use_range(std::int64_t stored)
	{
		return stored >= gameobject_use_range_min && stored <= gameobject_use_range_max;
	}

} // namespace hb::shared::game
