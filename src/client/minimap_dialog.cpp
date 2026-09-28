#include "minimap_dialog.h"

#include "asset_ids.h"
#include "graphics_settings.h" // min_ui_scale / max_ui_scale
#include "minimap.h"
#include "screen.h"
#include "sprite.h"

#include <cmath>

namespace hb::client
{
	namespace
	{

		constexpr int view_height = 480;  // the in-game UI view is 480 tall; its width fills the window
		constexpr int frame_size = 168;   // the framed minimap widget (ui_widgets::minimap_frame art)
		constexpr int border = 13;        // the frame's border thickness; the map shows in the inner hole
		constexpr int overlap = 2;        // grow the map under the frame's inner edge so there is no seam
		constexpr int content_inset = border - overlap;              // 11
		constexpr int content_size = frame_size - 2 * content_inset; // 146
		constexpr int corner_margin = 0;  // flush to the corner (the classic minimap seats flush)

	} // namespace

	minimap_dialog::minimap_dialog()
		: dialog(dialog_id::minimap, std::string{}, dialog_tier::normal)
	{
		set_size(frame_size, frame_size);
	}

	void minimap_dialog::on_open(screen_context& ctx)
	{
		// seat flush in the top-right corner BEFORE the first render (no flash); the manager then restores the
		// corner the user last parked it in. The snap needs the live window width + UI scale.
		m_ui_width = ctx.target.ui_width();
		m_scale = effective_ui_scale(ctx.graphics.ui_scale);
		set_size(frame_size, frame_size);
		snap_to_corner(true, false); // default corner; the user drags it anywhere, the manager remembers it
	}

	void minimap_dialog::layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& ctx)
	{
		// keep the snapping inputs fresh every frame (the window or UI scale can change); the initial corner is
		// seated in on_open and then owned by the user's drags + the manager's position restore.
		m_ui_width = ctx.target.ui_width();
		m_scale = effective_ui_scale(ctx.graphics.ui_scale);
		m_panel.width = frame_size;
		m_panel.height = frame_size;
		// Re-seat the docked corner against the LIVE window metrics every frame (except mid-drag, so a drag can
		// carry the widget freely). A teleport, a resolution switch, or a fullscreen toggle changes ui_width and
		// moves the window's edge; an absolute position saved against the OLD width would leave the minimap floating
		// inward, off its corner. Re-resolving which corner the panel currently occupies and re-flushing it there
		// keeps it hugging the edge across all of those. It is idempotent at a standstill - after a snap the panel
		// centre sits firmly in one half of the window - so the widget holds its corner without drift.
		if (!is_capturing())
		{
			reseat_in_corner();
		}
	}

	void minimap_dialog::render_background(renderer& target, screen_context& ctx)
	{
		m_ui_width = ctx.target.ui_width(); // remember it for corner snapping after a drag
		m_scale = effective_ui_scale(ctx.graphics.ui_scale);
		if (m_minimap == nullptr)
		{
			return;
		}
		// the map content first, then the frame ON TOP (its inner lip covers the map's outer edge, no seam) - the
		// player marker is the facing arrow (0 deg = north; directions are 0-7 clockwise, 45 deg per step).
		const rect content{m_panel.x + content_inset, m_panel.y + content_inset, content_size, content_size};
		m_minimap->draw(target, content, m_player_x, m_player_y, &ctx.ui_widgets[ui_widgets::player_marker],
		                static_cast<double>(m_facing) * 45.0, ui_widgets::hud_player_marker);
		if (!m_minimap->is_empty())
		{
			ctx.ui_widgets[ui_widgets::minimap_frame].draw(target, ui_widgets::hud_minimap_frame, m_panel.x,
			                                               m_panel.y);
		}
	}

	bool minimap_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& /*ctx*/)
	{
		// a wheel over the minimap zooms it (the +/- keys + the Settings Debug tab drive zoom elsewhere). Other
		// presses fall through so the base can drag the whole widget.
		if (incoming.type == event_type::mouse_wheel && incoming.wheel != 0 && m_minimap != nullptr &&
		    !m_minimap->is_empty() && m_panel.contains(incoming.x, incoming.y))
		{
			m_minimap->cycle_zoom(incoming.wheel > 0 ? 1 : -1); // wheel up = zoom in (toward zoomed-in)
			if (m_on_zoom_changed)
			{
				m_on_zoom_changed();
			}
			return true;
		}
		return false;
	}

	void minimap_dialog::snap_to_corner(bool to_right, bool to_bottom)
	{
		// The base renders the window scaled about its centre by m_scale, so the on-screen footprint is
		// frame_size*m_scale centred on the logical panel centre - the logical edge is NOT the rendered edge. To
		// seat a SCALED edge flush against the window we offset the logical position: a near (left/top) edge sits
		// at half*(scale-1), a far (right/bottom) edge at extent - half*(1+scale). At scale 1 these collapse to
		// the plain 0 / extent-frame_size corners.
		const float half = static_cast<float>(frame_size) / 2.0f;
		const int near_off = static_cast<int>(std::lround(half * (m_scale - 1.0f)));
		const int far_x = m_ui_width - static_cast<int>(std::lround(half * (1.0f + m_scale)));
		const int far_y = view_height - static_cast<int>(std::lround(half * (1.0f + m_scale)));
		set_position(to_right ? far_x : near_off + corner_margin, to_bottom ? far_y : near_off + corner_margin);
	}

	void minimap_dialog::reseat_in_corner()
	{
		// pick the corner the panel currently occupies (which half of the window its centre lands in) and flush its
		// scaled footprint there against the live ui_width. Shared by the drag-release snap and the per-frame
		// re-seat so both resolve the corner the same way (view_height is a fixed 480, so only the width varies).
		const int centre_x = m_panel.x + frame_size / 2;
		const int centre_y = m_panel.y + frame_size / 2;
		snap_to_corner(centre_x >= m_ui_width / 2, centre_y >= view_height / 2);
	}

	void minimap_dialog::on_window_drag_end()
	{
		reseat_in_corner(); // snap to the nearest of the four screen corners where the user dropped it
	}

} // namespace hb::client
