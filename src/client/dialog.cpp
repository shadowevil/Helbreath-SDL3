#include "dialog.h"

#include "asset_ids.h"
#include "sound_manager.h"
#include "content_box.h"
#include "font.h"
#include "graphics_settings.h"
#include "item_drop_target.h"
#include "lang.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/util/log.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	// The pivot/mapping helpers below are shared by BOTH dialog and dialog_manager (neither owns them alone),
	// so they stay free functions in one file-local namespace rather than a member of either class.
	namespace
	{

		// the modal dim, matching the overlay veil
		constexpr color modal_veil{0, 0, 0, 140};
		constexpr int content_side_pad = 4;    // left inset inside the border, before the content
		constexpr int content_right_pad = 3;   // right inset: small, so the scrollbar hugs the border
		constexpr int header_to_content_gap = 2;
		constexpr int content_bottom_gap = 4;  // content keeps clear of the bottom border
		constexpr int tab_overhang_tuck = 2;   // px the tab top tucks under the bottom edge; the rest hangs below
		                                       // (small, so the tab drops clear of the border instead of overlapping it)
		constexpr int tab_left_inset = 8;      // tabs hang from the LEFT (not centered), inset past the corner

		constexpr int ui_view_height = 480;      // the in-game UI view height (the dialog layout space)
		constexpr int min_restored_visible = 48; // keep at least this much of a restored window on-screen
		constexpr color world_block_veil{0, 0, 0, 120}; // dims the world behind a full-screen window (the big map)

		// The live UI scale applied to the in-game dialog windows (clamped defensively; load already clamps).
		// 1.0 = no scaling. Scales the dialog windows only, not the action bar / HUD / menus.
		float dialog_ui_scale(const screen_context& ctx)
		{
			return effective_ui_scale(ctx.graphics.ui_scale);
		}

		// The pivot a dialog window scales about: its panel centre. Shared by the render wrap and the inverse
		// hit-test so the forward scale and its inverse stay exactly consistent (integer pivot in both).
		void dialog_pivot(const rect& panel, int& pivot_x, int& pivot_y)
		{
			pivot_x = panel.x + panel.width / 2;
			pivot_y = panel.y + panel.height / 2;
		}

		// Maps a screen-space point (raw logical mouse coords) back into the window's UNSCALED local space - the
		// exact inverse of the renderer's scale-about-panel-centre - so hit-testing runs against native rects.
		void dialog_local_point(const rect& panel, float scale, int screen_x, int screen_y, int& local_x, int& local_y)
		{
			int pivot_x = 0;
			int pivot_y = 0;
			dialog_pivot(panel, pivot_x, pivot_y);
			const float px = static_cast<float>(pivot_x);
			const float py = static_cast<float>(pivot_y);
			local_x = static_cast<int>(std::lround(px + (static_cast<float>(screen_x) - px) / scale));
			local_y = static_cast<int>(std::lround(py + (static_cast<float>(screen_y) - py) / scale));
		}

		// The FORWARD of dialog_local_point: a rect in the window's unscaled local space -> the logical screen
		// rect it is drawn at. Same pivot helper, so the two can never drift apart - which matters because the
		// agent bridge's widget report is only ever checked against a screenshot, and a silently wrong mapping
		// at a non-default UI scale would read as "the button moved" rather than "the report is wrong".
		//
		// NOT INSIDE DEF_CLAUDE_TESTING, and it must not go back in. It was, and that broke the RELEASE build
		// outright (C3861 at the call in dialog_manager::keep_grip_reachable): the widget report is only one of
		// its two callers and the other is ordinary gameplay - keeping a window's drag grip above the action bar,
		// which every player relies on and no test does. The guard is the CALLER'S property, not this helper's.
		[[nodiscard]] rect dialog_screen_rect(const rect& panel, float scale, const rect& local)
		{
			int pivot_x = 0;
			int pivot_y = 0;
			dialog_pivot(panel, pivot_x, pivot_y);
			const float px = static_cast<float>(pivot_x);
			const float py = static_cast<float>(pivot_y);
			const float x0 = px + (static_cast<float>(local.x) - px) * scale;
			const float y0 = py + (static_cast<float>(local.y) - py) * scale;
			const float x1 = px + (static_cast<float>(local.x + local.width) - px) * scale;
			const float y1 = py + (static_cast<float>(local.y + local.height) - py) * scale;
			const int left = static_cast<int>(std::lround(x0));
			const int top = static_cast<int>(std::lround(y0));
			// snap by EDGE and take the size as the difference, exactly as the HUD's scale mapping does: two
			// rects sharing an authored edge keep sharing a screen edge, and a rect never rounds away to nothing
			return rect{left, top, std::max(1, static_cast<int>(std::lround(x1)) - left),
			            std::max(1, static_cast<int>(std::lround(y1)) - top)};
		}

		// Renders one dialog window inside the renderer's scale-about-pivot scope so the whole window (chrome,
		// content, dropdown popups, scroll clip) scales about its panel centre. The scope is applied at EVERY
		// scale - including 1.0 - because it also snaps sliced chrome to whole WINDOW pixels, which keeps the
		// tabs/borders/scrollbar seam-free at non-integer display scales (e.g. 2.5x at 1600x1200) where edges
		// would otherwise land on fractional window pixels. At scale 1.0 the scaling is identity; only the snap
		// applies (a no-op at integer display scales).
		void render_window_scaled(renderer& target, screen_context& ctx, dialog& window, float scale)
		{
			int pivot_x = 0;
			int pivot_y = 0;
			dialog_pivot(window.panel(), pivot_x, pivot_y);
			target.push_scale_about(scale, pivot_x, pivot_y);
			window.render(target, ctx);
			target.pop_scale();
			// NOTE: cursor-anchored overlays (item tooltips) are NOT drawn here - they draw in a dedicated pass
			// (render_tooltip_overlay) invoked AFTER the HUD/action bar, so a tooltip near the bottom sits above the
			// action bar instead of being painted over by it. That pass pushes the SAME scale about the cursor.
		}

		// Renders one window's cursor-anchored overlay (its tooltip) at the window's own UI scale, pivoted on the
		// CURSOR rather than the panel centre - so the overlay is the same size as the window it belongs to while
		// the point it hangs from stays exactly under the mouse. This is the same "an overlay must scale itself"
		// shape drag_broker::render_overlay uses for the floating drag icon, and for the same reason: the overlay
		// draws outside the window's own scope, so it does not inherit the transform.
		void render_overlay_scaled(renderer& target, screen_context& ctx, dialog& window, float scale)
		{
			target.push_scale_about(scale, ctx.mouse_x, ctx.mouse_y);
			window.render_cursor_overlay(target, ctx);
			target.pop_scale();
		}

	} // namespace

	// ---------------------------------------------------------------------- dialog

	dialog::dialog(dialog_id id, std::string title, dialog_tier tier)
		: m_id(id), m_title(std::move(title)), m_tier(tier)
	{
	}

	void dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
	{
		static_cast<void>(target);
		static_cast<void>(page);
		static_cast<void>(ctx);
	}

	int dialog::active_page() const
	{
		return m_tabs.empty() ? 0 : m_tabs.selected();
	}

	void dialog::select_tab(int index)
	{
		ensure_pages();
		m_tabs.set_selected(index);
	}

	void dialog::set_size(int width, int height)
	{
		m_panel.width = width;
		m_panel.height = height;
	}

	void dialog::set_position(int x, int y)
	{
		m_panel.x = x;
		m_panel.y = y;
	}

	void dialog::center_in(int view_width, int view_height)
	{
		m_panel.x = (view_width - m_panel.width) / 2;
		m_panel.y = (view_height - m_panel.height) / 2;
	}

	bool dialog::is_capturing() const
	{
		return m_dragging || (m_pages_built && (page_has_open_popup(active_page()) || page_is_capturing()));
	}

	bool dialog::hit(int x, int y) const
	{
		return m_panel.contains(x, y) || m_title_band.contains(x, y) || m_tab_band.contains(x, y);
	}

	void dialog::ensure_pages()
	{
		if (m_pages_built)
		{
			return;
		}
		const std::vector<std::string> labels = tab_labels();
		if (!labels.empty())
		{
			m_tabs.set_tabs(labels);
		}
		const std::size_t pages = labels.empty() ? 1 : labels.size();
		m_page_scroll.assign(pages, scroll_view{});
		m_pages_built = true;
	}

	void dialog::compute_layout(screen_context& ctx, rect& content_area, int& tabs_top)
	{
		if (!draws_content_box_chrome())
		{
			// a window that draws its OWN panel (no content-box frame): the content fills the whole panel, the
			// WHOLE panel is the draggable band (there is no header strip to grab), and there are no tabs.
			content_area = m_panel;
			m_title_band = m_panel;
			m_tab_band = rect{};
			tabs_top = m_panel.y + m_panel.height;
			return;
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const std::size_t header_cap = header_kind() == 1 ? ui_widgets::cb_header1_left : ui_widgets::cb_header2_left;
		const int header_h = kit.get_frame(header_cap).logical_height();
		const int top_h = kit.get_frame(ui_widgets::cb_thick_t).logical_height();
		const int side = kit.get_frame(ui_widgets::cb_thick_l).logical_width();
		const int bottom = kit.get_frame(ui_widgets::cb_thick_b).logical_height();
		const bool has_tabs = !m_tabs.empty();
		const int tab_h = has_tabs ? kit.get_frame(ui_widgets::tab_n_left).logical_height() : 0;

		// the content sits just inside the TOP BORDER. The header straddles ABOVE the panel, so it does not
		// push the content down - seating at top_h (not header_h) removes the large gap above the content.
		const int content_top = m_panel.y + top_h + header_to_content_gap;
		const int content_bottom = m_panel.y + m_panel.height - bottom - content_bottom_gap;
		const int left_x = m_panel.x + side + content_side_pad;
		const int right_x = m_panel.x + m_panel.width - side - content_right_pad;
		content_area = rect{left_x, content_top, std::max(0, right_x - left_x),
		                    std::max(0, content_bottom - content_top)};

		// the title plate hangs above the panel; that header band is part of the draggable title bar
		m_title_band = rect{m_panel.x, m_panel.y - header_h, m_panel.width, header_h + top_h};

		// the tabs hang BELOW the bottom border like ornaments: tuck their top a few px under the edge
		tabs_top = m_panel.y + m_panel.height - tab_overhang_tuck;
		m_tab_band = has_tabs ? rect{m_panel.x, tabs_top, m_panel.width, tab_h} : rect{};
	}

	void dialog::set_content_size(int content_w, int content_h, screen_context& ctx)
	{
		content_w = std::max(0, content_w);
		content_h = std::max(0, content_h);
		if (!draws_content_box_chrome())
		{
			set_size(content_w, content_h); // no chrome: the content fills the whole panel
			return;
		}
		// mirror compute_layout()'s overhead so the resulting content area matches the requested size
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const int top_h = kit.get_frame(ui_widgets::cb_thick_t).logical_height();
		const int side = kit.get_frame(ui_widgets::cb_thick_l).logical_width();
		const int bottom = kit.get_frame(ui_widgets::cb_thick_b).logical_height();
		set_size(content_w + 2 * side + content_side_pad + content_right_pad,
		         content_h + top_h + header_to_content_gap + bottom + content_bottom_gap);
	}

	int dialog::title_content_width(screen_context& ctx) const
	{
		if (m_title.empty() || header_kind() != 2 || !draws_content_box_chrome())
		{
			return 0; // no header-2 plate to carry a title, so the title asks nothing of the width
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const int panel = content_box_title_panel_width(kit, ctx.dialog_font_title, m_title);
		// undo set_content_size's own overhead, so the answer is directly comparable with the content widths a
		// window measures its body from (the same `side` slice that function reads)
		const int side = kit.get_frame(ui_widgets::cb_thick_l).logical_width();
		return std::max(0, panel - (2 * side + content_side_pad + content_right_pad));
	}

	void dialog::render_background(renderer& target, screen_context& ctx)
	{
		// the default panel: the content-box chrome (border + fill + header + title). A window with its own art
		// overrides this and draws nothing of the content box. The close button is deferred (drawn by render()
		// after the contents) so the scrollbar passes behind it.
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const int header = header_kind();
		content_box_style style{};
		style.thick_frame = true;
		style.header = header;
		style.show_label = header == 2; // only the bar header carries the 3-slice title plate
		// THE PLATE STRETCHES TO THE TITLE (content_box.h). A plate at a fixed share of the panel width clipped
		// every long title - the spell book studying at a teacher names that teacher - and clipped invisibly,
		// because the dark title ink vanishes into the header bar the moment it leaves the parchment.
		if (style.show_label)
		{
			style.label_min_width = content_box_title_plate_width(kit, ctx.dialog_font_title, m_title);
		}
		style.bottom_ornament = false;
		style.close_button = shows_close_button();
		style.close_disabled = !can_close();
		style.close_state = can_close() ? m_close_state : 0;
		style.defer_close_draw = true; // the close button is drawn later (after the contents) by render()
		draw_content_box(target, kit, m_panel, style);
		if (!m_title.empty())
		{
			// the decorative title face, rebaked at the dialog scale so it stays crisp as dialogs scale
			font& title_font = ctx.dialog_font_title;
			if (header == 1)
			{
				// The ornate header takes the size cache and a logical HEIGHT instead of a face: a title too
				// wide for the parchment band is shrunk to fit, and only the helper knows that ratio, so only
				// it can ask for an atlas baked at the density the shrunk draw lands at. It resolves the bold
				// face itself, so the height is all it needs (content_box.h).
				draw_content_box_header1_title(target, kit, m_panel, ctx.fonts, title_font.get_pixel_height(),
				                               m_title);
			}
			else
			{
				draw_content_box_title(target, kit, m_panel, title_font, m_title);
			}
		}
	}

	dialog::page_bands dialog::layout_active_page(screen_context& ctx)
	{
		page_bands bands;
		compute_layout(ctx, bands.content_area, bands.tabs_top);

		const int page = active_page();
		const int header_h = page_header_height(page);
		const int footer_h = page_footer_height(page);
		const rect& content_area = bands.content_area;
		bands.header_area = rect{content_area.x, content_area.y, content_area.width, header_h};
		bands.footer_area = rect{content_area.x, content_area.y + content_area.height - footer_h,
		                         content_area.width, footer_h};
		bands.scroll_viewport = rect{content_area.x, content_area.y + header_h, content_area.width,
		                             content_area.height - header_h - footer_h};

		scroll_view& sv = m_page_scroll[static_cast<std::size_t>(page)];
		sv.set_viewport(bands.scroll_viewport);
		sv.set_content_height(page_content_height(page));
		const int top_y = sv.content_rect().y - sv.scroll_offset();
		layout_page(page, sv.content_rect(), top_y, ctx);
		bands.scroll = &sv;
		return bands;
	}

	void dialog::render(renderer& target, screen_context& ctx)
	{
		ensure_pages();
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];

		const page_bands bands = layout_active_page(ctx);

		render_background(target, ctx); // phase 1: the panel (default content-box chrome, or the window's own art)

		const int page = active_page();
		const int header_h = page_header_height(page);
		const int footer_h = page_footer_height(page);
		const rect header_area = bands.header_area;
		const rect footer_area = bands.footer_area;
		const int tabs_top = bands.tabs_top;
		scroll_view& sv = *bands.scroll;

		sv.begin(target);
		render_contents(target, page, sv.content_rect(), ctx); // phase 2: the body
		sv.end(target, kit);

		if (header_h > 0)
		{
			render_page_header(target, page, header_area, ctx);
		}
		if (footer_h > 0)
		{
			render_page_footer(target, page, footer_area, ctx);
		}

		if (!m_tabs.empty())
		{
			m_tabs.layout(m_panel.x + tab_left_inset, tabs_top, ctx.dialog_font_label, kit); // tabs hang from the left
			m_tabs.render(target, kit, ctx.dialog_font_label);
		}

		// the content-box close button draws after the scroll view + tabs so the scrollbar (and content) pass
		// BEHIND it, but before the dropdown overlay so an open popup still sits on top. Skipped for a window that
		// draws its own background (no content-box X).
		if (draws_content_box_chrome() && shows_close_button())
		{
			content_box_style close_style{};
			close_style.thick_frame = true;
			close_style.header = header_kind();
			close_style.show_label = header_kind() == 2;
			close_style.close_button = true;
			close_style.close_disabled = !can_close();
			close_style.close_state = can_close() ? m_close_state : 0;
			draw_content_box_close_button(target, kit, m_panel, close_style);
		}

		// an open dropdown's popup list draws LAST so it is the topmost element of this dialog - over the footer
		// and the bottom tabs (which it overlaps when the list drops down past the panel).
		render_page_overlay(target, page, ctx);
	}

	bool dialog::handle_event(const event& incoming_raw, screen_context& ctx)
	{
		ensure_pages();
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];

		if (m_dragging)
		{
			// drag motion uses RAW screen coords: the window renders scaled about its centre, so shifting the
			// panel by N logical px moves the rendered window N px on screen - tracking the cursor 1:1.
			if (incoming_raw.type == event_type::mouse_move)
			{
				set_position(incoming_raw.x - m_drag_dx, incoming_raw.y - m_drag_dy);
				return true;
			}
			if (incoming_raw.type == event_type::mouse_button_up)
			{
				m_dragging = false;
				on_window_drag_end(); // e.g. the minimap snaps to the nearest corner
				return true;
			}
			return true; // swallow everything else mid-drag
		}

		// the window may be rendered at the user's UI scale (about its panel centre); map the cursor back into
		// the dialog's native, unscaled space so every hit-test below runs against the real (1.0) layout rects.
		// A full-screen window opts out of the UI scale, so its events map at 1.0 (no remap).
		event incoming = incoming_raw;
		if (const float scale = scales_with_ui_scale() ? dialog_ui_scale(ctx) : 1.0f;
		    scale != 1.0f && is_mouse_event(incoming_raw))
		{
			dialog_local_point(m_panel, scale, incoming_raw.x, incoming_raw.y, incoming.x, incoming.y);
		}

		const int page = active_page();
		const page_bands bands = layout_active_page(ctx);
		const rect content_area = bands.content_area;
		const rect header_area = bands.header_area;
		const rect footer_area = bands.footer_area;
		const rect scroll_viewport = bands.scroll_viewport;
		const int header_h = page_header_height(page);
		const int footer_h = page_footer_height(page);
		const int tabs_top = bands.tabs_top;
		scroll_view& sv = *bands.scroll;
		if (!m_tabs.empty())
		{
			m_tabs.layout(m_panel.x + tab_left_inset, tabs_top, ctx.dialog_font_label, kit);
		}

		// an open popup (a dropdown list escaping the scroll viewport / dropping out of the header band) gets first
		// refusal: the header's controls first (a filter dropdown), then the body's.
		if (page_has_open_popup(page))
		{
			if (header_h > 0 && handle_page_header_event(incoming, page, header_area, ctx))
			{
				return true;
			}
			if (handle_page_event(incoming, page, ctx))
			{
				return true;
			}
		}

		// The page's controls live in the SCROLLED content and are drawn clipped to `scroll_viewport` (the render
		// pass does push_clip on exactly this rect via scroll_view::begin). A control scrolled out of view is only
		// hidden VISUALLY - its hit rect still sits at its scrolled position, which lands over the border strips or
		// whitespace the user grabs to drag the window. Gate every control-committing PRESS on that same clip rect
		// so a press over a hidden (clipped-away) control never fires it: the press then falls through to the
		// window-drag handler as intended, and a partially visible control still works over its visible span (the
		// clip edge is the rule). Only presses commit a control action (see ui_controls.cpp); mouse_move/button_up
		// stay ungated so a control captured by a press INSIDE the viewport (slider / scrollbar drag) still gets its
		// tracking + release when the cursor wanders past the edge, and open-popup / footer routing is unaffected.
		const auto press_reaches_page = [&](const event& press) -> bool
		{
			return scroll_viewport.contains(press.x, press.y) && handle_page_event(press, page, ctx);
		};

		switch (incoming.type)
		{
		case event_type::mouse_wheel:
			// The page scroll gets first crack, and it is REGION-AWARE for free: scroll_view takes the wheel
			// only when it overflows AND the cursor is over its viewport, which excludes the fixed header and
			// footer bands. Everything else falls through to the page handler - a window with its OWN nested
			// scroll region, a fixed band whose wheel means something else (the spell book's circle strip),
			// or a list short enough that scrolling it would be a dead gesture.
			if (sv.handle_event(incoming))
			{
				return true;
			}
			return handle_page_event(incoming, page, ctx);
		case event_type::mouse_move:
			if (can_close())
			{
				m_close_state = content_box_close_rect(kit, m_panel).contains(incoming.x, incoming.y) ? 1 : 0;
			}
			m_tabs.handle_event(incoming);
			// the header + footer bands are opaque: don't hover the scrolled controls hidden behind them
			if (!(footer_h > 0 && footer_area.contains(incoming.x, incoming.y)) &&
			    !(header_h > 0 && header_area.contains(incoming.x, incoming.y)))
			{
				sv.handle_event(incoming);
				handle_page_event(incoming, page, ctx);
			}
			else
			{
				// the cursor sits over an opaque band, so the body handler was skipped and its hover state would
				// otherwise go stale (a tooltip stuck under the band). Drop it centrally - the band handlers below
				// re-establish any hover they own (e.g. the shop's buy-back slot).
				clear_hover();
			}
			if (header_h > 0)
			{
				handle_page_header_event(incoming, page, header_area, ctx);
			}
			if (footer_h > 0)
			{
				handle_page_footer_event(incoming, page, footer_area, ctx);
			}
			return false; // never block other dialogs' hover updates
		case event_type::mouse_button_down:
		{
			if (incoming.button == mouse_button::right)
			{
				// the title band hangs ABOVE the panel (compute_layout) and is what a player reads as the title
				// bar - a chrome window's own panel only overlaps its bottom sliver, so testing m_panel alone
				// silently dropped a right-press on the rest of the strip. Treat the band as part of the window
				// here, the same as the drag-start test already does (m_title_band.contains(...) ||
				// m_panel.contains(...) below).
				const bool over_title_band = m_title_band.contains(incoming.x, incoming.y);
				if (!over_title_band && !m_panel.contains(incoming.x, incoming.y))
				{
					return false; // outside the panel AND the title band: not ours, fall through to the world
				}
				// the page gets first refusal (the inventory closes + cancels its drag here) - but only over the
				// VISIBLE scrolled content, so a right-press on the border/whitespace over a scrolled-out control
				// closes the window (its intended behaviour) instead of reaching that hidden control; otherwise a
				// right-press on any dismissable window's whitespace closes it, the same as its close button. The
				// title band never asks the page at all - nothing scrolled lives above the panel - so a
				// right-press anywhere on the band is whitespace by definition and goes straight to the close
				// check below, same as whitespace inside the panel.
				if (!over_title_band && press_reaches_page(incoming))
				{
					return true;
				}
				if (dismissable())
				{
					request_close();
				}
				return true; // consume the right-press inside the panel or the title band either way
			}
			if (incoming.button == mouse_button::middle)
			{
				// the middle button goes straight to the page (the Level-Up steppers use a middle-hold auto-repeat);
				// only over the VISIBLE scrolled content (never a control hidden past the scroll clip), and only when
				// the page actually consumes it.
				return press_reaches_page(incoming);
			}
			if (incoming.button != mouse_button::left)
			{
				return false;
			}
			if (can_close() && content_box_close_rect(kit, m_panel).contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				request_close();
				return true;
			}
			if (m_tabs.handle_event(incoming)) // the tabs hang below the panel
			{
				return true;
			}
			if (header_h > 0 && header_area.contains(incoming.x, incoming.y))
			{
				handle_page_header_event(incoming, page, header_area, ctx);
				return true; // the header band is opaque, like the footer
			}
			if (footer_h > 0 && footer_area.contains(incoming.x, incoming.y))
			{
				handle_page_footer_event(incoming, page, footer_area, ctx);
				return true; // the footer band is opaque: it blocks clicks from the scrolled controls behind it
			}
			// the scrollbar first (its rail/thumb rects self-check), then the page controls - the latter gated to
			// the visible scroll viewport so a press over a control scrolled OUT of view (now hidden under the
			// border or the panel whitespace) never fires it; that press falls through to the window-drag handler
			// below, so grabbing the border to move the window can no longer trip an invisible control.
			if (sv.handle_event(incoming) || press_reaches_page(incoming))
			{
				return true;
			}
			if (m_title_band.contains(incoming.x, incoming.y) || m_panel.contains(incoming.x, incoming.y))
			{
				// the whole window is a drag handle: a left-press on the title bar OR any panel-body whitespace
				// (controls + content already took their presses above; only whitespace reaches here) drags it.
				m_dragging = true;
				// capture the grab offset in RAW screen space so the drag tracks the cursor 1:1 (see the
				// mid-drag block); the hit-test just above is in mapped space, this offset is raw.
				m_drag_dx = incoming_raw.x - m_panel.x;
				m_drag_dy = incoming_raw.y - m_panel.y;
				return true;
			}
			return false;
		}
		case event_type::mouse_button_up:
			if (header_h > 0 && header_area.contains(incoming.x, incoming.y))
			{
				handle_page_header_event(incoming, page, header_area, ctx);
				return true;
			}
			if (footer_h > 0 && footer_area.contains(incoming.x, incoming.y))
			{
				// The band's OWN controls get the release first, exactly as the header branch above does -
				// then it is blocked. Swallowing it outright (which this did) is not the same rule: it kept
				// the release off the controls hidden BEHIND the band, but it also kept it off the band's own,
				// so a footer control that commits on release could never commit at all. Nothing noticed
				// because every footer control so far commits on the PRESS; the spell book's circle strip is
				// the first that does not.
				handle_page_footer_event(incoming, page, footer_area, ctx);
				return true; // the band is opaque: the release never reaches what is behind it
			}
			if (sv.handle_event(incoming) || handle_page_event(incoming, page, ctx))
			{
				return true;
			}
			return false;
		case event_type::key_down:
		case event_type::text_input:
			if (header_h > 0 && handle_page_header_event(incoming, page, header_area, ctx))
			{
				return true;
			}
			return handle_page_event(incoming, page, ctx);
		default:
			return false;
		}
	}

	void dialog::update(double step_seconds)
	{
		for (scroll_view& page_scroll : m_page_scroll)
		{
			page_scroll.update(step_seconds);
		}
	}

	void dialog::spawn(std::unique_ptr<dialog> child)
	{
		m_pending_children.push_back(std::move(child));
	}

	std::vector<std::unique_ptr<dialog>> dialog::take_pending_children()
	{
		return std::move(m_pending_children);
	}

	void dialog::begin_item_drag(const drag_payload& payload, int grab_offset_x, int grab_offset_y)
	{
		if (m_broker != nullptr)
		{
			m_broker->begin_drag(payload, grab_offset_x, grab_offset_y);
		}
	}

	drag_broker::drop_result dialog::end_item_drag(screen_context& ctx)
	{
		if (m_broker == nullptr)
		{
			return drag_broker::drop_result::rejected;
		}
		return m_broker->end_drag(ctx);
	}

	void dialog::cancel_item_drag()
	{
		if (m_broker != nullptr)
		{
			m_broker->cancel(); // clears the broker (no drop) + calls this dialog's cancel_drag()
		}
	}

	bool dialog::item_drag_active() const
	{
		return m_broker != nullptr && m_broker->active();
	}

	void dialog::cursor_local_point(screen_context& ctx, int& local_x, int& local_y) const
	{
		local_x = ctx.mouse_x;
		local_y = ctx.mouse_y;
		if (const float scale = scales_with_ui_scale() ? dialog_ui_scale(ctx) : 1.0f; scale != 1.0f)
		{
			dialog_local_point(m_panel, scale, ctx.mouse_x, ctx.mouse_y, local_x, local_y);
		}
	}

	bool dialog::cursor_over_panel(screen_context& ctx) const
	{
		int hx = 0;
		int hy = 0;
		cursor_local_point(ctx, hx, hy);
		return m_panel.contains(hx, hy);
	}

