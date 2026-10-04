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
	};

	inline constexpr std::int64_t gameobject_category_first = static_cast<std::int64_t>(gameobject_category::tree);
	inline constexpr std::int64_t gameobject_category_last = static_cast<std::int64_t>(gameobject_category::decal);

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
	              gameobject_category_stream_radius_tiles(gameobject_category::decal) == 16,
	              "the per-category object streaming radii of HB-0340");

	// hb_world gameobjects.display_id is the client art id and travels as a uint16, so its CHECK is 1..65535.
	inline constexpr std::int64_t gameobject_display_id_first = 1;
	inline constexpr std::int64_t gameobject_display_id_last = 65535;

	// hb_world gameobject_dialog.dialog_id: which CLIENT window a click-to-use object opens (HB-0326). Stored and sent
	// as a byte, so the values never renumber; the window's text is client-side (lang.json).
	enum class gameobject_dialog_kind : std::uint8_t
	{
		mailbox = 1,
	};

	inline constexpr std::int64_t gameobject_dialog_kind_first = static_cast<std::int64_t>(gameobject_dialog_kind::mailbox);
	inline constexpr std::int64_t gameobject_dialog_kind_last = static_cast<std::int64_t>(gameobject_dialog_kind::mailbox);

	// What a click on an interactive object type does, as the gameobject_interactions cache tells the client (the
	// cursor and the walk-in); the server derives it from which action table holds the type's row. The cache row's
	// action_kind narrows it: for `dialog` the gameobject_dialog_kind; 0 = the action has no kind.
	enum class gameobject_action : std::uint8_t
	{
		dialog = 1,
	};

	// gameobject_use_rules.use_range bounds, in Chebyshev tiles from the player's tile to the object's anchor. The
	// anchor itself becomes blocked once footprints land, so 0 would be unusable. The top is the widest streaming
	// radius an object may be given: gameobject_stream_radius_tiles widens a usable object to its use range, since a
	// client cannot click an object it was never sent.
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
