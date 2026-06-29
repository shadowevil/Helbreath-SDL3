#include "dialog.h"

#include "asset_ids.h"
#include "content_box.h"
#include "font.h"
#include "graphics_settings.h"
#include "screen.h"
#include "sprite.h"
#include "ui_colors.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

namespace hb::client
{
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

// The live UI scale applied to the in-game dialog windows (clamped defensively; load already clamps).
// 1.0 = no scaling. Scales the dialog windows only, not the action bar / HUD / menus.
float dialog_ui_scale(const screen_context& ctx)
{
	return std::clamp(ctx.graphics.ui_scale, min_ui_scale, max_ui_scale);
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
	// cursor-anchored overlays (e.g. an item tooltip) draw at 1:1 OUTSIDE the scale so they sit at the mouse,
	// not scaled about the panel centre - mirroring how the inventory panel draws its tooltip unscaled.
	window.render_unscaled_overlay(target, ctx);
}

bool is_mouse_event(const event& incoming)
{
	switch (incoming.type)
	{
	case event_type::mouse_move:
	case event_type::mouse_button_down:
	case event_type::mouse_button_up:
	case event_type::mouse_wheel:
		return true;
	default:
		return false;
	}
}

} // namespace

// ---------------------------------------------------------------------- dialog

dialog::dialog(std::string id, std::string title, dialog_tier tier)
	: m_id(std::move(id)), m_title(std::move(title)), m_tier(tier)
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
	return m_dragging || (m_pages_built && page_has_open_popup(active_page()));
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