#ifdef DEF_CLAUDE_TESTING
	rect dialog::agent_footer_rect(screen_context& ctx)
	{
		rect content_area{};
		int tabs_top = 0;
		compute_layout(ctx, content_area, tabs_top);
		const int footer_h = page_footer_height(active_page());
		return rect{content_area.x, content_area.y + content_area.height - footer_h, content_area.width,
		            footer_h};
	}

	rect dialog::agent_header_rect(screen_context& ctx)
	{
		rect content_area{};
		int tabs_top = 0;
		compute_layout(ctx, content_area, tabs_top);
		return rect{content_area.x, content_area.y, content_area.width, page_header_height(active_page())};
	}

	std::vector<agent_widget> dialog::agent_widgets(screen_context& ctx)
	{
		ensure_pages();
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		rect content_area{};
		int tabs_top = 0;
		// Re-run the same layout render does, in the same order: the chrome bands from the panel's current
		// position, then the page's own controls. A window is normally reported AFTER its frame has drawn, so
		// this changes nothing - but a window opened this frame has never laid its page out, and reporting a
		// row of zero rects for it would read as "the controls are gone".
		compute_layout(ctx, content_area, tabs_top);
		const int page = active_page();
		const int header_h = page_header_height(page);
		const int footer_h = page_footer_height(page);
		scroll_view& sv = m_page_scroll[static_cast<std::size_t>(page)];
		sv.set_viewport(rect{content_area.x, content_area.y + header_h, content_area.width,
		                     content_area.height - header_h - footer_h});
		sv.set_content_height(page_content_height(page));
		layout_page(page, sv.content_rect(), sv.content_rect().y - sv.scroll_offset(), ctx);

		std::vector<agent_widget> out;
		const std::string prefix = std::string(dialog_id_name(m_id)) + ".";

		// The title bar IS the drag handle (a left press on it, or on any panel whitespace, moves the
		// window), so it is reported as a `grip` - dragging a window is otherwise a gesture with nothing to
		// aim at but a remembered pixel.
		if (m_title_band.width > 0 && m_title_band.height > 0)
		{
			add_widget(out, prefix + "title", widget_kind::grip, m_title, m_title_band);
		}

		// The close button is reported even when it cannot act: a dead X socket and a missing one are
		// different findings (see agent_widget::enabled), and this window class has both shapes.
		if (draws_content_box_chrome() && shows_close_button())
		{
			add_widget(out, prefix + "close", widget_kind::close, {}, content_box_close_rect(kit, m_panel),
			           can_close());
		}

		if (!m_tabs.empty())
		{
			// the strip is laid out during render; do it here too so a window asked about before its first
			// draw still reports real rects rather than a row of empties
			m_tabs.layout(m_panel.x + tab_left_inset, tabs_top, ctx.dialog_font_label, kit);
			for (std::size_t i = 0; i < m_tabs.count(); ++i)
			{
				add_widget_value(out, prefix + "tab" + std::to_string(i), widget_kind::tab, m_tabs.label_at(i),
				                 m_tabs.rect_at(i),
				                 std::string(m_tabs.selected() == static_cast<int>(i) ? "on" : "off"));
			}
		}

		// the derived window's own controls, in ITS local space...
		const std::size_t page_first = out.size();
		agent_page_widgets(out, ctx);
		for (std::size_t i = page_first; i < out.size(); ++i)
		{
			out[i].id.insert(0, prefix);
		}

		// ...then EVERY rect - chrome included - through the forward scale, once, here.
		const float scale = scales_with_ui_scale() ? dialog_ui_scale(ctx) : 1.0f;
		for (agent_widget& widget : out)
		{
			widget.bounds = dialog_screen_rect(m_panel, scale, widget.bounds);
		}
		set_widget_owner(out, 0, "dialog:" + std::string(dialog_id_name(m_id)));
		return out;
	}
