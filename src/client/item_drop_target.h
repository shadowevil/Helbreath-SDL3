#pragma once

#include "drag_payload.h"

namespace hb::client
{

	class renderer;
	struct screen_context;

	// A stateless capability a dialog opts into (found via dialog::as_drop_target()). Coordinates are
	// target-local, already unscaled; accept_drop must never open/close dialogs, only queue owner callbacks.
	class item_drop_target
	{
	public:
		virtual ~item_drop_target() = default;

		// Can this target take THIS payload dropped at (local_x, local_y)? Cheap, const; the broker asks only the
		// front-most opted-in window under the cursor.
		[[nodiscard]] virtual bool can_accept_drop(const drag_payload& payload, int local_x, int local_y) const = 0;

		// Perform the drop; return true if consumed (the source then neither persists nor snaps back). Fires the
		// appropriate owner callback (reposition / unequip / equip).
		virtual bool accept_drop(const drag_payload& payload, int local_x, int local_y, screen_context& ctx) = 0;
		// HB-0834: true when a taken drop only names the item (the alchemy slots) and the item stays in its source,
		// which then snaps it back home instead of waiting for a snapshot to move it.
		[[nodiscard]] virtual bool keeps_source_item() const { return false; }
	};

} // namespace hb::client
