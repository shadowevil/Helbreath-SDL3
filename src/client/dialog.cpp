#include "dialog.h"

#include "ui_slots.h"
#include "sound_manager.h"
#include "content_box.h"
#include "font.h"
#include "game_settings.h"
#include "graphics_settings.h"
#include "item_drop_target.h"
#include "lang.h"
#include "scoped_flag.h"
#include "screen.h"
#include "sprite.h"
#include "tooltip_style.h" // scope - the cursor-overlay pass draws at the UI scale (HB-0872)
#include "ui_colors.h"
#include "ui_resize_grip.h"

#include "shared/util/log.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{
		// the thick border's top, left and bottom slices: the panel's chrome thickness is read off them
		constexpr std::size_t thick_t_frame =
			ui_widgets::content_border_frame(ui_widgets::border_weight::thick, ui_widgets::eight_slice::t);
		constexpr std::size_t thick_l_frame =
			ui_widgets::content_border_frame(ui_widgets::border_weight::thick, ui_widgets::eight_slice::l);
		constexpr std::size_t thick_b_frame =
			ui_widgets::content_border_frame(ui_widgets::border_weight::thick, ui_widgets::eight_slice::b);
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

	void dialog::set_tab_badge(int page, int count)
	{
		ensure_pages();
		if (page >= 0)
		{
			m_tabs.set_badge(static_cast<std::size_t>(page), count);
		}
	}

	void dialog::set_tab_pulse(int page, double amount)
	{
		ensure_pages();
		if (page >= 0)
		{
			m_tabs.set_pulse(static_cast<std::size_t>(page), amount);
		}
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

	void dialog::center_in_window(screen_context& ctx)
	{
		ensure_pages();
		rect content_area{};
		int tabs_top = 0;
		compute_layout(ctx, content_area, tabs_top); // fresh bands: the tab strip hangs below the panel

		// the drawn box, relative to the panel's top-left: the header's art reaches above it, the tabs below it
		const int rise = draws_content_box_chrome()
		                     ? content_box_header_rise(ctx.ui_widgets[ui_widgets::content_box], header_kind())
		                     : 0;
		const int tabs_bottom = m_tab_band.height > 0 ? m_tab_band.y + m_tab_band.height - m_panel.y : 0;
		const float box_mid_y = static_cast<float>(std::max(m_panel.height, tabs_bottom) - rise) / 2.0f;

		// the window scales the drawn box about the panel's centre, which moves the box's own centre off that pivot
		// by scale x (box centre - pivot); solve for the panel position that lands the box centre on the window's
		const float scale = window_scale(ctx);
		const int pivot_x = m_panel.width / 2;
		const int pivot_y = m_panel.height / 2;
		const float box_offset_x = static_cast<float>(m_panel.width) / 2.0f - static_cast<float>(pivot_x);
		const float box_offset_y = box_mid_y - static_cast<float>(pivot_y);
		const float window_mid_x = static_cast<float>(ctx.target.ui_width()) / 2.0f;
		const float window_mid_y = static_cast<float>(ctx.target.ui_height()) / 2.0f;
		set_position(static_cast<int>(std::lround(window_mid_x - static_cast<float>(pivot_x) - scale * box_offset_x)),
		             static_cast<int>(std::lround(window_mid_y - static_cast<float>(pivot_y) - scale * box_offset_y)));
		compute_layout(ctx, content_area, tabs_top); // the bands follow the panel to its new place
	}

	rect dialog::drawn_bounds(const screen_context& ctx) const
	{
		return local_to_screen(window_scale(ctx), frame_extent());
	}

	void dialog::place_clear_of(const rect& other, const screen_context& ctx)
	{
		const rect mine = drawn_bounds(ctx);
		const bool overlaps = mine.x < other.x + other.width && other.x < mine.x + mine.width && mine.y < other.y + other.height
		                      && other.y < mine.y + mine.height;
		if (!overlaps)
		{
			return;
		}
		// the side with more room takes the window; when neither holds it whole, the window keeps to the screen edge
		const int view_w = ctx.target.ui_width();
		const int room_left = other.x;
		const int room_right = view_w - (other.x + other.width);
		const int left = room_left >= room_right ? std::max(0, other.x - mine.width)
		                                         : std::min(other.x + other.width, std::max(0, view_w - mine.width));
		m_panel.x += left - mine.x; // the scale pivots on the panel, so a shift moves the drawn box by the same
	}

	void dialog::begin_resize(const event& press_raw, screen_context& ctx)
	{
		const rect drawn = local_to_screen(window_scale(ctx), m_panel);
		m_uncorrected_size.reset(); // the user's drag decides the size from here
		m_resize_left = drawn.x;
		m_resize_top = drawn.y;
		m_resize.begin(press_raw.x, press_raw.y, size_px{m_panel.width, m_panel.height});
	}

	void dialog::apply_resize(int raw_x, int raw_y, screen_context& ctx)
	{
		const std::optional<size_px> floor = min_size();
		if (!floor.has_value())
		{
			m_resize.end(); // the window stopped being resizable mid-drag: it stays where it is
			return;
		}
		const float scale = window_scale(ctx);
		size_px wanted = m_resize.size_at(raw_x, raw_y, scale);
		// the corner may not leave the view the moves keep to (the UI width, the action bar top): the drawn width is
		// width x scale from the grabbed left edge
		const int view_right = ctx.target.ui_width();
		const int view_bottom = std::min(ctx.target.ui_height(), m_resize_floor_y);
		// the tab strip hangs below the panel and is part of what must stay above the floor
		const rect extent = frame_extent();
		const int below = std::max(0, extent.y + extent.height - (m_panel.y + m_panel.height));
		const int max_width = static_cast<int>(static_cast<float>(view_right - m_resize_left) / scale);
		const int max_height = static_cast<int>(static_cast<float>(view_bottom - m_resize_top) / scale) - below;
		wanted.width = std::clamp(wanted.width, floor->width, std::max(floor->width, max_width));
		wanted.height = std::clamp(wanted.height, floor->height, std::max(floor->height, max_height));
		set_size(wanted.width, wanted.height);
		// when the minimum exceeds the room left, the window shifts back instead of running past the edge
		const int drawn_width = static_cast<int>(std::lround(static_cast<float>(wanted.width) * scale));
		const int drawn_height = static_cast<int>(std::lround(static_cast<float>(wanted.height + below) * scale));
		const int left = std::max(0, std::min(m_resize_left, view_right - drawn_width));
		const int top = std::max(0, std::min(m_resize_top, view_bottom - drawn_height));
		// a window scales about its panel centre, so growing it moves its drawn corner: solve the position that keeps
		// the grabbed top-left still
		const float shrink = (1.0f - scale) / 2.0f;
		set_position(left - static_cast<int>(std::lround(static_cast<float>(wanted.width) * shrink)),
		             top - static_cast<int>(std::lround(static_cast<float>(wanted.height) * shrink)));
		on_resized(ctx);
	}

	void dialog::keep_centred(screen_context& ctx)
	{
		const centred_for now{ctx.target.ui_width(), ctx.target.ui_height(), m_panel.width, m_panel.height,
		                      window_scale(ctx)};
		if (m_centred_for == now)
		{
			return;
		}
		center_in_window(ctx);
		m_centred_for = now;
	}

	bool dialog::is_capturing() const
	{
		return m_dragging || m_resize.active() || (m_pages_built && (page_has_open_popup(active_page()) || page_is_capturing()));
	}

	bool dialog::hit(int x, int y) const
	{
		return m_panel.contains(x, y) || m_title_band.contains(x, y) || m_tab_band.contains(x, y) || over_ornament(x, y) ||
		       over_inert_piece(x, y);
	}

	bool dialog::over_ornament(int x, int y) const
	{
		const rect ornament = ornament_hit_rect();
		return ornament.width > 0 && ornament.height > 0 && ornament.contains(x, y);
	}

	bool dialog::over_inert_piece(int x, int y) const
	{
		const rect piece = inert_hit_rect();
		return piece.width > 0 && piece.height > 0 && piece.contains(x, y);
	}

	rect dialog::frame_extent() const
	{
		int top = m_panel.y;
		int bottom = m_panel.y + m_panel.height;
		if (m_title_band.height > 0)
		{
			top = std::min(top, m_title_band.y);
		}
		if (m_tab_band.height > 0)
		{
			bottom = std::max(bottom, m_tab_band.y + m_tab_band.height);
		}
		return rect{m_panel.x, top, m_panel.width, bottom - top};
	}

	std::optional<int> dialog::min_fit_height() const
	{
		if (const std::optional<size_px> floor = min_size(); floor.has_value())
		{
			return floor->height;
		}
		return m_min_fit_height;
	}

	float dialog::window_scale(const screen_context& ctx) const
	{
		return scales_with_ui_scale() ? effective_ui_scale(ctx.graphics.ui_scale) : 1.0f;
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	void dialog::panel_pivot(int& pivot_x, int& pivot_y) const
	{
		pivot_x = m_panel.x + m_panel.width / 2;
		pivot_y = m_panel.y + m_panel.height / 2;
	}

	void dialog::screen_to_local(float scale, int screen_x, int screen_y, int& local_x, int& local_y) const
	{
		int pivot_x = 0;
		int pivot_y = 0;
		panel_pivot(pivot_x, pivot_y);
		const float px = static_cast<float>(pivot_x);
		const float py = static_cast<float>(pivot_y);
		local_x = static_cast<int>(std::lround(px + (static_cast<float>(screen_x) - px) / scale));
		local_y = static_cast<int>(std::lround(py + (static_cast<float>(screen_y) - py) / scale));
	}

	rect dialog::local_to_screen(float scale, const rect& local) const
	{
		int pivot_x = 0;
		int pivot_y = 0;
		panel_pivot(pivot_x, pivot_y);
		const float px = static_cast<float>(pivot_x);
		const float py = static_cast<float>(pivot_y);
		const float x0 = px + (static_cast<float>(local.x) - px) * scale;
		const float y0 = py + (static_cast<float>(local.y) - py) * scale;
		const float x1 = px + (static_cast<float>(local.x + local.width) - px) * scale;
		const float y1 = py + (static_cast<float>(local.y + local.height) - py) * scale;
		const int left = static_cast<int>(std::lround(x0));
		const int top = static_cast<int>(std::lround(y0));
		// snap by EDGE, size as the difference (as the HUD does): shared edges stay shared, no rect rounds to nothing
		return rect{left, top, std::max(1, static_cast<int>(std::lround(x1)) - left),
		            std::max(1, static_cast<int>(std::lround(y1)) - top)};
	}

	void dialog::layout_tabs(int tabs_top, font& label_font, sprite& tab_sheet)
	{
		// the strip may span the panel between its two corner insets
		const int available = m_panel.width - tab_left_inset * 2;
		m_tabs.layout(m_panel.x + tab_left_inset, tabs_top, available, label_font, tab_sheet);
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

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	void dialog::compute_layout(screen_context& ctx, rect& content_area, int& tabs_top)
	{
		if (!draws_content_box_chrome())
		{
			// a window with its OWN panel: the content fills it, the WHOLE panel is the drag band, and no tabs
			content_area = m_panel;
			m_title_band = m_panel;
			m_tab_band = rect{};
			m_grip = resizable() ? resize_grip_rect(m_panel.x + m_panel.width, m_panel.y + m_panel.height) : rect{};
			tabs_top = m_panel.y + m_panel.height;
			return;
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const std::size_t header_cap =
			header_kind() == header_banner
				? ui_widgets::content_header_frame(ui_widgets::header_type::ornate, ui_widgets::three_slice::left)
				: ui_widgets::content_header_frame(ui_widgets::header_type::bar, ui_widgets::three_slice::left);
		const int header_h = kit.get_frame(header_cap).logical_height();
		const int top_h = kit.get_frame(thick_t_frame).logical_height();
		const int side = kit.get_frame(thick_l_frame).logical_width();
		const int bottom = kit.get_frame(thick_b_frame).logical_height();
		const bool has_tabs = !m_tabs.empty();
		const int tab_h = has_tabs ? ctx.ui_widgets[ui_widgets::tab]
			.get_frame(ui_widgets::tab_frame(ui_widgets::tab_state::normal, ui_widgets::three_slice::left))
			.logical_height() : 0;

		// the content seats just inside the TOP BORDER (top_h, not header_h): the header straddles above the panel
		const int housing = shows_close_button() ? close_housing_clearance : 0;
		const int title_extra = title_extra_height(m_panel.width, ctx);
		const int content_top = m_panel.y + top_h + header_to_content_gap + housing + title_extra;
		const int content_bottom = m_panel.y + m_panel.height - bottom - content_bottom_gap;
		const int left_x = m_panel.x + side + content_side_pad;
		const int right_x = m_panel.x + m_panel.width - side - content_right_pad;
		content_area = rect{left_x, content_top, std::max(0, right_x - left_x),
		                    std::max(0, content_bottom - content_top)};

		// the resize grip sits in the panel's bottom-right corner, inside the border
		m_grip = resizable() ? resize_grip_rect(m_panel.x + m_panel.width - side, m_panel.y + m_panel.height - bottom)
		                     : rect{};

		// the title plate hangs above the panel; that header band is part of the draggable title bar
		m_title_band = rect{m_panel.x, m_panel.y - header_h, m_panel.width, header_h + top_h + title_extra};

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
		const int top_h = kit.get_frame(thick_t_frame).logical_height();
		const int side = kit.get_frame(thick_l_frame).logical_width();
		const int bottom = kit.get_frame(thick_b_frame).logical_height();
		const int housing = shows_close_button() ? close_housing_clearance : 0;
		const int panel_w = content_w + 2 * side + content_side_pad + content_right_pad;
		set_size(panel_w, content_h + top_h + header_to_content_gap + housing + bottom + content_bottom_gap +
		                      title_extra_height(panel_w, ctx));
	}

	int dialog::title_extra_height(int panel_w, screen_context& ctx) const
	{
		if (m_title.empty() || header_kind() != header_bar || !draws_content_box_chrome())
		{
			return 0;
		}
		return cached_title_plate(panel_w, ctx).extra_h;
	}

	const title_plate& dialog::cached_title_plate(int panel_w, screen_context& ctx) const
	{
		const font& title_font = ctx.dialog_font_title;
		const bool fresh = m_title_plate_title == m_title &&
		                   m_title_plate_width == panel_w && m_title_plate_font == &title_font &&
		                   m_title_plate_font_height == title_font.get_pixel_height();
		if (!fresh)
		{
			m_title_plate_title = m_title;
			m_title_plate = content_box_title_plate(ctx.ui_widgets[ui_widgets::content_box], ctx.dialog_font_title,
			                                        m_title_plate_title, panel_w);
			m_title_plate_width = panel_w;
			m_title_plate_font = &title_font;
			m_title_plate_font_height = title_font.get_pixel_height();
		}
		return m_title_plate;
	}

	int dialog::content_width_for(int panel_w, screen_context& ctx) const
	{
		if (!draws_content_box_chrome())
		{
			return panel_w;
		}
		const int side = ctx.ui_widgets[ui_widgets::content_box].get_frame(thick_l_frame).logical_width();
		return std::max(0, panel_w - (2 * side + content_side_pad + content_right_pad));
	}

	int dialog::title_content_width(screen_context& ctx) const
	{
		if (m_title.empty() || header_kind() != header_bar || !draws_content_box_chrome())
		{
			return 0; // no header-2 plate to carry a title, so the title asks nothing of the width
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const int panel = content_box_title_panel_width(kit, ctx.dialog_font_title, m_title);
		// undo set_content_size's own overhead so the answer compares directly with a body's content width
		const int side = kit.get_frame(thick_l_frame).logical_width();
		return std::max(0, panel - (2 * side + content_side_pad + content_right_pad));
	}

	void dialog::render_background(renderer& target, screen_context& ctx)
	{
		// the default panel: border + fill + header + title; the close button is deferred to render() so the
		// scrollbar passes behind it
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		const int header = header_kind();
		content_box_style style{};
		style.thick_frame = true;
		style.header = header;
		style.show_label = header == header_bar; // only the bar header carries the 3-slice title plate
		// the plate stretches to the title: a fixed-width plate clipped long titles, invisibly (dark ink on the bar)
		if (style.show_label)
		{
			const title_plate& plate = cached_title_plate(m_panel.width, ctx);
			style.label_min_width = plate.plate_w;
			style.label_extra_height = plate.extra_h;
		}
		style.bottom_ornament = false;
		style.close_button = shows_close_button();
		style.close_disabled = !can_close();
		style.close_state = close_look();
		draw_content_box(target, kit, m_panel, style);
		if (!m_title.empty())
		{
			// the decorative title face, rebaked at the dialog scale so it stays crisp as dialogs scale
			font& title_font = ctx.dialog_font_title;
			if (header == header_banner)
			{
				// the banner shrinks a too-wide title to fit, so it takes the size cache + a HEIGHT and bakes its
				// own atlas at the shrunk density (content_box.h)
				draw_content_box_header1_title(target, kit, m_panel, ctx.fonts, title_font.get_pixel_height(),
				                               m_title);
			}
			else
			{
				draw_content_box_title(target, kit, m_panel, title_font, cached_title_plate(m_panel.width, ctx));
			}
		}
	}

	dialog::page_bands dialog::layout_active_page(screen_context& ctx)
	{
		page_bands bands;
		compute_layout(ctx, bands.content_area, bands.tabs_top);

		const int page = active_page();
		before_page_bands(ctx);
		const int header_h = page_header_height(page);
		const int footer_h = page_footer_height(page);
		const rect& content_area = bands.content_area;
		const int rise = header_h > 0 ? std::min(page_header_rise(page), max_header_rise()) : 0;
		bands.header_area = rect{content_area.x, content_area.y - rise, content_area.width, header_h + rise};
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
		sprite& close_sheet = ctx.ui_widgets[ui_widgets::close_button];

		const page_bands bands = layout_active_page(ctx);

		render_background(target, ctx); // phase 1: the panel (default content-box chrome, or the window's own art)

		const int page = active_page();
		scroll_view& sv = *bands.scroll;

		if (clips_page_contents())
		{
			sv.begin(target);
			render_contents(target, page, sv.content_rect(), ctx); // phase 2: the body
			sv.end(target, ctx.ui_widgets[ui_widgets::scrollbar]);
		}
		else
		{
			render_contents(target, page, sv.content_rect(), ctx); // unclipped: the art may overflow the panel
		}

		if (bands.header_area.height > 0)
		{
			render_page_header(target, page, bands.header_area, ctx);
		}
		if (bands.footer_area.height > 0)
		{
			render_page_footer(target, page, bands.footer_area, ctx);
		}

		if (!m_tabs.empty())
		{
			layout_tabs(bands.tabs_top, ctx.dialog_font_label, ctx.ui_widgets[ui_widgets::tab]);
			m_tabs.render(target, ctx.ui_widgets[ui_widgets::tab], ctx.ui_widgets[ui_widgets::steppers],
			              ctx.dialog_font_label);
		}

		// the resize grip rides over the content's corner, held gold while dragged
		if (m_grip.width > 0)
		{
			draw_resize_grip(target, m_grip, m_resize.active() ? ui_colors::resize_grip_held : ui_colors::resize_grip_ink);
		}

		// the close button draws after the scroll view + tabs (they pass BEHIND it) but before the popup overlay
		if (draws_content_box_chrome() && shows_close_button())
		{
			content_box_style close_style{};
			close_style.thick_frame = true;
			close_style.header = header_kind();
			close_style.show_label = header_kind() == header_bar;
			close_style.close_button = true;
			close_style.close_disabled = !can_close();
			close_style.close_state = close_look();
			draw_content_box_close_button(target, kit, close_sheet, m_panel, close_style);
		}

		// an open dropdown's list draws LAST, over the footer and the tabs it may drop past
		render_page_overlay(target, page, ctx);
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	bool dialog::handle_event(const event& incoming_raw, screen_context& ctx)
	{
		const scoped_flag handling(m_handling);
		return route_event(incoming_raw, ctx);
	}

	bool dialog::route_event(const event& incoming_raw, screen_context& ctx)
	{
		ensure_pages();

		if (m_dragging)
		{
			// drag in RAW screen coords: moving the panel N logical px moves the scaled window N px - 1:1 tracking
			if (incoming_raw.type == event_type::mouse_move)
			{
				set_position(incoming_raw.x - m_drag_dx, incoming_raw.y - m_drag_dy);
				return true;
			}
			if (incoming_raw.type == event_type::mouse_button_up)
			{
				m_dragging = false;
				on_window_drag_end(); // e.g. the minimap snaps to the nearest corner
				m_geometry_dirty = true;
				return true;
			}
			return true; // swallow everything else mid-drag
		}

		if (m_resize.active())
		{
			// the grip tracks the cursor in RAW screen px, like the move drag above
			if (incoming_raw.type == event_type::mouse_move)
			{
				apply_resize(incoming_raw.x, incoming_raw.y, ctx);
			}
			else if (incoming_raw.type == event_type::mouse_button_up && incoming_raw.button == mouse_button::left)
			{
				apply_resize(incoming_raw.x, incoming_raw.y, ctx);
				m_resize.end();
				m_geometry_dirty = true;
			}
			return true; // swallow everything else mid-resize
		}

		// map the cursor into this window's unscaled space, so every hit test runs against the layout rects
		event incoming = incoming_raw;
		if (const float scale = window_scale(ctx); scale != 1.0f && is_mouse_event(incoming_raw))
		{
			screen_to_local(scale, incoming_raw.x, incoming_raw.y, incoming.x, incoming.y);
		}

		const int page = active_page();
		const page_bands bands = layout_active_page(ctx);
		if (!m_tabs.empty())
		{
			layout_tabs(bands.tabs_top, ctx.dialog_font_label, ctx.ui_widgets[ui_widgets::tab]);
		}

		// an open popup gets first refusal: the header's controls (a filter dropdown), then the body's; an in-window
		// dropdown list (HB-0612) gets the same first refusal without capturing the mouse
		if (page_has_open_popup(page) || page_has_open_list_popup(page))
		{
			if (bands.header_area.height > 0 && handle_page_header_event(incoming, page, bands.header_area, ctx))
			{
				return true;
			}
			if (handle_page_event(incoming, page, ctx))
			{
				return true;
			}
		}

		// a page capturing input (a hotkey being rebound, HB-0633) takes every key and button event, wherever it lands
		if (page_is_capturing() && incoming.type != event_type::mouse_move && incoming.type != event_type::mouse_wheel &&
		    handle_page_event(incoming, page, ctx))
		{
			return true;
		}

		switch (incoming.type)
		{
		case event_type::mouse_wheel:
			return route_wheel(incoming, page, bands, ctx);
		case event_type::mouse_move:
			return route_move(incoming, page, bands, ctx);
		case event_type::mouse_button_down:
			return route_press(incoming, incoming_raw, page, bands, ctx);
		case event_type::mouse_button_up:
			return route_release(incoming, page, bands, ctx);
		case event_type::key_down:
		case event_type::key_up:
		case event_type::text_input:
			return route_key(incoming, page, bands, ctx);
		default:
			return false;
		}
	}

	bool dialog::press_reaches_page(const event& press, int page, const page_bands& bands, screen_context& ctx)
	{
		return bands.scroll_viewport.contains(press.x, press.y) && handle_page_event(press, page, ctx);
	}

	bool dialog::route_wheel(const event& incoming, int page, const page_bands& bands, screen_context& ctx)
	{
		if (m_tabs.handle_event(incoming)) // a notch over an overflowing tab row slides it
		{
			return true;
		}
		// the page scroll takes it only when it overflows under the cursor; otherwise the page handler does (a
		// nested scroll, a band whose wheel means something else like the spell book's circles, a short list)
		if (bands.scroll->handle_event(incoming))
		{
			return true;
		}
		return handle_page_event(incoming, page, ctx);
	}

	bool dialog::route_move(const event& incoming, int page, const page_bands& bands, screen_context& ctx)
	{
		if (can_close())
		{
			sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
			sprite& close_sheet = ctx.ui_widgets[ui_widgets::close_button];
			m_close.track(content_box_close_rect(kit, close_sheet, m_panel).contains(incoming.x, incoming.y));
		}
		m_tabs.handle_event(incoming);
		const bool over_footer = bands.footer_area.height > 0 && bands.footer_area.contains(incoming.x, incoming.y);
		const bool over_header = bands.header_area.height > 0 && bands.header_area.contains(incoming.x, incoming.y);
		// the header + footer bands are opaque: don't hover the scrolled controls hidden behind them
		if (!over_footer && !over_header)
		{
			bands.scroll->handle_event(incoming);
			handle_page_event(incoming, page, ctx);
		}
		else
		{
			// the body handler was skipped, so its hover would go stale; the band handlers re-establish their own
			clear_hover();
		}
		if (bands.header_area.height > 0)
		{
			handle_page_header_event(incoming, page, bands.header_area, ctx);
		}
		if (bands.footer_area.height > 0)
		{
			handle_page_footer_event(incoming, page, bands.footer_area, ctx);
		}
		return false; // never block other dialogs' hover updates
	}

	bool dialog::route_press(const event& incoming, const event& incoming_raw, int page, const page_bands& bands,
	                         screen_context& ctx)
	{
		if (incoming.button == mouse_button::right)
		{
			// the title band hangs above the panel and counts as the window, as it does for the drag start
			const bool over_title_band = m_title_band.contains(incoming.x, incoming.y);
			if (!hit(incoming.x, incoming.y))
			{
				return false; // outside the window's frame: not ours, fall through to the world
			}
			// the page gets first refusal over its VISIBLE content only (the inventory closes + cancels its drag
			// there); anywhere else on the window, a right-press closes a dismissable window like its close button
			if (!over_title_band && press_reaches_page(incoming, page, bands, ctx))
			{
				return true;
			}
			if (dismissable())
			{
				dismiss();
			}
			return true; // consume the right-press inside the panel or the title band either way
		}
		if (incoming.button == mouse_button::middle)
		{
			// straight to the visible page content (the Level-Up steppers' middle-hold auto-repeat)
			return press_reaches_page(incoming, page, bands, ctx);
		}
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		sprite& close_sheet = ctx.ui_widgets[ui_widgets::close_button];
		if (can_close() && m_close.press(content_box_close_rect(kit, close_sheet, m_panel).contains(incoming.x, incoming.y)))
		{
			m_close.track(true);
			return true; // closes on the release inside (route_release)
		}
		if (m_grip.width > 0 && m_grip.contains(incoming.x, incoming.y)) // the grip overlaps the content's corner
		{
			begin_resize(incoming_raw, ctx);
			return true;
		}
		if (m_tabs.handle_event(incoming)) // the tabs hang below the panel
		{
			return true;
		}
		if (bands.header_area.height > 0 && bands.header_area.contains(incoming.x, incoming.y))
		{
			const bool taken = handle_page_header_event(incoming, page, bands.header_area, ctx);
			if (taken || page_header_rise(page) == 0)
			{
				return true; // the header band is opaque, like the footer
			}
			// a risen band is part of the window's top edge: its empty space still drags the window
		}
		if (bands.footer_area.height > 0 && bands.footer_area.contains(incoming.x, incoming.y))
		{
			handle_page_footer_event(incoming, page, bands.footer_area, ctx);
			return true; // the footer band is opaque: it blocks clicks from the scrolled controls behind it
		}
		// the scrollbar first (its rects self-check), then the visible page controls
		if (bands.scroll->handle_event(incoming) || press_reaches_page(incoming, page, bands, ctx))
		{
			return true;
		}
		if (over_inert_piece(incoming.x, incoming.y))
		{
			return true; // an indication only: taken, never a drag or a walk
		}
		if (hit(incoming.x, incoming.y))
		{
			// only whitespace reaches here (the tab band beside the tabs too): the whole window is a drag handle. The grab offset is in RAW space so
			// the drag tracks the cursor 1:1 (see the mid-drag block in handle_event)
			m_dragging = true;
			m_drag_dx = incoming_raw.x - m_panel.x;
			m_drag_dy = incoming_raw.y - m_panel.y;
			return true;
		}
		return false;
	}

	int dialog::close_look() const
	{
		if (!can_close())
		{
			return content_box_close_normal;
		}
		if (m_close.pressed())
		{
			return content_box_close_pressed;
		}
		return m_close.hot() ? content_box_close_hover : content_box_close_normal;
	}

	event dialog::released_nowhere(const event& incoming)
	{
		event outside = incoming;
		outside.x = nowhere_coordinate;
		outside.y = nowhere_coordinate;
		return outside;
	}

	void dialog::cancel_press()
	{
		m_close.disarm();
		m_tabs.cancel_press();
		// a move or resize cut short ends as a release would: where the panel is now, snapped and saved
		if (m_dragging)
		{
			m_dragging = false;
			on_window_drag_end(); // e.g. the minimap snaps to the nearest corner
			m_geometry_dirty = true;
		}
		if (m_resize.active())
		{
			m_resize.end();
			m_geometry_dirty = true;
		}
		for (scroll_view& scroll : m_page_scroll)
		{
			scroll.cancel_press();
		}
		cancel_page_press();
	}

	bool dialog::route_release(const event& incoming, int page, const page_bands& bands, screen_context& ctx)
	{
		if (incoming.button == mouse_button::left && m_close.armed())
		{
			sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
			sprite& close_sheet = ctx.ui_widgets[ui_widgets::close_button];
			bool fired = false;
			m_close.release(content_box_close_rect(kit, close_sheet, m_panel).contains(incoming.x, incoming.y), fired);
			if (fired && can_close())
			{
				ctx.audio.play_ui_click();
				dismiss();
			}
			return true; // the release of the X's own press
		}
		// Every release reaches the header's, the footer's and the body's controls wherever it lands: only the control
		// that took the press fires or consumes it, and every other one lets go of a stale press (no control stays armed
		// across bands). The bands stay opaque: a release over one never falls through to what is behind the window.
		bool consumed = m_tabs.handle_event(incoming); // an overflow arrow's own release
		if (bands.header_area.height > 0)
		{
			consumed = handle_page_header_event(incoming, page, bands.header_area, ctx) || consumed;
		}
		if (bands.footer_area.height > 0)
		{
			consumed = handle_page_footer_event(incoming, page, bands.footer_area, ctx) || consumed;
		}
		const bool in_header = bands.header_area.height > 0 && bands.header_area.contains(incoming.x, incoming.y);
		const bool in_footer = bands.footer_area.height > 0 && bands.footer_area.contains(incoming.x, incoming.y);
		// over a band the body hears a release OUTSIDE its controls: a body button scrolled under the band only lets
		// go, never fires through it
		const event body_release = in_header || in_footer ? released_nowhere(incoming) : incoming;
		consumed = bands.scroll->handle_event(body_release) || consumed;
		consumed = handle_page_event(body_release, page, ctx) || consumed;
		return consumed || in_header || in_footer;
	}

	bool dialog::route_key(const event& incoming, int page, const page_bands& bands, screen_context& ctx)
	{
		if (bands.header_area.height > 0 && handle_page_header_event(incoming, page, bands.header_area, ctx))
		{
			return true;
		}
		return handle_page_event(incoming, page, ctx);
	}

	void dialog::update(double step_seconds)
	{
		for (scroll_view& page_scroll : m_page_scroll)
		{
			page_scroll.update(step_seconds);
		}
	}

	void dialog::scroll_page_to_end(int page)
	{
		if (page >= 0 && static_cast<std::size_t>(page) < m_page_scroll.size())
		{
			m_page_scroll[static_cast<std::size_t>(page)].scroll_to_end();
		}
	}

	int dialog::page_scroll_target(int page) const
	{
		return page >= 0 && static_cast<std::size_t>(page) < m_page_scroll.size()
		           ? m_page_scroll[static_cast<std::size_t>(page)].scroll_target()
		           : 0;
	}

	void dialog::shift_page_scroll(int page, int delta)
	{
		if (page >= 0 && static_cast<std::size_t>(page) < m_page_scroll.size())
		{
			m_page_scroll[static_cast<std::size_t>(page)].shift_scroll(delta);
		}
	}

	bool dialog::page_at_end(int page) const
	{
		return page < 0 || static_cast<std::size_t>(page) >= m_page_scroll.size()
		       || m_page_scroll[static_cast<std::size_t>(page)].at_end();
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

	const drag_payload* dialog::item_drag_payload() const
	{
		return item_drag_active() ? &m_broker->payload() : nullptr;
	}

	void dialog::hold_bag_items(std::span<const bag_hold> holds)
	{
		if (m_broker != nullptr)
		{
			m_broker->reservations().hold(m_id, holds);
		}
	}

	void dialog::release_bag_items()
	{
		if (m_broker != nullptr)
		{
			m_broker->reservations().release(m_id);
		}
	}

	bool dialog::bag_item_disabled(std::uint64_t row_id, int stack) const
	{
		return m_broker != nullptr && m_broker->reservations().disabled(row_id, stack);
	}

	int dialog::bag_item_free_units(std::uint64_t row_id, int stack) const
	{
		return m_broker != nullptr ? m_broker->reservations().free_units(row_id, stack) : stack;
	}

	int dialog::bag_item_free_units_for_me(std::uint64_t row_id, int stack) const
	{
		return m_broker != nullptr ? m_broker->reservations().free_units_for(row_id, stack, m_id) : stack;
	}

	bool dialog::bag_item_held_elsewhere(std::uint64_t row_id) const
	{
		return m_broker != nullptr
		       && m_broker->reservations().held_units(row_id) > m_broker->reservations().held_units_by(row_id, m_id);
	}

	void dialog::pick_hold_units(int free_units, std::function<void(dialog&, int)> on_units)
	{
		if (free_units <= 0)
		{
			return;
		}
		if (free_units == 1 || m_broker == nullptr)
		{
			on_units(*this, 1); // a single unit holds at once, inside this call
			return;
		}
		m_broker->ask_amount(m_id, free_units, std::move(on_units));
	}

	void dialog::cursor_local_point(screen_context& ctx, int& local_x, int& local_y) const
	{
		screen_point_local(ctx, ctx.mouse_x, ctx.mouse_y, local_x, local_y);
	}

	void dialog::screen_point_local(const screen_context& ctx, int screen_x, int screen_y, int& local_x,
	                                int& local_y) const
	{
		local_x = screen_x;
		local_y = screen_y;
		if (const float scale = window_scale(ctx); scale != 1.0f)
		{
			screen_to_local(scale, screen_x, screen_y, local_x, local_y);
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
	// (see .claude/design/decisions/dialog-base-and-routing.md)
	rect dialog::agent_footer_rect(screen_context& ctx)
	{
		rect content_area{};
		int tabs_top = 0;
		compute_layout(ctx, content_area, tabs_top);
		before_page_bands(ctx);
		const int footer_h = page_footer_height(active_page());
		return rect{content_area.x, content_area.y + content_area.height - footer_h, content_area.width,
		            footer_h};
	}

	rect dialog::agent_header_rect(screen_context& ctx)
	{
		rect content_area{};
		int tabs_top = 0;
		compute_layout(ctx, content_area, tabs_top);
		before_page_bands(ctx);
		const int header_h = page_header_height(active_page());
		const int rise = header_h > 0 ? std::min(page_header_rise(active_page()), max_header_rise()) : 0;
		return rect{content_area.x, content_area.y - rise, content_area.width, header_h + rise};
	}

	rect dialog::agent_scroll_viewport(screen_context& ctx)
	{
		ensure_pages();
		return layout_active_page(ctx).scroll_viewport;
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	std::vector<agent_widget> dialog::agent_widgets(screen_context& ctx)
	{
		ensure_pages();
		sprite& kit = ctx.ui_widgets[ui_widgets::content_box];
		sprite& close_sheet = ctx.ui_widgets[ui_widgets::close_button];
		// the same layout pass render runs: a window opened this frame has never laid its page out, and a row of
		// zero rects would read as "the controls are gone"
		const page_bands bands = layout_active_page(ctx);

		std::vector<agent_widget> out;
		const std::string prefix = std::string(dialog_id_name(m_id)) + ".";

		// the title bar IS the drag handle, reported as a `grip` so a drag has something to aim at
		if (m_title_band.width > 0 && m_title_band.height > 0)
		{
			add_widget(out, prefix + "title", widget_kind::grip, m_title, m_title_band);
		}

		// reported even when it cannot act: a dead X socket and a missing one are different findings
		if (draws_content_box_chrome() && shows_close_button())
		{
			add_widget(out, prefix + "close", widget_kind::close, {}, content_box_close_rect(kit, close_sheet, m_panel),
			           can_close());
		}

		// a resizable window's corner grip, reported so a drag has something to aim at
		if (m_grip.width > 0)
		{
			add_widget(out, prefix + "resize", widget_kind::grip, {}, m_grip);
		}

		if (!m_tabs.empty())
		{
			// the strip is laid out during render; do it here too so a window not drawn yet reports real rects
			layout_tabs(bands.tabs_top, ctx.dialog_font_label, ctx.ui_widgets[ui_widgets::tab]);
			for (std::size_t i = 0; i < m_tabs.count(); ++i)
			{
				add_widget_value(out, prefix + "tab" + std::to_string(i), widget_kind::tab, m_tabs.label_at(i),
				                 m_tabs.rect_at(i),
				                 std::string(m_tabs.selected() == static_cast<int>(i) ? "on" : "off"));
				out.back().visible = m_tabs.visible_at(i); // scrolled out of the strip's viewport = not clickable
			}
			// the overflow arrows, reported while they show (a hidden one has no rect)
			if (m_tabs.previous_arrow_rect().width > 0)
			{
				add_widget(out, prefix + "tab_previous", widget_kind::button, {}, m_tabs.previous_arrow_rect());
			}
			if (m_tabs.next_arrow_rect().width > 0)
			{
				add_widget(out, prefix + "tab_next", widget_kind::button, {}, m_tabs.next_arrow_rect());
			}
		}

		// the derived window's own controls, in ITS local space...
		const std::size_t page_first = out.size();
		agent_page_widgets(out, ctx);
		agent_add_drawn(out, page_first);
		for (std::size_t i = page_first; i < out.size(); ++i)
		{
			out[i].id.insert(0, prefix);
		}

		// ...then EVERY rect - chrome included - through the forward scale, once, here.
		const float scale = window_scale(ctx);
		for (agent_widget& widget : out)
		{
			widget.bounds = local_to_screen(scale, widget.bounds);
			if (widget.track.has_value())
			{
				widget.track = local_to_screen(scale, *widget.track);
			}
			if (widget.thumb.has_value())
			{
				widget.thumb = local_to_screen(scale, *widget.thumb);
			}
			for (rect& option : widget.option_rects)
			{
				option = local_to_screen(scale, option);
			}
			if (widget.aim.has_value())
			{
				widget.aim = local_to_screen(scale, *widget.aim);
			}
		}
		set_widget_owner(out, 0, agent_owner());
		return out;
	}

	void dialog::agent_add_drawn(std::vector<agent_widget>& out, std::size_t page_first) const
	{
		const auto listed = [&out, page_first](const rect& box)
		{
			return std::any_of(out.begin() + static_cast<std::ptrdiff_t>(page_first), out.end(),
			                   [&box](const agent_widget& widget)
			{
				return widget.bounds.x == box.x && widget.bounds.y == box.y && widget.bounds.width == box.width &&
				       widget.bounds.height == box.height;
			});
		};
		for (const agent_widget& drawn : m_agent_drawn.drawn)
		{
			if (listed(drawn.bounds))
			{
				continue;
			}
			// the label as a slug; a repeat takes the next free index, so two "OK"s stay two ids
			std::string slug;
			for (const char letter : drawn.label)
			{
				const auto byte = static_cast<unsigned char>(letter);
				if (std::isalnum(byte) != 0)
				{
					slug.push_back(static_cast<char>(std::tolower(byte)));
				}
				else if (!slug.empty() && slug.back() != '_')
				{
					slug.push_back('_');
				}
			}
			while (!slug.empty() && slug.back() == '_')
			{
				slug.pop_back();
			}
			std::string id = std::string(agent_drawn_prefix) + (slug.empty() ? std::string(agent_drawn_unnamed) : slug);
			const std::string stem = id;
			for (int repeat = 2; std::ranges::any_of(out.begin() + static_cast<std::ptrdiff_t>(page_first), out.end(),
			                                         [&id](const agent_widget& widget) { return widget.id == id; });
			     ++repeat)
			{
				id = stem + std::to_string(repeat);
			}
			agent_widget widget = drawn;
			widget.id = std::move(id);
			out.push_back(std::move(widget));
		}
	}

	std::string dialog::agent_owner() const
	{
		return "dialog:" + std::string(dialog_id_name(m_id));
	}

#endif

	bool dialog::hits_screen_point(const screen_context& ctx, int x, int y) const
	{
		int local_x = x;
		int local_y = y;
		if (const float scale = window_scale(ctx); scale != 1.0f)
		{
			screen_to_local(scale, x, y, local_x, local_y);
		}
		return hit(local_x, local_y);
	}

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
		retire(window->id(), false); // re-opening brings a fresh instance to the front (captures the old position)
		window->m_broker = &m_broker; // wire the source-side drag helpers (begin/end_item_drag)
#ifdef DEF_CLAUDE_TESTING
		// every window opens through here (registry and spawned alike), so one event covers both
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
		if (window->tier() == dialog_tier::modal)
		{
			cancel_presses_beneath();
			if (m_on_modal_opened)
			{
				m_on_modal_opened();
			}
		}
		m_dialogs.push_back(std::move(window));
	}

	void dialog_manager::cancel_presses_beneath()
	{
		// a modal opened from inside a drop being delivered is that drop's own answer: leave everything as it is
		if (m_broker.resolving())
		{
			return;
		}
		m_broker.cancel(); // a live item drag snaps home, dropping nothing
		// a copy: a window's cancel must not invalidate the walk; the window whose handler opens the modal keeps its
		// press (it is being released into this modal right now)
		std::vector<dialog*> windows;
		windows.reserve(m_dialogs.size());
		for (const std::unique_ptr<dialog>& open : m_dialogs)
		{
			windows.push_back(open.get());
		}
		for (dialog* window : windows)
		{
			if (!window->handling())
			{
				window->cancel_press();
			}
		}
	}

	void dialog_manager::prime(dialog& window, screen_context& ctx)
	{
		if (!window.m_opened)
		{
			window.m_opened = true;
			window.on_open(ctx); // the dialog sizes + places itself (its default position)
			// restore where the user last left it, clamped so a position saved at a wider resolution stays
			// on-screen; a popup always opens on the window centre instead
			const saved_placement saved = recall_placement(window);
			if (const std::optional<size_px> floor = window.min_size(); floor.has_value() && saved.width > 0 && saved.height > 0)
			{
				// a resizable window restores its size first: the position clamp below counts on it
				window.set_size(std::clamp(saved.width, floor->width, std::max(floor->width, ctx.target.ui_width())),
				                std::clamp(saved.height, floor->height, std::max(floor->height, ctx.target.ui_height())));
				window.on_resized(ctx);
			}
			if (!window.is_popup() && saved.valid)
			{
				const int max_x = std::max(0, ctx.target.ui_width() - min_restored_visible);
				const int max_y = std::max(0, dialog_view_height - min_restored_visible);
				window.set_position(std::clamp(saved.x, 0, max_x), std::clamp(saved.y, 0, max_y));
			}
			report_placement(window, true);
		}
		window.fit_content(ctx);
		if (window.is_popup())
		{
			window.keep_centred(ctx); // before every draw: the first one, and again after a resize or a refit
		}
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	void dialog_manager::remember_placement(const dialog& window)
	{
		if (window.m_opened)
		{
			const bool sized = window.resizable();
			const size_px chosen = window.remembered_size();
			m_last_placement[window.id()] = {window.panel().x, window.panel().y, sized ? chosen.width : 0,
			                                 sized ? chosen.height : 0, true};
		}
	}

	dialog_manager::saved_placement dialog_manager::recall_placement(const dialog& window) const
	{
		if (const auto it = m_last_placement.find(window.id()); it != m_last_placement.end() && it->second.valid)
		{
			return it->second;
		}
		return saved_placement{};
	}

	void dialog_manager::seed_placement(dialog_id id, int x, int y, int width, int height)
	{
		m_last_placement[id] = {x, y, width, height, true};
	}

	void dialog_manager::report_placement(const dialog& window, bool open) const
	{
		if (!m_placement_sink || !window.m_opened || window.is_popup())
		{
			return;
		}
		const bool sized = window.resizable();
		const size_px chosen = window.remembered_size();
		m_placement_sink(window.id(), {open, window.panel().x, window.panel().y, sized ? chosen.width : 0,
		                               sized ? chosen.height : 0});
	}

	bool dialog_manager::point_over_any_open_window(screen_context& ctx) const
	{
		// deliver_drop's per-window cursor mapping, testing any window; the order does not matter here
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			const dialog* window = m_dialogs[k].get();
			int hx = 0;
			int hy = 0;
			window->cursor_local_point(ctx, hx, hy);
			if (window->hit(hx, hy))
			{
				return true;
			}
		}
		return false;
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	drag_broker::drop_result dialog_manager::deliver_drop(const drag_payload& payload, screen_context& ctx)
	{
		using drop_result = drag_broker::drop_result;
		// the FRONT-MOST window under the cursor owns the drop: it takes it if it can, else the drop is rejected
		// here and never leaks to a window it covers (a refused same-bag move must not equip via the sheet behind)
		const bool modal = has_modal();
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			dialog* window = m_dialogs[k].get();
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue; // a modal is up: only modal-tier windows can take a drop
			}
			int hx = 0;
			int hy = 0;
			window->cursor_local_point(ctx, hx, hy);
			if (!window->hit(hx, hy))
			{
				continue; // the cursor is not over this window; try the one behind it
			}
			// the cursor is over THIS window - it owns the drop (a drag never starts on a fully held stack, HB-0834)
			item_drop_target* target = window->as_drop_target();
			if (target != nullptr && target->can_accept_drop(payload, hx, hy))
			{
				if (!target->accept_drop(payload, hx, hy, ctx))
				{
					return drop_result::rejected;
				}
				return target->keeps_source_item() ? drop_result::referenced : drop_result::accepted;
			}
			return drop_result::rejected; // hit a window that will not take it: reject here, do not fall through behind it
		}
		return drop_result::rejected;
	}

	void dialog_manager::close_by_id(dialog_id id)
	{
		retire(id, true);
	}

	void dialog_manager::retire(dialog_id id, bool announce)
	{
		// remember the dragged position so the next open returns the window to the same spot
		if (const dialog* window = find(id); window != nullptr)
		{
			remember_placement(*window);
			if (announce)
			{
				report_placement(*window, false);
			}
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::ui_window, "window_closed", [&](journal_fields& fields)
			{
				fields.add("window", dialog_id_name(id)).add("via", window->m_closed_by_escape ? "esc" : "close");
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

	const dialog* dialog_manager::front_dialog_at(const screen_context& ctx, int x, int y) const
	{
		// route_button's order: the modal tier front to back, then - with no modal to swallow the click - the normal
		const dialog* front_modal = nullptr;
		for (const dialog_tier want : {dialog_tier::modal, dialog_tier::normal})
		{
			for (std::size_t i = m_dialogs.size(); i-- > 0;)
			{
				const dialog& window = *m_dialogs[i];
				if (window.tier() != want)
				{
					continue;
				}
				if (want == dialog_tier::modal && front_modal == nullptr)
				{
					front_modal = &window;
				}
				if (window.hits_screen_point(ctx, x, y))
				{
					return &window;
				}
			}
			if (front_modal != nullptr)
			{
				return front_modal;
			}
		}
		return nullptr;
	}

	void dialog_manager::release_focus_outside(const event& incoming, screen_context& ctx)
	{
		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return;
		}
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			int hx = 0;
			int hy = 0;
			window->cursor_local_point(ctx, hx, hy);
			if (!window->hit(hx, hy))
			{
				window->on_press_outside();
			}
		}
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

	bool dialog_manager::is_front_dismissable(dialog_id id) const
	{
		// the same walk route_escape makes: front to back, a persistent HUD widget skipped, a modal owning Escape
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			const dialog& window = *m_dialogs[k];
			if (window.tier() == dialog_tier::modal)
			{
				return false;
			}
			if (window.dismissable())
			{
				return window.id() == id;
			}
		}
		return false;
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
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
			// a window with its own art has the WHOLE panel as its grip, so it can never be stranded (and the
			// minimap's corner snap is left alone)
			return;
		}
		// clamp the band as DRAWN: at a UI scale other than 1.0 it sits on a different row than the authored one
		const rect drawn = window.local_to_screen(window.window_scale(ctx), band);
		const int overshoot = drawn.y + drawn.height - m_drag_floor;
		if (overshoot > 0)
		{
			window.set_position(window.panel().x, window.panel().y - overshoot);
		}
	}

	bool dialog_manager::keep_title_on_screen(dialog& window, screen_context& ctx) const
	{
		const rect& band = window.title_band();
		const float scale = window.window_scale(ctx);
		if (window.is_capturing() || band.height <= 0 || band.y >= window.panel().y || scale <= unit_scale)
		{
			return false; // mid-drag, not laid out, no title art above the panel, or no UI-scale overflow to undo
		}
		const rect drawn = window.local_to_screen(scale, window.frame_extent());
		if (drawn.y >= 0)
		{
			return false;
		}
		window.set_position(window.panel().x, window.panel().y - drawn.y); // a move shifts the drawn frame 1:1
		return true;
	}

	void dialog_manager::clear_all_hovers()
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			window->clear_hover();
		}
	}

	void dialog_manager::clear_covered_hovers(screen_context& ctx)
	{
		bool covered = false;
		for (std::size_t k = m_dialogs.size(); k-- > 0;) // front-to-back
		{
			dialog* window = m_dialogs[k].get();
			if (covered)
			{
				window->clear_hover();
				continue;
			}
			int hx = ctx.mouse_x;
			int hy = ctx.mouse_y;
			if (const float scale = window->window_scale(ctx); scale != unit_scale)
			{
				window->screen_to_local(scale, ctx.mouse_x, ctx.mouse_y, hx, hy);
			}
			covered = window->hit(hx, hy);
		}
	}

	void dialog_manager::fit_frame_to_view(dialog& window, screen_context& ctx) const
	{
		const std::optional<int> min_height = window.min_fit_height();
		if (!min_height.has_value() || window.is_capturing() || window.title_band().height <= 0)
		{
			return; // a window that never shrinks, mid-drag, or not laid out yet
		}
		const int view_bottom = ctx.target.ui_height();
		int floor_y = m_drag_floor == no_drag_floor ? view_bottom : m_drag_floor;
		const float scale = window.window_scale(ctx);
		const auto relayout = [&]()
		{
			rect content{};
			int tabs_top = 0;
			window.compute_layout(ctx, content, tabs_top); // the title and tab bands follow the panel
		};

		// the height: the chosen one, capped so the whole drawn frame (title and tab bands too) fits above the floor;
		// a window scales uniformly, so the frame's drawn height is its local height times the scale
		const int chosen = window.remembered_size().height;
		const int bands = window.frame_extent().height - window.panel().height;
		const auto fitting_above = [&](int bottom_y)
		{
			return static_cast<int>(std::floor(static_cast<float>(bottom_y) / scale)) - bands;
		};
		int fitting = fitting_above(floor_y);
		window.m_fit_covers_bar = *min_height > fitting && m_drag_floor != no_drag_floor;
		if (*min_height > fitting)
		{
			// even the minimum cannot clear the action bar: fit the whole view instead, the window drawing over the bar
			// and taking its presses there (windows_cover_bar)
			floor_y = view_bottom;
			fitting = fitting_above(floor_y);
		}
		const int target = std::max(*min_height, std::min(chosen, fitting));
		if (target < chosen && !window.m_uncorrected_size.has_value())
		{
			window.m_uncorrected_size = size_px{window.panel().width, chosen}; // not what the user chose
		}
		else if (target >= chosen)
		{
			window.m_uncorrected_size.reset(); // room again: back at the chosen size
		}
		if (target != window.panel().height)
		{
			window.set_size(window.panel().width, target);
			window.on_resized(ctx);
			relayout();
		}

		// the place: a window that fits on its own stays where the player left it; a resizable or cut one sits wholly
		// between the view's top and the floor (the title wins when even the minimum cannot fit)
		if (!window.resizable() && !window.m_uncorrected_size.has_value())
		{
			return;
		}
		const rect drawn = window.local_to_screen(scale, window.frame_extent());
		int shift = std::min(0, floor_y - (drawn.y + drawn.height));
		shift = std::max(shift, -drawn.y); // a move shifts the drawn frame 1:1
		if (shift != 0)
		{
			window.set_position(window.panel().x, window.panel().y + shift);
			relayout();
		}
	}

	bool dialog_manager::any_capturing() const
	{
		// the const twin of topmost_capturing(): the caller only needs to know THAT a window owns the mouse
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
				remember_placement(*window);
				report_placement(*window, false);
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::ui_window, "window_closed", [&](journal_fields& fields)
				{
					fields.add("window", dialog_id_name(window->id()))
						.add("via", window->m_closed_by_escape ? "esc" : "dismissed");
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

	// (see .claude/design/decisions/dialog-base-and-routing.md)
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
			return route_wheel(incoming, ctx, modal);
		case event_type::mouse_move:
			return route_move(incoming, ctx, modal);
		case event_type::key_down:
			return incoming.key == key_code::escape ? route_escape(incoming, ctx, modal)
			                                        : route_to_top(incoming, ctx, modal);
		case event_type::key_up:
		case event_type::text_input:
			return route_to_top(incoming, ctx, modal);
		case event_type::mouse_button_down:
		case event_type::mouse_button_up:
			return route_button(incoming, ctx, modal);
		default:
			return false;
		}
	}

	bool dialog_manager::route_wheel(const event& incoming, screen_context& ctx, bool modal)
	{
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			dialog* window = m_dialogs[k].get();
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue;
			}
			int hx = 0;
			int hy = 0;
			window->cursor_local_point(ctx, hx, hy);
			if (window->hit(hx, hy))
			{
				return window->handle_event(incoming, ctx);
			}
		}
		return modal;
	}

	bool dialog_manager::route_move(const event& incoming, screen_context& ctx, bool modal)
	{
		bool over = false;
		bool occluded = false; // once a window UNDER the cursor claims the hover, windows behind it get none
		for (std::size_t k = m_dialogs.size(); k-- > 0;) // front-to-back
		{
			dialog* window = m_dialogs[k].get();
			if (modal && window->tier() != dialog_tier::modal)
			{
				window->clear_hover(); // HB-0627: a modal owns the pointer; the windows beneath it see no hover
				continue;
			}
			int hx = incoming.x;
			int hy = incoming.y;
			if (const float scale = window->window_scale(ctx); scale != 1.0f)
			{
				window->screen_to_local(scale, incoming.x, incoming.y, hx, hy);
			}
			// a window in front already has the cursor: this one must not light a hover through it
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

	bool dialog_manager::route_escape(const event& incoming, screen_context& ctx, bool modal)
	{
		// Escape cancels a live item drag first, else closes the top-most window (one per press); with none open
		// it returns false so the screen's own cancels see it (see .claude/design/decisions/in-game-screen.md)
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
#ifdef DEF_CLAUDE_TESTING
			window->m_closed_by_escape = true; // window_closed reports who asked; undone below if it stays open
#endif
			if (window->tier() == dialog_tier::modal)
			{
				window->handle_event(incoming, ctx); // a modal owns Escape (it may revert); never leak it
#ifdef DEF_CLAUDE_TESTING
				window->m_closed_by_escape = window->wants_close();
#endif
				return true;
			}
			if (!window->dismissable())
			{
#ifdef DEF_CLAUDE_TESTING
				window->m_closed_by_escape = false;
#endif
				continue; // a persistent HUD widget (the minimap) never closes on Escape
			}
			if (window->m_pages_built && window->page_is_capturing())
			{
				// a page capturing the keyboard (a hotkey being rebound, HB-0633) takes Escape as its cancel
#ifdef DEF_CLAUDE_TESTING
				window->m_closed_by_escape = false;
#endif
				return window->handle_event(incoming, ctx);
			}
			window->dismiss(); // dismiss the top-most dismissable dialog (most close now)
#ifdef DEF_CLAUDE_TESTING
			window->m_closed_by_escape = window->wants_close();
#endif
			return true;
		}
		return modal;
	}

	bool dialog_manager::route_to_top(const event& incoming, screen_context& ctx, bool modal)
	{
		// keys and typed text go to the top-most eligible window; one with no field returns false, a modal still
		// swallows it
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
	}

	bool dialog_manager::route_release_to_all(const event& incoming, screen_context& ctx, bool modal)
	{
		// a release reaches every window (top first), so a control armed in one window lets go even when the release
		// lands over another; whichever window's control owned the press consumes it
		// the stack is snapshotted, since a release's action may open or close windows; one closed meanwhile is skipped
		std::vector<dialog*> windows;
		windows.reserve(m_dialogs.size());
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			windows.push_back(m_dialogs[k].get());
		}
		bool consumed = false;
		for (dialog* window : windows)
		{
			const bool still_open = std::ranges::any_of(m_dialogs, [window](const std::unique_ptr<dialog>& open)
			                                            { return open.get() == window; });
			if (!still_open || (modal && window->tier() != dialog_tier::modal))
			{
				continue;
			}
			consumed = window->handle_event(incoming, ctx) || consumed;
		}
		return consumed || modal; // a modal swallows clicks even outside its panel
	}

	bool dialog_manager::route_button(const event& incoming, screen_context& ctx, bool modal)
	{
		if (incoming.type == event_type::mouse_button_up)
		{
			return route_release_to_all(incoming, ctx, modal);
		}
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
				// raise the clicked window UNLESS its handler changed the stack (opened another window, which
				// fronts itself); size AND front are both checked, so a same-size re-open keeps its focus too
				if (incoming.type == event_type::mouse_button_down && m_dialogs.size() == size_before &&
				    m_dialogs.back().get() == top_before)
				{
					raise(k);
				}
				return true;
			}
		}
		// HB-0618: a press on a window's frame is the window layer's even when nothing in it took the press, so the
		// world never sees the press, its hold (hold-to-walk) or its release
		return modal || press_on_any_frame(incoming, ctx);
	}

	bool dialog_manager::press_on_any_frame(const event& press, const screen_context& ctx) const
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			int local_x = 0;
			int local_y = 0;
			window->screen_point_local(ctx, press.x, press.y, local_x, local_y);
			if (window->hit(local_x, local_y))
			{
				return true;
			}
		}
		return false;
	}

	void dialog_manager::update(double step_seconds, screen_context& ctx)
	{
		m_ctx = &ctx; // so a dialog opened during update (e.g. the minimap reconcile, a spawned child) pre-places
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			window->update(step_seconds);
			if (window->m_geometry_dirty && !window->is_capturing())
			{
				window->m_geometry_dirty = false;
				report_placement(*window, true); // a drag or a resize just ended: report where it settled
			}
			window->set_dock_floor(m_drag_floor == no_drag_floor ? dialog_view_height : m_drag_floor);
			keep_grip_reachable(*window, ctx); // no window may settle with its grip under the action bar
			fit_frame_to_view(*window, ctx);   // HB-0626: a window that can shrink fits the view, tabs and footer too
			// LAST, the fallback for a window that cannot fit: its title wins over its foot (above 1.0 UI scale only)
			if (keep_title_on_screen(*window, ctx))
			{
				report_placement(*window, true); // the corrected place is the one saved, not the clipped one
			}
		}
		clear_covered_hovers(ctx);
		// a closed window lets go of the bag items it held (HB-0834)
		if (!m_broker.reservations().empty())
		{
			m_broker.reservations().release_closed([this](dialog_id owner) { return find(owner) != nullptr; });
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
		// a modal that appeared this frame strands a live drag (only the modal gets events now), so cancel it here
		if (has_modal() && m_broker.active())
		{
			m_broker.cancel();
		}
	}

	void dialog_manager::render_window_scaled(renderer& target, screen_context& ctx, dialog& window)
	{
		int pivot_x = 0;
		int pivot_y = 0;
		window.panel_pivot(pivot_x, pivot_y);
		target.push_scale_about(window.window_scale(ctx), pivot_x, pivot_y);
#ifdef DEF_CLAUDE_TESTING
		window.m_agent_drawn.drawn.clear();
		const agent_kit_scope capture(window.m_agent_drawn);
#endif
		window.render(target, ctx);
		target.pop_scale();
	}

	void dialog_manager::render_overlay_scaled(renderer& target, screen_context& ctx, dialog& window)
	{
		// HB-0872: tooltips follow the UI scale, so the pass takes the kit's scope rather than the window's scale
		const tooltip_style::scope tip(target, ctx);
		window.render_cursor_overlay(target, ctx, tip);
	}

	bool dialog_manager::windows_cover_bar(const screen_context& ctx) const
	{
		if (m_drag_floor == no_drag_floor)
		{
			return false; // no action bar on this screen
		}
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			// a window that ignores the UI scale (the big map) is full-screen by design and stays under the bar
			if (window->tier() != dialog_tier::normal || !window->scales_with_ui_scale())
			{
				continue;
			}
			// the space above the bar runs from the view's top to the drag floor
			const rect drawn = window->local_to_screen(window->window_scale(ctx), window->frame_extent());
			// the fit fallback's choice is read, not re-derived: a frame sized to the whole view can round to the floor
			if (window->m_fit_covers_bar || drawn.height > m_drag_floor)
			{
				return true;
			}
		}
		return false;
	}

	bool dialog_manager::covers_bar_at_cursor(screen_context& ctx) const
	{
		return windows_cover_bar(ctx) && point_over_any_open_window(ctx);
	}

	void dialog_manager::render_under_hud(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		if (dims_world())
		{
			target.fill_output(world_block_veil); // dim the world behind a full-screen window; the HUD draws over this
		}
		const bool over_bar = windows_cover_bar(ctx);
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			prime(*window, ctx); // place a dialog opened before any pass set m_ctx, before its first draw
			if (window->tier() == dialog_tier::normal && !over_bar)
			{
				render_window_scaled(target, ctx, *window);
			}
		}
	}

	void dialog_manager::render_over_bar(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		if (!windows_cover_bar(ctx))
		{
			return;
		}
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->tier() == dialog_tier::normal)
			{
				render_window_scaled(target, ctx, *window);
			}
		}
	}

	// (see .claude/design/decisions/dialog-base-and-routing.md)
	void dialog_manager::render_tooltip_overlay(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		// drawn LAST, above the HUD; at most one window holds a hover (the occlusion rule), and under a modal only
		// the modal's overlay draws. Each is wrapped in the tooltip scope: the UI scale, about the cursor.
		const bool modal = has_modal();
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue;
			}
			prime(*window, ctx);
			render_overlay_scaled(target, ctx, *window);
		}
	}

	void dialog_manager::render_over_hud(renderer& target, screen_context& ctx)
	{
		m_ctx = &ctx;
		if (!has_modal())
		{
			return;
		}
		// the ENTIRE output, so widescreen's world-fill sides dim too; the front-most modal may bring its own scrim
		std::optional<color> backdrop;
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			if (m_dialogs[k]->tier() == dialog_tier::modal)
			{
				backdrop = m_dialogs[k]->modal_backdrop();
				break;
			}
		}
		target.fill_output(backdrop.value_or(modal_veil));
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			prime(*window, ctx); // place a modal (e.g. the entering popup) shown via this pass alone, before drawing
			if (window->tier() == dialog_tier::modal)
			{
				render_window_scaled(target, ctx, *window);
			}
		}
	}

	// used by the veil in every build, so it must stay outside DEF_CLAUDE_TESTING
	bool dialog_manager::dims_world() const
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->blocks_world_input() && window->dims_world())
			{
				return true;
			}
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> dialog_manager::agent_widgets(screen_context& ctx)
	{
		m_ctx = &ctx;
		std::vector<agent_widget> out;
		// click hit-test order: the modal tier swallows everything so it comes first, then the normal tier, each
		// front to back (the vector's BACK is the front of the screen)
		for (const dialog_tier want : {dialog_tier::modal, dialog_tier::normal})
		{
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
		for (agent_widget& widget : out)
		{
			const std::string front = agent_front_owner_at(ctx, widget.bounds.x + widget.bounds.width / 2,
			                                               widget.bounds.y + widget.bounds.height / 2);
			if (!front.empty() && front != widget.owner)
			{
				widget.covered_by = front;
			}
		}
		return out;
	}

	std::string dialog_manager::agent_front_owner_at(const screen_context& ctx, int x, int y) const
	{
		const dialog* front = front_dialog_at(ctx, x, y);
		return front != nullptr ? front->agent_owner() : std::string{};
	}

	const dialog* dialog_manager::agent_world_blocker() const
	{
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			if (window->blocks_world_input())
			{
				return window.get();
			}
		}
		return nullptr;
	}

	std::vector<std::string> dialog_manager::agent_close_windows(std::string_view name)
	{
		std::vector<dialog_id> targets;
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			const bool named = name == close_target::all || dialog_id_name(window->id()) == name;
			if (named && window->id() != dialog_id::minimap && window->can_close())
			{
				targets.push_back(window->id());
			}
		}
		std::vector<std::string> closed;
		for (const dialog_id id : targets)
		{
			closed.emplace_back(dialog_id_name(id));
			close_by_id(id);
		}
		return closed;
	}

	std::vector<dialog_manager::agent_window> dialog_manager::agent_open_windows(const screen_context& ctx) const
	{
		std::vector<agent_window> out;
		out.reserve(m_dialogs.size());
		for (const std::unique_ptr<dialog>& window : m_dialogs)
		{
			agent_window entry;
			entry.name = std::string(dialog_id_name(window->id()));
			entry.modal = window->tier() == dialog_tier::modal;
			entry.bounds = window->local_to_screen(window->window_scale(ctx), window->frame_extent());
			out.push_back(std::move(entry));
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
		set_size(panel_width, panel_height); // the manager seats it on the window centre before its first draw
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

	void confirm_dialog::on_open(screen_context& ctx)
	{
		const int content_w = content_width_for(panel_width, ctx);
		font& body = ctx.dialog_font_regular;
		// the same faces render_contents lays the message out with, so the measure is the drawn block
		const rich_text::block& laid =
			m_body.layout(m_message, {}, rich_text::all_syntax,
			              rich_text::faces{body, nullptr, nullptr, nullptr, 1.0f, line_row_gap}, content_w);
		const int button_h = m_keep.frame_size().height;
		m_content_h = content_top_margin + laid.height + countdown_top_gap + body.get_line_height() +
		              countdown_to_button_gap + button_h + btn_bottom_margin;
		set_content_size(content_w, m_content_h, ctx);
	}

	int confirm_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h;
	}

	void confirm_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
	{
		const int by = area.y + area.height - m_keep.frame_size().height - btn_bottom_margin;
		kit_button::place_centred_pair(m_keep, m_revert, area, by);
	}

	void confirm_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		int y = area.y + content_top_margin;
		y += rich_text::draw_centred(target, m_body, m_message, {}, rich_text::all_syntax, body, line_row_gap, area.x,
		                             area.width, y, ui_colors::panel_body);
		// one authored sentence with a {} placeholder, so a translation can put the number where its grammar wants
		const std::array<std::string, 1> seconds{std::to_string(static_cast<int>(std::ceil(m_remaining)))};
		rich_text::draw_centred(target, m_countdown, lang::get("settings.confirm_revert_countdown"), seconds,
		                        rich_text::all_syntax, body, 0, area.x, area.width, y + countdown_top_gap,
		                        ui_colors::gold_label);

		// Keep is the action the popup asks for (bold); Revert backs out
		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_keep.render(target, buttons, ctx.dialog_button_faces(), lang::get("settings.confirm_keep"));
		m_revert.render(target, buttons, ctx.dialog_button_faces(), lang::get("settings.confirm_revert"));
	}

	bool confirm_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& ctx)
	{
		bool activated = false;
		if (m_keep.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				answer(true);
			}
			return true;
		}
		if (m_revert.handle_event(incoming, ctx.audio, activated))
		{
			if (activated)
			{
				answer(false);
			}
			return true;
		}
		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			ctx.audio.play_ui_click();
			answer(false); // Escape is Revert, the safe way out of a risky change
			return true;
		}
		return false;
	}

	void confirm_dialog::cancel_page_press()
	{
		m_keep.cancel_press();
		m_revert.cancel_press();
	}

	void confirm_dialog::answer(bool keep)
	{
		const std::function<void()>& action = keep ? m_on_keep : m_on_revert;
		if (action)
		{
			action();
		}
		m_remaining = 0.0; // answered: the countdown must not fire the revert as well
		request_close();
	}

#ifdef DEF_CLAUDE_TESTING
	void confirm_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		static_cast<void>(ctx);
		// the same lang ids render_contents draws, so the reported label is localized exactly as it appears
		add_widget(out, "keep", widget_kind::button, lang::get("settings.confirm_keep"), m_keep.bounds());
		add_widget(out, "revert", widget_kind::button, lang::get("settings.confirm_revert"), m_revert.bounds());
	}
#endif

} // namespace hb::client