#endif

	// ------------------------------------------------------------- policy classes

	notification_dialog::notification_dialog(dialog_id id, std::string title)
		: dialog(id, std::move(title), dialog_tier::modal)
	{
	}

	conditional_close_dialog::conditional_close_dialog(dialog_id id, std::string title, dialog_tier tier,
	                                                   std::function<bool()> can_close_when)
		: dialog(id, std::move(title), tier), m_can_close_when(std::move(can_close_when))
	{
	}

	bool conditional_close_dialog::can_close() const
	{
		return m_can_close_when ? m_can_close_when() : true;
	}

	// ------------------------------------------------------------- dialog_manager

	dialog_manager::dialog_manager() : m_broker(*this) {}

	void dialog_manager::register_dialog(dialog_id id, dialog_factory factory)
	{
		if (m_factories.contains(id))
		{
			log::debug("dialog '{}' factory re-registered", dialog_id_name(id));
		}
		m_factories.insert_or_assign(id, std::move(factory));
	}

	bool dialog_manager::is_registered(dialog_id id) const
	{
		return m_factories.contains(id);
	}

	void dialog_manager::open(dialog_id id)
	{
		const auto it = m_factories.find(id);
		if (it == m_factories.end())
		{
			log::warning("ignoring open of unregistered dialog '{}'", dialog_id_name(id));
			return; // recoverable no-op: a not-yet-registered window never crashes
		}
		std::unique_ptr<dialog> window = it->second();
		if (window == nullptr)
		{
			log::warning("factory for dialog '{}' produced null", dialog_id_name(id));
			return;
		}
		install(std::move(window));
	}

	void dialog_manager::toggle(dialog_id id)
	{
		if (is_open(id))
		{
			close_by_id(id);
			return;
		}
		open(id);
	}

	void dialog_manager::install(std::unique_ptr<dialog> window)
	{
		close_by_id(window->id());    // re-opening brings a fresh instance to the front (captures the old position)
		window->m_broker = &m_broker; // wire the source-side drag helpers (begin/end_item_drag)
#ifdef DEF_CLAUDE_TESTING
		// install() is the single funnel for every window that opens - registry-opened by id and
		// spawned in code alike - so one event here covers both
		journal_record(journal_channel::ui_window, "window_opened", [&](journal_fields& fields)
		{
			fields.add("window", dialog_id_name(window->id()));
		});
#endif
		if (m_ctx != nullptr)
		{
			prime(*window, *m_ctx); // size + place BEFORE the first render; if m_ctx is not set yet (a dialog
			                        // opened in a screen's ctor), the first render pass primes it instead.
		}
		m_dialogs.push_back(std::move(window));
	}

	void dialog_manager::prime(dialog& window, screen_context& ctx)
	{
		if (window.m_opened)
		{
			return; // on_open + the position restore run exactly once, before the dialog's first draw
		}
		window.m_opened = true;
		window.on_open(ctx); // the dialog sizes + places itself (its default position)
		// restore where the user last left this window; first-ever open keeps on_open's default. Clamp so a
		// position saved at a wider resolution cannot park the window fully off-screen.
		if (const auto it = m_last_placement.find(window.id()); it != m_last_placement.end() && it->second.valid)
		{
			const int max_x = std::max(0, ctx.target.ui_width() - min_restored_visible);
			const int max_y = std::max(0, ui_view_height - min_restored_visible);
			window.set_position(std::clamp(it->second.x, 0, max_x), std::clamp(it->second.y, 0, max_y));
		}
	}

	bool dialog_manager::point_over_any_open_window(screen_context& ctx) const
	{
		// mirror deliver_drop's per-window cursor mapping, but only hit-test the panel (any window, drop target
		// or not). Front-to-back order does not matter here - we only need to know if SOME window is hit.
		const float ui_scale = dialog_ui_scale(ctx);
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			dialog* window = m_dialogs[k].get();
			int hx = ctx.mouse_x;
			int hy = ctx.mouse_y;
			if (const float scale = window->scales_with_ui_scale() ? ui_scale : 1.0f; scale != 1.0f)
			{
				dialog_local_point(window->panel(), scale, ctx.mouse_x, ctx.mouse_y, hx, hy);
			}
			if (window->hit(hx, hy))
			{
				return true;
			}
		}
		return false;
	}

	bool dialog_manager::deliver_drop(const drag_payload& payload, screen_context& ctx)
	{
		// front-to-back: the FRONT-MOST window the cursor is over OWNS the drop - it occludes everything behind
		// it, so a drop released over it must NEVER fall through to a window it is covering. If that window is a
		// drop target that accepts the payload, it consumes it; otherwise the drop is rejected right here (it does
		// not leak to a window behind, e.g. an inventory refusing a same-bag move must not equip via the character
		// sheet underneath). The cursor (raw UI space) is mapped into each window's own space first.
		const bool modal = has_modal();
		const float ui_scale = dialog_ui_scale(ctx);
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			dialog* window = m_dialogs[k].get();
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue; // a modal is up: only modal-tier windows can take a drop
			}
			int hx = ctx.mouse_x;
			int hy = ctx.mouse_y;
			if (const float scale = window->scales_with_ui_scale() ? ui_scale : 1.0f; scale != 1.0f)
			{
				dialog_local_point(window->panel(), scale, ctx.mouse_x, ctx.mouse_y, hx, hy);
			}
			if (!window->hit(hx, hy))
			{
				continue; // the cursor is not over this window; try the one behind it
			}
			// the cursor is over THIS window - it owns the drop
			item_drop_target* target = window->as_drop_target();
			if (target != nullptr && target->can_accept_drop(payload, hx, hy))
			{
				return target->accept_drop(payload, hx, hy, ctx);
			}
			return false; // hit a window that will not take it: reject here, do not fall through behind it
		}
		return false;
	}

	void dialog_manager::close_by_id(dialog_id id)
	{
		// remember the dragged position so the next open returns the window to the same spot
		if (const dialog* window = find(id); window != nullptr)
		{
			m_last_placement[id] = {window->panel().x, window->panel().y, true};
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::ui_window, "window_closed", [&](journal_fields& fields)
			{
				fields.add("window", dialog_id_name(id)).add("via", "close");
			});
#endif
		}
		std::erase_if(m_dialogs, [id](const std::unique_ptr<dialog>& window) { return window->id() == id; });
	}

	dialog* dialog_manager::find(dialog_id id)
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->id() == id)
			{
				return window.get();
			}
		}
		return nullptr;
	}

	bool dialog_manager::has_modal() const
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->tier() == dialog_tier::modal)
			{
				return true;
			}
		}
		return false;
	}

	void dialog_manager::keep_grip_reachable(dialog& window, screen_context& ctx) const
	{
		if (m_drag_floor == no_drag_floor || window.is_capturing())
		{
			return; // no floor installed, or the window is mid-drag: never fight the cursor
		}
		const rect& band = window.title_band();
		if (band.width <= 0 || band.height <= 0)
		{
			return; // not laid out yet (the band is computed on the first render pass)
		}
		if (band.y >= window.panel().y)
		{
			// a window that draws its OWN art has no header strip - compute_layout makes the WHOLE panel the
			// grip - so any part of it still peeking above the bar is grabbable and it can never be stranded.
			// Skipping it also leaves the minimap's corner snap alone, which would otherwise be fought here.
			return;
		}
		// the band as it is DRAWN, not as it is authored: a window at a UI scale other than 1.0 renders scaled
		// about its own centre, so the authored band and the on-screen one are different rows of pixels, and
		// clamping the authored one would let the drawn grip sit under the bar at every other scale.
		const float scale = window.scales_with_ui_scale() ? dialog_ui_scale(ctx) : 1.0f;
		const rect drawn = dialog_screen_rect(window.panel(), scale, band);
		const int overshoot = drawn.y + drawn.height - m_drag_floor;
		if (overshoot > 0)
		{
			window.set_position(window.panel().x, window.panel().y - overshoot);
		}
	}

	bool dialog_manager::any_capturing() const
	{
		// the const twin of topmost_capturing(): the CALLER outside the manager only needs to know THAT a
		// window owns the mouse, never which one, so it does not hand out a mutable dialog to find out.
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->is_capturing())
			{
				return true;
			}
		}
		return false;
	}

	bool dialog_manager::blocks_world_input() const
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->blocks_world_input())
			{
				return true;
			}
		}
		return false;
	}

	void dialog_manager::raise(std::size_t index)
	{
		std::unique_ptr<dialog> window = std::move(m_dialogs[index]);
		m_dialogs.erase(m_dialogs.begin() + static_cast<std::ptrdiff_t>(index));
		m_dialogs.push_back(std::move(window));
	}

	void dialog_manager::reap()
	{
		// capture the dragged position of anything about to close (X / Escape / right-click), so it reopens there
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->wants_close())
			{
				m_last_placement[window->id()] = {window->panel().x, window->panel().y, true};
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::ui_window, "window_closed", [&](journal_fields& fields)
				{
					fields.add("window", dialog_id_name(window->id())).add("via", "dismissed");
				});