void dialog::render(renderer& target, screen_context& ctx)
{
	ensure_pages();
	sprite& kit = ctx.ui_widgets[ui_widgets::content_box];

	rect content_area;
	int tabs_top = 0;
	compute_layout(ctx, content_area, tabs_top);

	const int header = header_kind();
	content_box_style style{};
	style.thick_frame = true;
	style.header = header;
	style.show_label = header == 2; // only the bar header carries the 3-slice title plate
	style.bottom_ornament = false;
	style.close_button = true;
	style.close_disabled = !can_close();
	style.close_state = can_close() ? m_close_state : 0;
	style.defer_close_draw = true; // drawn after the scroll view below, so the scrollbar passes behind it
	draw_content_box(target, kit, m_panel, style);
	if (!m_title.empty())
	{
		// the modern TTF (rebaked at the dialog scale), not the old calligraphic sprite font
		font& title_font = ctx.dialog_font_bold;
		if (header == 1)
		{
			draw_content_box_header1_title(target, kit, m_panel, title_font, m_title);
		}
		else
		{
			draw_content_box_title(target, kit, m_panel, title_font, m_title);
		}
	}

	const int page = active_page();
	const int footer_h = page_footer_height(page);
	const rect footer_area{content_area.x, content_area.y + content_area.height - footer_h, content_area.width,
	                       footer_h};
	const rect scroll_viewport{content_area.x, content_area.y, content_area.width,
	                           content_area.height - footer_h};

	scroll_view& sv = m_page_scroll[static_cast<std::size_t>(page)];
	sv.set_viewport(scroll_viewport);
	sv.set_content_height(page_content_height(page));
	const int top_y = sv.content_rect().y - sv.scroll_offset();
	layout_page(page, sv.content_rect(), top_y, ctx);

	sv.begin(target);
	render_page(target, page, sv.content_rect(), ctx);
	sv.end(target, kit);

	if (footer_h > 0)
	{
		render_page_footer(target, page, footer_area, ctx);
	}

	if (!m_tabs.empty())
	{
		m_tabs.layout(m_panel.x + tab_left_inset, tabs_top, ctx.dialog_font_label, kit); // tabs hang from the left
		m_tabs.render(target, kit, ctx.dialog_font_label);
	}

	// the close button draws after the scroll view + tabs so the scrollbar (and content) pass BEHIND it,
	// but before the dropdown overlay so an open popup still sits on top
	draw_content_box_close_button(target, kit, m_panel, style);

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
			return true;
		}
		return true; // swallow everything else mid-drag
	}

	// the window may be rendered at the user's UI scale (about its panel centre); map the cursor back into
	// the dialog's native, unscaled space so every hit-test below runs against the real (1.0) layout rects.
	event incoming = incoming_raw;
	if (const float scale = dialog_ui_scale(ctx); scale != 1.0f && is_mouse_event(incoming_raw))
	{
		dialog_local_point(m_panel, scale, incoming_raw.x, incoming_raw.y, incoming.x, incoming.y);
	}

	const int page = active_page();
	rect content_area;
	int tabs_top = 0;
	compute_layout(ctx, content_area, tabs_top);
	const int footer_h = page_footer_height(page);
	const rect footer_area{content_area.x, content_area.y + content_area.height - footer_h, content_area.width,
	                       footer_h};
	const rect scroll_viewport{content_area.x, content_area.y, content_area.width,
	                           content_area.height - footer_h};
	scroll_view& sv = m_page_scroll[static_cast<std::size_t>(page)];
	sv.set_viewport(scroll_viewport);
	sv.set_content_height(page_content_height(page));
	const int top_y = sv.content_rect().y - sv.scroll_offset();
	layout_page(page, sv.content_rect(), top_y, ctx);
	if (!m_tabs.empty())
	{
		m_tabs.layout(m_panel.x + tab_left_inset, tabs_top, ctx.dialog_font_label, kit);
	}

	// an open popup (a dropdown list escaping the scroll viewport) gets first refusal
	if (page_has_open_popup(page) && handle_page_event(incoming, page, ctx))
	{
		return true;
	}

	switch (incoming.type)
	{
	case event_type::mouse_wheel:
		// the page scroll gets first crack; if the page does not scroll (a window with its OWN nested scroll
		// region instead), fall through to the page handler so that region can take the wheel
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
		// the footer band is opaque: don't hover the scrolled controls hidden behind it
		if (!(footer_h > 0 && footer_area.contains(incoming.x, incoming.y)))
		{
			sv.handle_event(incoming);
			handle_page_event(incoming, page, ctx);
		}
		if (footer_h > 0)
		{
			handle_page_footer_event(incoming, page, footer_area, ctx);
		}
		return false; // never block other dialogs' hover updates
	case event_type::mouse_button_down:
	{
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		if (can_close() && content_box_close_rect(kit, m_panel).contains(incoming.x, incoming.y))
		{
			request_close();
			return true;
		}
		if (m_tabs.handle_event(incoming)) // the tabs hang below the panel
		{
			return true;
		}
		if (footer_h > 0 && footer_area.contains(incoming.x, incoming.y))
		{
			handle_page_footer_event(incoming, page, footer_area, ctx);
			return true; // the footer band is opaque: it blocks clicks from the scrolled controls behind it
		}
		if (m_panel.contains(incoming.x, incoming.y) &&
		    (sv.handle_event(incoming) || handle_page_event(incoming, page, ctx)))
		{
			return true;
		}
		if (m_title_band.contains(incoming.x, incoming.y)) // the header band + top border = the title bar
		{
			m_dragging = true;
			// capture the grab offset in RAW screen space so the drag tracks the cursor 1:1 (see the
			// mid-drag block); the title hit-test just above is in mapped space, this offset is raw.
			m_drag_dx = incoming_raw.x - m_panel.x;
			m_drag_dy = incoming_raw.y - m_panel.y;
			return true;
		}
		return m_panel.contains(incoming.x, incoming.y); // consume clicks inside the panel body
	}
	case event_type::mouse_button_up:
		if (footer_h > 0 && footer_area.contains(incoming.x, incoming.y))
		{
			return true; // block the release from the controls hidden behind the footer band
		}
		if (sv.handle_event(incoming) || handle_page_event(incoming, page, ctx))
		{
			return true;
		}
		return false;
	case event_type::key_down:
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

// ------------------------------------------------------------- policy classes

notification_dialog::notification_dialog(std::string id, std::string title)
	: dialog(std::move(id), std::move(title), dialog_tier::modal)
{
}

conditional_close_dialog::conditional_close_dialog(std::string id, std::string title, dialog_tier tier,
                                                   std::function<bool()> can_close_when)
	: dialog(std::move(id), std::move(title), tier), m_can_close_when(std::move(can_close_when))
{
}

bool conditional_close_dialog::can_close() const
{
	return m_can_close_when ? m_can_close_when() : true;
}

// ------------------------------------------------------------- dialog_manager

void dialog_manager::open(std::unique_ptr<dialog> window)
{
	close_by_id(window->id()); // re-opening brings a fresh instance to the front
	m_dialogs.push_back(std::move(window));
}

void dialog_manager::close_by_id(const std::string& id)
{
	std::erase_if(m_dialogs, [&id](const std::unique_ptr<dialog>& window) { return window->id() == id; });
}

dialog* dialog_manager::find(const std::string& id)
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

void dialog_manager::raise(std::size_t index)
{
	std::unique_ptr<dialog> window = std::move(m_dialogs[index]);
	m_dialogs.erase(m_dialogs.begin() + static_cast<std::ptrdiff_t>(index));
	m_dialogs.push_back(std::move(window));
}

void dialog_manager::reap()
{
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
			if (const float scale = dialog_ui_scale(ctx); scale != 1.0f)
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
		const float scale = dialog_ui_scale(ctx);
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			dialog* window = m_dialogs[k].get();
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue;
			}
			window->handle_event(incoming, ctx); // RAW; the dialog maps internally + keeps raw for drag
			int hx = incoming.x;
			int hy = incoming.y;
			if (scale != 1.0f)
			{
				dialog_local_point(window->panel(), scale, incoming.x, incoming.y, hx, hy);
			}
			if (window->hit(hx, hy))
			{
				over = true;
			}
		}
		return modal || over;
	}
	case event_type::key_down:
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
		for (std::size_t k = m_dialogs.size(); k-- > 0;)
		{
			dialog* window = m_dialogs[k].get();
			if (modal && window->tier() != dialog_tier::modal)
			{
				continue;
			}
			if (window->handle_event(incoming, ctx))
			{
				if (incoming.type == event_type::mouse_button_down)
				{
					raise(k);
				}
				return true;
			}
		}
		return modal; // a modal swallows clicks even outside its panel
	default:
		return false;
	}
}

