#include "drag_broker.h"

#include "dialog.h" // dialog_manager (deliver_drop / find) + dialog (cancel_drag)
#include "graphics_settings.h" // min_ui_scale / max_ui_scale
#include "item_catalog.h"      // pack_atlas_sprite
#include "renderer.h"
#include "screen.h" // screen_context (mouse_x/mouse_y, item_atlases, graphics)
#include "sprite.h"
#include "sprite_collection.h"

#include <algorithm>

namespace hb::client
{
	void drag_broker::begin_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y)
	{
		m_payload = payload;
		m_grab_dx = grab_offset_x;
		m_grab_dy = grab_offset_y;
		m_active = true;
	}

	drag_broker::drop_result drag_broker::end_drag(screen_context& ctx)
	{
		const drag_payload payload = m_payload; // copy: delivery may reset us via a callback
		m_active = false;
		if (m_manager.deliver_drop(payload, ctx))
		{
			return drop_result::accepted;
		}
		if (m_world_drop && m_world_drop(payload))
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
		// draw the icon at the live UI scale ABOUT the cursor, so the grabbed point stays exactly under the cursor
		// at the same size the source window drew it (which scales about its own centre). top-left is the cursor
		// minus the native grab offset; the scale-about-cursor then places the grab point back on the cursor.
		const float scale = effective_ui_scale(ctx.graphics.ui_scale); // same source as the dialog render + cursor map
		sprite& pack = ctx.item_atlases[item_catalog::pack_atlas_sprite];
		target.push_scale_about(scale, ctx.mouse_x, ctx.mouse_y);
		pack.draw(target, static_cast<std::size_t>(m_payload.pack_frame), ctx.mouse_x - m_grab_dx,
		          ctx.mouse_y - m_grab_dy);
		target.pop_scale();
	}

} // namespace hb::client