#endif
			}
		}
		std::erase_if(m_dialogs, [](const std::unique_ptr<dialog>& window) { return window->wants_close(); });
	}

	dialog* dialog_manager::topmost_capturing()
	{
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			if (m_dialogs[k]->is_capturing())
			{
				return m_dialogs[k].get();
			}
		}
		return nullptr;
	}

	bool dialog_manager::handle_event(const event& incoming, screen_context& ctx)
	{
		m_ctx = &ctx; // keep the live context current so install() can pre-place a freshly-opened dialog
		reap();
		if (m_dialogs.empty())
		{
			return false;
		}
		const bool modal = has_modal();

		// a dragging / popup-open dialog gets mouse events first, wherever the cursor is
		if (dialog* cap = topmost_capturing(); cap != nullptr && is_mouse_event(incoming))
		{
			if (cap->handle_event(incoming, ctx))
			{
				if (incoming.type == event_type::mouse_button_down)
				{
					for (std::size_t k = 0; k < m_dialogs.size(); ++k)
					{
						if (m_dialogs[k].get() == cap)
						{
							raise(k);
							break;
						}
					}
				}
				return true;
			}
		}

		switch (incoming.type)
		{
		case event_type::mouse_wheel:
			for (std::size_t k = m_dialogs.size(); k-- > 0;)
			{
				dialog* window = m_dialogs[k].get();
				if (modal && window->tier() != dialog_tier::modal)
				{
					continue;
				}
				int hx = ctx.mouse_x;
				int hy = ctx.mouse_y;
				if (const float scale = window->scales_with_ui_scale() ? dialog_ui_scale(ctx) : 1.0f; scale != 1.0f)
				{
					dialog_local_point(window->panel(), scale, ctx.mouse_x, ctx.mouse_y, hx, hy);
				}
				if (window->hit(hx, hy))
				{
					return window->handle_event(incoming, ctx);
				}
			}
			return modal;
		case event_type::mouse_move:
		{
			bool over = false;
			bool occluded = false; // once a window UNDER the cursor claims the hover, windows behind it get none
			const float ui_scale = dialog_ui_scale(ctx);
			for (std::size_t k = m_dialogs.size(); k-- > 0;) // front-to-back
			{
				dialog* window = m_dialogs[k].get();
				if (modal && window->tier() != dialog_tier::modal)
				{
					continue;
				}
				int hx = incoming.x;
				int hy = incoming.y;
				if (const float scale = window->scales_with_ui_scale() ? ui_scale : 1.0f; scale != 1.0f)
				{
					dialog_local_point(window->panel(), scale, incoming.x, incoming.y, hx, hy);
				}
				// a window in front is already under the cursor: this one is occluded, so it must not light up an
				// item hover behind the front window (the hover-through-layers bug). Drop any stale hover instead.
				if (occluded)
				{
					window->clear_hover();
					continue;
				}
				window->handle_event(incoming, ctx); // RAW; the dialog maps internally + keeps raw for drag
				if (window->hit(hx, hy))
				{
					over = true;
					occluded = true; // windows behind this one are covered at the cursor
				}
			}
			return modal || over;
		}
		case event_type::key_down:
			if (incoming.key == key_code::escape)
			{
				// Escape cancels an in-progress item drag first; otherwise it closes the top-most dialog (the same
				// as its close button / a right-click), one window per press; if none is open it falls through
				// (returns false) so the screen can act on Escape (leave the world).
				if (m_broker.active())
				{
					m_broker.cancel();
					return true;
				}
				for (std::size_t k = m_dialogs.size(); k-- > 0;)
				{
					dialog* window = m_dialogs[k].get();
					if (modal && window->tier() != dialog_tier::modal)
					{
						continue;
					}
					if (window->tier() == dialog_tier::modal)
					{
						window->handle_event(incoming, ctx); // a modal owns Escape (it may revert); never leak it
						return true;
					}
					if (!window->dismissable())
					{
						continue; // skip a persistent HUD widget (the minimap) so Escape can still leave the world
					}
					window->request_close(); // close the top-most dismissable dialog
					return true;
				}
				return modal;
			}
			for (std::size_t k = m_dialogs.size(); k-- > 0;)
			{
				dialog* window = m_dialogs[k].get();
				if (modal && window->tier() != dialog_tier::modal)
				{
					continue;
				}
				return window->handle_event(incoming, ctx) || modal;
			}
			return modal;
		case event_type::text_input:
			// typed characters go to the top-most eligible window (a modal owns them) - for a dialog with a text
			// field (the drop-quantity box). A window with no field returns false; a modal still swallows it.
			for (std::size_t k = m_dialogs.size(); k-- > 0;)
			{
				dialog* window = m_dialogs[k].get();
				if (modal && window->tier() != dialog_tier::modal)
				{
					continue;
				}
				return window->handle_event(incoming, ctx) || modal;
			}
			return modal;
		case event_type::mouse_button_down:
		case event_type::mouse_button_up:
		{
			const std::size_t size_before = m_dialogs.size();
			dialog* top_before = m_dialogs.back().get();
			for (std::size_t k = m_dialogs.size(); k-- > 0;)
			{
				dialog* window = m_dialogs[k].get();
				if (modal && window->tier() != dialog_tier::modal)
				{
					continue;
				}
				if (window->handle_event(incoming, ctx))
				{
					// raise the clicked window to the front - UNLESS its handler changed the stack (opened / re-opened
					// another dialog, which fronts itself): raising then would bury the new window under this one.
					// Guard on BOTH the size AND the front-most being unchanged so a same-size re-open is caught too
					// (and k stays a valid index). This lets a freshly-opened window keep focus (Level Up -> allocate).
					if (incoming.type == event_type::mouse_button_down && m_dialogs.size() == size_before &&
					    m_dialogs.back().get() == top_before)
					{
						raise(k);
					}
					return true;
				}
			}
			return modal; // a modal swallows clicks even outside its panel
		}
		default:
			return false;
		}
	}

	void dialog_manager::update(double step_seconds, screen_context& ctx)
	{
		m_ctx = &ctx; // so a dialog opened during update (e.g. the minimap reconcile, a spawned child) pre-places
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			window->update(step_seconds);
			keep_grip_reachable(*window, ctx); // no window may settle with its grip under the action bar
		}
		// open any child dialogs a dialog requested this frame (e.g. a confirm-revert modal). Collect first so
		// opening does not invalidate the iteration.
		std::vector<std::unique_ptr<dialog>> spawned;
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			for (std::unique_ptr<dialog>& child : window->take_pending_children())
			{
				spawned.push_back(std::move(child));
			}
		}
		for (std::unique_ptr<dialog>& child : spawned)
		{
			install(std::move(child)); // spawned children are pre-built, deliberate in-code dialogs (not id-opened)
		}
		reap();
		// a modal that appeared this frame (e.g. the Settings confirm-revert) strands a live drag - the manager
		// now routes only to the modal, so the source never gets its release. Cancel cleanly: the broker resets
		// the source's drag state. (Done here, where the modal actually appears, not only on the next event.)
		if (has_modal() && m_broker.active())
		{
			m_broker.cancel();
		}
	}

	void dialog_manager::render_under_hud(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		const float scale = dialog_ui_scale(ctx);
		if (blocks_world_input())
		{
			target.fill_output(world_block_veil); // dim the world behind a full-screen window; the HUD draws over this
		}
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			prime(*window, ctx); // place a dialog opened before any pass set m_ctx, before its first draw
			if (window->tier() == dialog_tier::normal)
			{
				render_window_scaled(target, ctx, *window, window->scales_with_ui_scale() ? scale : 1.0f);
			}
		}
	}

	void dialog_manager::render_tooltip_overlay(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		// cursor-anchored overlays (item tooltips, the held-drag tooltip) draw LAST, so they sit at the mouse ABOVE
		// the HUD/action bar. Only the window under the cursor (or dragging) draws anything; the rest are no-ops.
		// The occlusion fix in handle_event guarantees at most one window has a live hover, so exactly one tooltip
		// shows. When a modal is up, only the modal's tooltip draws (a normal window behind the veil must not paint
		// its stale hover over the modal).
		//
		// Each overlay is wrapped in ITS OWN window's UI scale (about the cursor). Drawing them raw made every
		// tooltip render at 1 / ui_scale_reference = 1.33x its window - the "tooltips are 25% too big" fault - and
		// left the item tooltip's post-scaled text on an atlas baked at a density it was never drawn at.
		const bool modal = has_modal();
		const float scale = dialog_ui_scale(ctx);
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue;
			}
			prime(*window, ctx);
			render_overlay_scaled(target, ctx, *window, window->scales_with_ui_scale() ? scale : 1.0f);
		}
	}

	void dialog_manager::render_over_hud(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		if (!has_modal())
		{
			return;
		}
		target.fill_output(modal_veil); // dims the ENTIRE window - the full output, so widescreen's world-fill sides dim too (not just the 4:3 view)
		const float scale = dialog_ui_scale(ctx);
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			prime(*window, ctx); // place a modal (e.g. the entering popup) shown via this pass alone, before drawing
			if (window->tier() == dialog_tier::modal)
			{
				render_window_scaled(target, ctx, *window, window->scales_with_ui_scale() ? scale : 1.0f);
			}
		}
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> dialog_manager::agent_widgets(screen_context& ctx)
	{
		m_ctx = &ctx;
		std::vector<agent_widget> out;
		// FRONT TO BACK, in the order a click is hit-tested: modal-tier windows swallow everything, so they
		// come first; then the normal tier in z-order (the vector's BACK is the front of the screen). A
		// caller reading this list top-down is reading what a click would reach first.
		for (int tier_pass = 0; tier_pass < 2; ++tier_pass)
		{
			const dialog_tier want = tier_pass == 0 ? dialog_tier::modal : dialog_tier::normal;
			for (std::size_t i = m_dialogs.size(); i-- > 0;)
			{
				dialog& window = *m_dialogs[i];
				if (window.tier() != want)
				{
					continue;
				}
				prime(window, ctx); // a window opened this frame has not been placed yet; place it before reporting
				std::vector<agent_widget> from_window = window.agent_widgets(ctx);
				out.insert(out.end(), std::make_move_iterator(from_window.begin()),
				           std::make_move_iterator(from_window.end()));
			}
		}
		return out;
	}
