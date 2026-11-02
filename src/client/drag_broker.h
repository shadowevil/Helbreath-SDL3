#pragma once

#include "drag_payload.h"

#include <functional>

namespace hb::client
{

	class dialog_manager;
	class renderer;
	struct screen_context;

	// The one in-flight item drag, owned by the dialog_manager: the floating icon, then delivery to the front
	// drop target, else the world-drop seam, else snap-back (decisions/ui-window-system.md, drag broker).
	class drag_broker
	{
	public:
		enum class drop_result : std::uint8_t
		{
			accepted,   // a drop target (or the world seam) consumed it; the source must NOT persist or snap back
			rejected,   // nothing took it; the source snaps back (bag) or simply leaves the item put (equip slot)
			referenced, // a target took a reference and the item stays where it was (HB-0834): the source snaps back
		};

		explicit drag_broker(dialog_manager& owner) : m_manager(owner) {}

		[[nodiscard]] bool active() const { return m_active; }
		// a drop is being delivered (its targets may open a modal from inside it)
		[[nodiscard]] bool resolving() const { return m_resolving; }
		[[nodiscard]] const drag_payload& payload() const { return m_payload; }

		// Called by a source dialog via dialog::begin_item_drag. grab_offset = the cursor's NATIVE-pixel offset
		// within the icon at the grab, so the floating draw keeps the grabbed point under the cursor.
		void begin_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y);
		// Resolve the drop at the current cursor (read from ctx). Always ends the drag.
		[[nodiscard]] drop_result end_drag(screen_context& ctx);
		// Hard cancel (a modal stole focus mid-drag, or the source closed): resets the source's local drag state
		// via its cancel_drag() and clears the broker. No drop callback fires.
		void cancel();

		// The world-drop seam (set by the in-game screen): a drop on no dialog lands on the player's tile.
		// Empty / returning false => snap-back.
		void set_world_drop_handler(std::function<bool(const drag_payload&)> handler)
		{
			m_world_drop = std::move(handler);
		}

		// Drawn by the caller via dialog_manager::broker(), after the under-hud stack and before the HUD (where
		// the inventory's floating icon used to sit). The held-item TOOLTIP stays with the source dialog.
		void render_overlay(renderer& target, screen_context& ctx) const;

	private:
		dialog_manager& m_manager; // non-owning; delivers the drop + looks up the source for cancel
		[[nodiscard]] drop_result deliver(const drag_payload& payload, screen_context& ctx);

		bool m_active = false;
		bool m_resolving = false;
		drag_payload m_payload{};
		int m_grab_dx = 0; // native-pixel cursor offset within the icon (for the floating draw)
		int m_grab_dy = 0;
		std::function<bool(const drag_payload&)> m_world_drop;
	};

} // namespace hb::client
