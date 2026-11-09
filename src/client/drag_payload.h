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
		warehouse_row, // dragged out of a warehouse list (HB-0896): dropped on the bag it is a take
	};

	// The item held on the cursor: filled by the source dialog, carried across windows by the drag_broker,
	// and handed to the drop target that accepts it on release (or the world-drop seam).
	struct drag_payload
	{
		std::uint64_t row_id = 0; // durable item-instance id (all the unequip / move / drop senders need)
		std::uint16_t display_id = 0; // catalog display id (kept for a future re-resolve of the icon)
		int item_id = 0;              // gameplay definition id: the icon's tint (HB-0450)
		std::uint16_t color_id = 0;   // HB-0597: this copy's dye (0 = the definition's tint)
		int affix_id = 0;             // HB-0840: this copy's affix, whose tint shows when there is no dye
		int inventory_frame = 0;     // pre-resolved inventory-icon atlas frame (source bakes the wearer sex in)
		int equip_position = 0; // 0 = not equippable; non-zero = an equip slot id (drives equip targets later)

		drag_source_kind source_kind = drag_source_kind::bag_slot;
		dialog_id source_dialog_id = dialog_id::inventory; // a target ignores a drop from its own dialog
	};

} // namespace hb::client