#endif

	// ---------------------------------------------------------------- confirm_dialog

	confirm_dialog::confirm_dialog(dialog_id id, std::string title, std::string message, double revert_seconds,
	                               std::function<void()> on_keep, std::function<void()> on_revert)
		: notification_dialog(id, std::move(title)), m_message(std::move(message)),
		  m_remaining(revert_seconds), m_on_keep(std::move(on_keep)), m_on_revert(std::move(on_revert))
	{
		constexpr int panel_width = 300;
		constexpr int panel_height = 150;
		constexpr int reference_view_width = 640; // the 640x480 logical dialog space (dialog.h)
		constexpr int reference_view_height = 480;
		set_size(panel_width, panel_height);
		center_in(reference_view_width, reference_view_height);
	}

	void confirm_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_remaining <= 0.0)
		{
			return;
		}
		m_remaining -= step_seconds;
		if (m_remaining <= 0.0)
		{
			m_remaining = 0.0;
			if (m_on_revert)
			{
				m_on_revert();
			}
			request_close();
		}
	}

	int confirm_dialog::page_content_height(int /*page*/) const
	{
		constexpr int content_height = 100; // small fixed content (message + countdown + buttons), never scrolls
		return content_height;
	}

	void confirm_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		constexpr int btn_w = 74; // kit_btn_l
		constexpr int btn_h = 17;
		constexpr int btn_gap = 12;
		constexpr int btn_bottom_margin = 4;
		const int by = area.y + area.height - btn_h - btn_bottom_margin;
		const int bx = area.x + (area.width - (btn_w * 2 + btn_gap)) / 2;
		m_keep_rect = rect{bx, by, btn_w, btn_h};
		m_revert_rect = rect{bx + btn_w + btn_gap, by, btn_w, btn_h};
	}

	void confirm_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		constexpr int content_top_margin = 4;
		constexpr int line_row_gap = 2;      // extra spacing between wrapped message lines
		constexpr int countdown_top_gap = 4; // gap between the message block and the countdown line
		font& body = ctx.dialog_font_regular;
		int y = area.y + content_top_margin;
		for (const std::string& line : body.wrap_text(m_message, area.width))
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += body.get_line_height() + line_row_gap;
		}
		const int seconds = static_cast<int>(std::ceil(m_remaining));
		// the countdown is a SUBSTITUTED entry, not a concatenation: the whole sentence is one authored string
		// with a {} placeholder, so a translation can move the number wherever its grammar puts it
		body.draw_text_centered(target,
		                        std::vformat(lang::get("settings.confirm_revert_countdown"),
		                                     std::make_format_args(seconds)),
		                        area.x, area.width, y + countdown_top_gap, ui_colors::gold_label);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_keep_rect, lang::get("settings.confirm_keep"),
		                ui_widgets::kit_btn_l_normal, m_keep_hover, false);
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_revert_rect, lang::get("settings.confirm_revert"),
		                ui_widgets::kit_btn_l_normal, m_revert_hover, false);
	}

	bool confirm_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		if (incoming.type == event_type::mouse_move)
		{
			m_keep_hover = m_keep_rect.contains(incoming.x, incoming.y);
			m_revert_hover = m_revert_rect.contains(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			if (m_keep_rect.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				if (m_on_keep)
				{
					m_on_keep();
				}
				request_close();
				return true;
			}
			if (m_revert_rect.contains(incoming.x, incoming.y))
			{
				ctx.audio.play_ui_click();
				if (m_on_revert)
				{
					m_on_revert();
				}
				request_close();
				return true;
			}
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void confirm_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the same lang ids render_contents draws, so the reported label is localized exactly as it appears
		add_widget(out, "keep", widget_kind::button, lang::get("settings.confirm_keep"), m_keep_rect);
		add_widget(out, "revert", widget_kind::button, lang::get("settings.confirm_revert"), m_revert_rect);
	}
#endif

} // namespace hb::client
