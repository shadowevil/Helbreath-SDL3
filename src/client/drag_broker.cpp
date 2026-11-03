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
	void bag_reservations::hold(dialog_id owner, std::span<const std::uint64_t> guids)
	{
		release(owner);
		for (const std::uint64_t guid : guids)
		{
			// a hold is exclusive: the first window to hold an item keeps it until it lets go
			if (guid != 0 && !reserved(guid))
			{
				m_holds.push_back(hold_entry{owner, guid});
			}
		}
	}

	void bag_reservations::release(dialog_id owner)
	{
		std::erase_if(m_holds, [owner](const hold_entry& entry) { return entry.owner == owner; });
	}

	bool bag_reservations::reserved(std::uint64_t guid) const
	{
		return guid != 0 && std::ranges::any_of(m_holds, [guid](const hold_entry& entry) { return entry.guid == guid; });
	}

	bool bag_reservations::held_by(std::uint64_t guid, dialog_id owner) const
	{
		return std::ranges::any_of(m_holds, [&](const hold_entry& entry) { return entry.guid == guid && entry.owner == owner; });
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
		const bool held = payload.source_kind == drag_source_kind::bag_slot && m_reservations.reserved(payload.guid);
		if (!held && m_world_drop && m_world_drop(payload))
		{
			return drop_result::accepted;
		}
		return drop_result::rejected;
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
			source->cancel_drag(); // the source clears its own m_drag_guid + snaps any transient icon home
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
			                  item_art::color_of_piece(ctx.content, m_payload.item_id, m_payload.color_id));
		target.push_scale_about(scale, ctx.mouse_x, ctx.mouse_y);
		art.art->draw(target, art.frame, ctx.mouse_x - m_grab_dx, ctx.mouse_y - m_grab_dy);
		target.pop_scale();
	}

} // namespace hb::client
