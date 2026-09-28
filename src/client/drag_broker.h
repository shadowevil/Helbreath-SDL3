#pragma once

#include "drag_payload.h"

#include <functional>

namespace hb::client
{

	class dialog_manager;
	class renderer;
	struct screen_context;

	// Sits inside the dialog_manager and owns the one in-flight item drag. When any dialog begins a drag it
	// populates the broker; the broker then owns the floating icon (drawn at the live UI scale about the cursor,
	// across every window, AFTER the dialog stack) and, on release, asks the manager to deliver the payload to
	// the front-most opted-in drop target under the cursor - or, failing that, the world-drop seam - else
	// reports a snap-back. It never touches dialogs directly: targets accept via item_drop_target and the source
	// snaps itself back. The cursor is always read from screen_context (raw UI space), never from event coords
	// (those are pre-mapped into a particular window and would be wrong here).
	class drag_broker
	{
	public:
		enum class drop_result : std::uint8_t
		{
			accepted, // a drop target (or the world seam) consumed it; the source must NOT persist or snap back
			rejected, // nothing took it; the source snaps back (bag) or simply leaves the item put (equip slot)
		};

		explicit drag_broker(dialog_manager& owner) : m_manager(owner) {}

		[[nodiscard]] bool active() const { return m_active; }
		[[nodiscard]] const drag_payload& payload() const { return m_payload; }

		// Called by a source dialog via dialog::begin_item_drag. grab_offset = the cursor's NATIVE-pixel offset
		// within the icon at the grab, so the floating draw keeps the grabbed point under the cursor.
		void begin_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y);
		// Resolve the drop at the current cursor (read from ctx). Always ends the drag.
		[[nodiscard]] drop_result end_drag(screen_context& ctx);
		// Hard cancel (a modal stole focus mid-drag, or the source closed): resets the source's local drag state
		// via its cancel_drag() and clears the broker. No drop callback fires.
		void cancel();

		// FUTURE SEAM: the in-game screen sets this; the broker calls it when a drop lands on no dialog target. It
		// drops the payload on the player's current tile. Adding the ground protocol later touches ONLY that
		// handler - never the broker or any dialog. Empty / returning false => no world fallback (snap-back).
		void set_world_drop_handler(std::function<bool(const drag_payload&)> handler)
		{
			m_world_drop = std::move(handler);
		}

		// Drawn by the caller via dialog_manager::broker(), after the under-hud stack and before the HUD (where
		// the inventory's floating icon used to sit). The held-item TOOLTIP stays with the source dialog.
		void render_overlay(renderer& target, screen_context& ctx) const;

	private:
		dialog_manager& m_manager; // non-owning; delivers the drop + looks up the source for cancel
		bool m_active = false;
		drag_payload m_payload{};
		int m_grab_dx = 0; // native-pixel cursor offset within the icon (for the floating draw)
		int m_grab_dy = 0;
		std::function<bool(const drag_payload&)> m_world_drop;
	};

} // namespace hb::client
