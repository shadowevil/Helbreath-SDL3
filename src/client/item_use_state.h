#pragma once

#include <cstdint>

namespace hb::client
{

	// What the local player is doing with an item or an object, beyond plain play (HB-0660 / HB-0661). Fishing joins
	// this later. Anything other than none is a client-side mode that a world click does not walk out of.
	enum class item_use_state : std::uint8_t
	{
		none,
		placing_object, // a placeable item is armed: a ghost follows the cursor, a click on a free neighbour places it
		using_station,  // a crafting station's window is open: movement is locked until it closes
	};

} // namespace hb::client
