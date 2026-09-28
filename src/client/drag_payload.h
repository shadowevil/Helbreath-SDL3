#pragma once

#include "dialog_id.h"

#include <cstdint>

namespace hb::client
{

	// Where a drag started, so a drop target knows what a drop MEANS: a bag-slot drag dropped on the bag is a
	// reposition, an equip-slot drag dropped on the bag is an unequip.
	enum class drag_source_kind : std::uint8_t
	{
		bag_slot,   // dragged out of the inventory's free-float bag
		equip_slot, // dragged off a character-sheet equip slot or the paper-doll figure
	};

	// The item currently held on the cursor. The drag_broker owns exactly one of these while a drag is live.
	// The source dialog fills it on begin_item_drag; the broker carries it across windows (drawing the floating
	// icon) and hands it to whatever drop target accepts it on release (or the world-drop seam). Plain data:
	// bare snake_case fields, no m_.
	struct drag_payload
	{
		std::uint64_t guid = 0; // durable item-instance id (all the unequip / move / drop senders need)
		std::uint16_t display_id = 0; // catalog display id (kept for a future re-resolve of the icon)
		int pack_frame = 0;     // pre-resolved pack-icon atlas frame (source bakes the wearer sex in)
		int equip_position = 0; // 0 = not equippable; non-zero = an equip slot id (drives equip targets later)

		drag_source_kind source_kind = drag_source_kind::bag_slot;
		dialog_id source_dialog_id = dialog_id::inventory; // the dialog that started the drag (a target ignores
		                                                   // a drop from itself); set by the source on begin
	};

} // namespace hb::client
