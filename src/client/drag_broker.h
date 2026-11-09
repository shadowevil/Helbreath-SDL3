#pragma once

#include "drag_payload.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace hb::client
{

	class dialog;
	class dialog_manager;
	class renderer;
	struct screen_context;

	// HB-0834: bag items a window holds (a reagent on a star point, a letter's attachment, the repair slot). The bag
	// draws a fully held item faded, as the 1999 client drew a disabled one, with zero interaction, until released: by
	// the holder, by its window closing, or by the item leaving the bag. A window reaches it through
	// dialog::hold_bag_items; the in-game screen through the broker.
	// Holds are per UNIT (user, 2026-11-02: only the units a window uses are disabled): a window holds a row_id AND a
	// unit count. An item fades only when every unit of its stack is held; a partly held stack stays live and every
	// bag action is limited to its free units.
	struct bag_hold
	{
		static constexpr int whole_stack = 1 << 28; // "every unit": a letter's attachment, the repair slot

		std::uint64_t row_id = 0;
		int units = 1;
	};

	class bag_reservations
	{
	public:
		// replaces everything `owner` held with `holds`; entries with no row_id or no units are skipped. A holder never
		// asks for more than its own free units (see free_units_for)
		void hold(dialog_id owner, std::span<const bag_hold> holds);
		void release(dialog_id owner);
		[[nodiscard]] int held_units(std::uint64_t row_id) const;                         // across every owner
		[[nodiscard]] int held_units_by(std::uint64_t row_id, dialog_id owner) const;
		[[nodiscard]] bool reserved(std::uint64_t row_id) const { return held_units(row_id) > 0; } // any unit held
		[[nodiscard]] bool held_by(std::uint64_t row_id, dialog_id owner) const { return held_units_by(row_id, owner) > 0; }
		// the units of a `stack` no window holds, and the units no window OTHER than `owner` holds
		[[nodiscard]] int free_units(std::uint64_t row_id, int stack) const;
		[[nodiscard]] int free_units_for(std::uint64_t row_id, int stack, dialog_id owner) const;
		// every unit held: the bag draws it faded and takes no input on it
		[[nodiscard]] bool disabled(std::uint64_t row_id, int stack) const
		{
			return reserved(row_id) && free_units(row_id, stack) <= 0;
		}
		[[nodiscard]] bool empty() const { return m_holds.empty(); }
		// drops every hold whose item `in_bag(row_id)` says is gone (consumed, dropped, sold)
		template <typename Present>
		void release_absent(Present in_bag)
		{
			std::erase_if(m_holds, [&](const hold_entry& entry) { return !in_bag(entry.row_id); });
		}
		// drops every hold whose window `open(owner)` says is closed
		template <typename Open>
		void release_closed(Open open)
		{
			std::erase_if(m_holds, [&](const hold_entry& entry) { return !open(entry.owner); });
		}

	private:
		struct hold_entry
		{
			dialog_id owner = dialog_id::inventory;
			std::uint64_t row_id = 0;
			int units = 0;
		};
		std::vector<hold_entry> m_holds;

		// the units the owners `wanted(owner)` hold of a row_id, summed wide and capped (whole-stack holds never overflow)
		template <typename Wanted>
		[[nodiscard]] int units_held(std::uint64_t row_id, Wanted wanted) const
		{
			std::int64_t total = 0;
			for (const hold_entry& entry : m_holds)
			{
				total += entry.row_id == row_id && row_id != 0 && wanted(entry.owner) ? entry.units : 0;
			}
			return static_cast<int>(std::min<std::int64_t>(total, bag_hold::whole_stack));
		}
	};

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

		// The amount-picker seam (set by the in-game screen): asks "how many?" in [1, max] through the kit's quantity
		// dialog, default 1; `on_amount` runs with the amount on confirm and never on cancel. A holding window reaches
		// it through dialog::pick_hold_units.
		void set_amount_picker(std::function<void(int max, std::function<void(int)> on_amount)> picker)
		{
			m_amount_picker = std::move(picker);
		}
		// The callback gets the asking window looked up by id when OK fires (never a captured pointer: the window
		// may have closed meanwhile) and does not run at all if it is gone
		void ask_amount(dialog_id owner, int max, std::function<void(dialog&, int)> on_amount) const;

		// Drawn by the caller via dialog_manager::broker(), after the under-hud stack and before the HUD (where
		// the inventory's floating icon used to sit). The held-item TOOLTIP stays with the source dialog.
		void render_overlay(renderer& target, screen_context& ctx) const;

		// the bag items windows hold; a held item's drag is delivered to its holder only, never the world
		[[nodiscard]] bag_reservations& reservations() { return m_reservations; }
		[[nodiscard]] const bag_reservations& reservations() const { return m_reservations; }

	private:
		dialog_manager& m_manager; // non-owning; delivers the drop + looks up the source for cancel
		[[nodiscard]] drop_result deliver(const drag_payload& payload, screen_context& ctx);

		bool m_active = false;
		bool m_resolving = false;
		drag_payload m_payload{};
		int m_grab_dx = 0; // native-pixel cursor offset within the icon (for the floating draw)
		int m_grab_dy = 0;
		std::function<bool(const drag_payload&)> m_world_drop;
		std::function<void(int, std::function<void(int)>)> m_amount_picker;
		bag_reservations m_reservations;
	};

} // namespace hb::client
