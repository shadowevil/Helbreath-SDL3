#pragma once

#include "shared/game/item.h" // item_sub_type

#include <cstdint>

namespace hb::client
{

	// What the local player is doing with an item or an object, beyond plain play (HB-0660 / HB-0661 / HB-0715).
	// Anything other than none is a client-side mode that a world click does not walk out of.
	enum class item_use_state : std::uint8_t
	{
		none,
		placing_object, // a placeable item is armed: a ghost follows the cursor, a click on a free neighbour places it
		using_station,  // a crafting station's window is open: movement is locked until it closes
		fishing,        // a rod is armed: a click on water casts, on the bobber strikes; Esc or right-click ends it
	};

	// HB-0715: a fishing rod is used from the bag (it is not worn) and arms a cast; the one test the bag and the
	// screen share
	[[nodiscard]] constexpr bool is_fishing_rod(std::uint16_t item_sub_type)
	{
		return item_sub_type == static_cast<std::uint16_t>(hb::shared::game::item_sub_type::fishing_pole);
	}

} // namespace hb::client
