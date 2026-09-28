#pragma once

#include "drag_payload.h"

namespace hb::client
{

	class renderer;
	struct screen_context;

	// A capability "sub-base" tacked onto a dialog that opts INTO receiving dropped items - it is NOT a dialog
	// and carries no state. The drag_broker discovers it through dialog::as_drop_target() (a window without the
	// capability returns nullptr there and is never a target). A dialog that wants drops multiply-inherits this
	// alongside dialog and overrides as_drop_target() to return itself.
	//
	// The coordinates handed to both calls are TARGET-LOCAL, already mapped out of the UI scale about this
	// window's centre (exactly the space the window's own handle_page_event sees), so a target hit-tests its
	// own native rects directly. Contract: accept_drop MUST NOT open/close/spawn dialogs (it would invalidate
	// the manager's iteration mid-resolution) - it may only fire owner callbacks that queue work.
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
	};

} // namespace hb::client