void dialog_manager::update(double step_seconds)
{
	for (const std::unique_ptr<dialog>& window : m_dialogs)
	{
		window->update(step_seconds);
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
		open(std::move(child));
	}
	reap();
}

void dialog_manager::render_under_hud(renderer& target, screen_context& ctx)
{
	const float scale = dialog_ui_scale(ctx);
	for (const std::unique_ptr<dialog>& window : m_dialogs)
	{
		if (window->tier() == dialog_tier::normal)
		{
			render_window_scaled(target, ctx, *window, scale);
		}
	}
}

void dialog_manager::render_over_hud(renderer& target, screen_context& ctx)
{
	if (!has_modal())
	{
		return;
	}
	target.fill_output(modal_veil); // dims the ENTIRE window - the full output, so widescreen's world-fill sides dim too (not just the 4:3 view)
	const float scale = dialog_ui_scale(ctx);
	for (const std::unique_ptr<dialog>& window : m_dialogs)
	{
		if (window->tier() == dialog_tier::modal)
		{
			render_window_scaled(target, ctx, *window, scale);
		}
	}
}

// ---------------------------------------------------------------- confirm_dialog

confirm_dialog::confirm_dialog(std::string id, std::string title, std::string message, double revert_seconds,
                               std::function<void()> on_keep, std::function<void()> on_revert)
	: notification_dialog(std::move(id), std::move(title)), m_message(std::move(message)),
	  m_remaining(revert_seconds), m_on_keep(std::move(on_keep)), m_on_revert(std::move(on_revert))
{
	set_size(300, 150);
	center_in(640, 480);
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
	return 100; // small fixed content (message + countdown + buttons), never scrolls
}

void confirm_dialog::layout_page(int /*page*/, const rect& area, int /*top_y*/, screen_context& /*ctx*/)
{
	constexpr int btn_w = 74; // kit_btn_l
	constexpr int btn_h = 17;
	constexpr int gap = 12;
	const int by = area.y + area.height - btn_h - 4;
	const int bx = area.x + (area.width - (btn_w * 2 + gap)) / 2;
	m_keep_rect = rect{bx, by, btn_w, btn_h};
	m_revert_rect = rect{bx + btn_w + gap, by, btn_w, btn_h};
}

void confirm_dialog::render_page(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
{
	font& body = ctx.dialog_font_regular;
	int y = area.y + 4;
	for (const std::string& line : body.wrap_text(m_message, area.width))
	{
		body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
		y += body.get_line_height() + 2;
	}
	const int seconds = static_cast<int>(std::ceil(m_remaining));
	body.draw_text_centered(target, std::format("Reverting in {}s", seconds), area.x, area.width, y + 4,
	                        ui_colors::gold_label);

	sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
	draw_kit_button(target, buttons, ctx.dialog_font_label, m_keep_rect, "Keep", ui_widgets::kit_btn_l_normal,
	                m_keep_hover, false);
	draw_kit_button(target, buttons, ctx.dialog_font_label, m_revert_rect, "Revert", ui_widgets::kit_btn_l_normal,
	                m_revert_hover, false);
}

bool confirm_dialog::handle_page_event(const event& incoming, int /*page*/, screen_context& /*ctx*/)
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
			if (m_on_keep)
			{
				m_on_keep();
			}
			request_close();
			return true;
		}
		if (m_revert_rect.contains(incoming.x, incoming.y))
		{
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

} // namespace hb::client
