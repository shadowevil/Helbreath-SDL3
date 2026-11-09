#include "drag_broker.h"

#include "dialog.h" // dialog_manager (deliver_drop / find) + dialog (cancel_drag)
#include "graphics_settings.h" // min_ui_scale / max_ui_scale
#include "item_art.h"
#include "item_catalog.h"      // inventory_atlas_sprite
#include "renderer.h"
#include "scoped_flag.h"
#include "screen.h" // screen_context (mouse_x/mouse_y, item_atlases, graphics)
#include "sprite.h"
#include "sprite_collection.h"

#include <algorithm>

namespace hb::client
{
	void bag_reservations::hold(dialog_id owner, std::span<const bag_hold> holds)
	{
		release(owner);
		for (const bag_hold& wanted : holds)
		{
			if (wanted.row_id != 0 && wanted.units > 0)
			{
				m_holds.push_back(hold_entry{owner, wanted.row_id, wanted.units});
			}
		}
	}

	void bag_reservations::release(dialog_id owner)
	{
		std::erase_if(m_holds, [owner](const hold_entry& entry) { return entry.owner == owner; });
	}

	int bag_reservations::held_units(std::uint64_t row_id) const
	{
		return units_held(row_id, [](dialog_id) { return true; });
	}

	int bag_reservations::held_units_by(std::uint64_t row_id, dialog_id owner) const
	{
		return units_held(row_id, [owner](dialog_id holder) { return holder == owner; });
	}

	int bag_reservations::free_units(std::uint64_t row_id, int stack) const
	{
		return std::max(0, stack - held_units(row_id));
	}

	int bag_reservations::free_units_for(std::uint64_t row_id, int stack, dialog_id owner) const
	{
		const int others = units_held(row_id, [owner](dialog_id holder) { return holder != owner; });
		return std::max(0, stack - others);
	}

	void drag_broker::begin_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y)
	{
		m_payload = payload;
		m_grab_dx = grab_offset_x;
		m_grab_dy = grab_offset_y;
		m_active = true;
	}

	drag_broker::drop_result drag_broker::end_drag(screen_context& ctx)
	{
		if (!m_active)
		{
			return drop_result::rejected; // already ended or cancelled: a payload is never delivered twice
		}
		const drag_payload payload = m_payload; // copy: delivery may reset us via a callback
		m_active = false;
		m_payload = drag_payload{};
		const scoped_flag resolving(m_resolving);
		return deliver(payload, ctx);
	}

	drag_broker::drop_result drag_broker::deliver(const drag_payload& payload, screen_context& ctx)
	{
		if (const drop_result taken = m_manager.deliver_drop(payload, ctx); taken != drop_result::rejected)
		{
			return taken;
		}
		if (m_world_drop && m_world_drop(payload))
		{
			return drop_result::accepted;
		}
		return drop_result::rejected;
	}

	void drag_broker::ask_amount(dialog_id owner, int max, std::function<void(dialog&, int)> on_amount) const
	{
		if (!m_amount_picker)
		{
			return;
		}
		m_amount_picker(max,
		                [this, owner, on_amount = std::move(on_amount)](int amount)
		                {
			                if (dialog* asker = m_manager.find(owner); asker != nullptr)
			                {
				                on_amount(*asker, amount);
			                }
		                });
	}

	void drag_broker::cancel()
	{
		if (!m_active)
		{
			return;
		}
		const dialog_id source_id = m_payload.source_dialog_id;
		m_active = false;
		m_payload = drag_payload{};
		if (dialog* source = m_manager.find(source_id); source != nullptr)
		{
			source->cancel_drag(); // the source clears its own m_drag_row_id + snaps any transient icon home
		}
	}

	void drag_broker::render_overlay(renderer& target, screen_context& ctx) const
	{
		if (!m_active)
		{
			return;
		}
		// scaled ABOUT the cursor at the live UI scale, so the grabbed point stays under it at the source's size
		const float scale = effective_ui_scale(ctx.graphics.ui_scale); // same source as the dialog render + cursor map
		// the icon, or its recolor when the item has a tint (HB-0441)
		const item_art::frame_ref art =
			item_art::resolve(target, ctx.item_atlases, item_catalog::inventory_atlas_sprite, m_payload.display_id,
			                  m_payload.inventory_frame,
			                  item_art::color_of_copy(ctx.content, m_payload.item_id, m_payload.color_id,
			                                          m_payload.affix_id));
		target.push_scale_about(scale, ctx.mouse_x, ctx.mouse_y);
		art.art->draw(target, art.frame, ctx.mouse_x - m_grab_dx, ctx.mouse_y - m_grab_dy);
		target.pop_scale();
	}

} // namespace hb::client
