#include "spell_book_dialog.h"

#include "asset_ids.h"   // ui_widgets frames (the kit buttons)
#include "content_box.h" // draw_kit_button
#include "renderer.h"
#include "screen.h" // screen_context
#include "sound_manager.h"
#include "ui_colors.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
namespace
{

constexpr int row_height = 16;     // one name per row
constexpr int content_width = 230; // panel content width (widest id fits)
constexpr int visible_rows = 16;   // list rows shown before it scrolls
constexpr int text_pad_x = 6;

constexpr color row_hover{255, 255, 255, 38};    // faint wash under the hovered row
constexpr color row_selected{120, 180, 255, 74}; // the armed row stays lit

// The footer holds two button rows: the four blend buttons up top (Effects tab only), Clear centered below.
// Sizes are the kit_btn_xs baked art (44x17); the band is measured from them so it never guesses.
constexpr int kit_btn_w = 44;
constexpr int kit_btn_h = 17;
constexpr int btn_gap = 4;
constexpr int footer_pad = 3;
constexpr int footer_height = footer_pad * 2 + kit_btn_h * 2 + btn_gap;

constexpr color footer_separator{90, 78, 60, 180}; // the thin rule above the band

// Labels indexed by footer_button (clear, default, add, alpha, none).
constexpr std::array<std::string_view, 5> button_labels{"Clear", "Def", "Add", "Alpha", "None"};

} // namespace

spell_book_dialog::spell_book_dialog(std::vector<std::string> effect_ids, std::vector<std::string> spell_ids,
                                     std::vector<std::string> spell_names, spell_book_callbacks callbacks)
	: dialog(dialog_id::spell_book, std::string("Spells"), dialog_tier::normal),
	  m_effect_ids(std::move(effect_ids)),
	  m_spell_ids(std::move(spell_ids)),
	  m_spell_names(std::move(spell_names)),
	  m_callbacks(std::move(callbacks))
{
	set_size(260, 340); // placeholder; on_open fits the panel to its content
	center_in(640, 480);
}

void spell_book_dialog::on_open(screen_context& ctx)
{
	// the list shows visible_rows above the fixed footer band (both tabs share the content area)
	set_content_size(content_width, visible_rows * row_height + footer_height, ctx);
	center_in(ctx.target.ui_width(), 480);
}

void spell_book_dialog::clear_hover()
{
	m_hover_row = -1;
	m_hover_button = -1;
}

void spell_book_dialog::clear_selection()
{
	m_selected_row[effects_page] = -1;
	m_selected_row[magic_page] = -1;
}

std::vector<std::string> spell_book_dialog::tab_labels() const
{
	return {"Effects", "Magic"};
}

const std::vector<std::string>& spell_book_dialog::page_items(int page) const
{
	return page == magic_page ? m_spell_names : m_effect_ids;
}

int spell_book_dialog::page_content_height(int page) const
{
	return static_cast<int>(page_items(page).size()) * row_height;
}

void spell_book_dialog::layout_page(int /*page*/, const rect& area, int top_y, screen_context& /*ctx*/)
{
	m_area = area; // the scroll viewport (the base already carves the footer out of it)
	m_top_y = top_y;
}

void spell_book_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
{
	font& body = ctx.dialog_font_regular;
	const std::vector<std::string>& items = page_items(page);
	for (std::size_t i = 0; i < items.size(); ++i)
	{
		const int row_y = m_top_y + static_cast<int>(i) * row_height;
		if (row_y + row_height < area.y || row_y > area.y + area.height)
		{
			continue; // scrolled out of the viewport
		}
		const rect row{area.x, row_y, area.width, row_height};
		if (static_cast<int>(i) == m_selected_row[page])
		{
			target.fill_rect(row, row_selected);
		}
		else if (static_cast<int>(i) == m_hover_row)
		{
			target.fill_rect(row, row_hover);
		}
		const int text_y = row_y + (row_height - body.get_line_height()) / 2;
		body.draw_text(target, items[i], area.x + text_pad_x, text_y, ui_colors::panel_body);
	}
}

bool spell_book_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
{
	const std::vector<std::string>& items = page_items(page);
	if (incoming.type == event_type::mouse_move)
	{
		m_hover_row = -1;
		if (m_area.contains(incoming.x, incoming.y))
		{
			const int row = (incoming.y - m_top_y) / row_height;
			if (row >= 0 && row < static_cast<int>(items.size()))
			{
				m_hover_row = row;
			}
		}
		return false;
	}
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left
	    && m_area.contains(incoming.x, incoming.y))
	{
		const int row = (incoming.y - m_top_y) / row_height;
		if (row >= 0 && row < static_cast<int>(items.size()))
		{
			// arming one tab disarms the other (mirrors the screen's mutually-exclusive armed state)
			m_selected_row[page] = row;
			m_selected_row[page == magic_page ? effects_page : magic_page] = -1;
			ctx.audio.play_ui_click();
			if (page == magic_page)
			{
				if (m_callbacks.on_select_spell)
				{
					m_callbacks.on_select_spell(m_spell_ids[static_cast<std::size_t>(row)]);
				}
			}
			else if (m_callbacks.on_select_effect)
			{
				m_callbacks.on_select_effect(m_effect_ids[static_cast<std::size_t>(row)]);
			}
			return true;
		}
	}
	return false;
}

int spell_book_dialog::page_footer_height(int /*page*/) const
{
	return footer_height;
}

void spell_book_dialog::layout_footer_buttons(const rect& footer)
{
	const int row1_y = footer.y + footer_pad;
	const int row2_y = row1_y + kit_btn_h + btn_gap;
	// row 1: the four blend buttons, centered as a group
	const int blend_span = 4 * kit_btn_w + 3 * btn_gap;
	const int blend_x0 = footer.x + (footer.width - blend_span) / 2;
	const int stride = kit_btn_w + btn_gap;
	m_button_rects[static_cast<int>(footer_button::blend_default)] = rect{blend_x0, row1_y, kit_btn_w, kit_btn_h};
	m_button_rects[static_cast<int>(footer_button::blend_add)] = rect{blend_x0 + stride, row1_y, kit_btn_w, kit_btn_h};
	m_button_rects[static_cast<int>(footer_button::blend_alpha)] =
		rect{blend_x0 + 2 * stride, row1_y, kit_btn_w, kit_btn_h};
	m_button_rects[static_cast<int>(footer_button::blend_none)] =
		rect{blend_x0 + 3 * stride, row1_y, kit_btn_w, kit_btn_h};
	// row 2: Clear, centered on its own
	m_button_rects[static_cast<int>(footer_button::clear)] =
		rect{footer.x + (footer.width - kit_btn_w) / 2, row2_y, kit_btn_w, kit_btn_h};
}

bool spell_book_dialog::button_is_lit(footer_button which) const
{
	switch (which)
	{
	case footer_button::clear:
		return m_selected_row[effects_page] >= 0 || m_selected_row[magic_page] >= 0; // something is armed
	case footer_button::blend_default:
		return !m_blend.has_value();
	case footer_button::blend_add:
		return m_blend == effect_player::blend_mode::additive;
	case footer_button::blend_alpha:
		return m_blend == effect_player::blend_mode::alpha;
	case footer_button::blend_none:
		return m_blend == effect_player::blend_mode::none;
	default:
		return false;
	}
}

void spell_book_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
{
	target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, footer_separator);
	layout_footer_buttons(footer);
	sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
	for (int i = 0; i < static_cast<int>(button_labels.size()); ++i)
	{
		const auto which = static_cast<footer_button>(i);
		// the blend buttons are effect-preview only; the Magic tab shows just Clear
		if (page == magic_page && which != footer_button::clear)
		{
			continue;
		}
		draw_kit_button(target, buttons, ctx.dialog_font_label, m_button_rects[i], button_labels[i],
		                ui_widgets::kit_btn_xs_normal, m_hover_button == i, button_is_lit(which));
	}
}

bool spell_book_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer,
                                                 screen_context& ctx)
{
	layout_footer_buttons(footer);
	const bool blend_allowed = page != magic_page; // blend buttons live only on the Effects tab
	if (incoming.type == event_type::mouse_move)
	{
		m_hover_button = -1;
		for (int i = 0; i < static_cast<int>(button_labels.size()); ++i)
		{
			if (!blend_allowed && static_cast<footer_button>(i) != footer_button::clear)
			{
				continue;
			}
			if (m_button_rects[i].contains(incoming.x, incoming.y))
			{
				m_hover_button = i;
				break;
			}
		}
		return false;
	}
	if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
	{
		for (int i = 0; i < static_cast<int>(button_labels.size()); ++i)
		{
			const auto which = static_cast<footer_button>(i);
			if (!blend_allowed && which != footer_button::clear)
			{
				continue;
			}
			if (!m_button_rects[i].contains(incoming.x, incoming.y))
			{
				continue;
			}
			ctx.audio.play_ui_click();
			switch (which)
			{
			case footer_button::clear:
				m_selected_row[effects_page] = -1;
				m_selected_row[magic_page] = -1;
				if (m_callbacks.on_clear)
				{
					m_callbacks.on_clear();
				}
				break;
			case footer_button::blend_default:
				m_blend = std::nullopt;
				if (m_callbacks.on_set_blend)
				{
					m_callbacks.on_set_blend(std::nullopt);
				}
				break;
			case footer_button::blend_add:
				m_blend = effect_player::blend_mode::additive;
				if (m_callbacks.on_set_blend)
				{
					m_callbacks.on_set_blend(m_blend);
				}
				break;
			case footer_button::blend_alpha:
				m_blend = effect_player::blend_mode::alpha;
				if (m_callbacks.on_set_blend)
				{
					m_callbacks.on_set_blend(m_blend);
				}
				break;
			case footer_button::blend_none:
				m_blend = effect_player::blend_mode::none;
				if (m_callbacks.on_set_blend)
				{
					m_callbacks.on_set_blend(m_blend);
				}
				break;
			default:
				break;
			}
			return true;
		}
	}
	return false;
}

#ifdef DEF_CLAUDE_TESTING
void spell_book_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
{
	static_cast<void>(ctx);
	const int page = active_page();
	// The list rows are named by the EFFECT or SPELL id they arm, not by their row number: the id is
	// stable across a re-ordered or grown catalog, where a row index is stable across neither. Only the
	// rows inside the viewport are reported - the same clip render_contents draws through - so a long
	// catalog cannot flood the report, and scrolling is what reaches the rest, exactly as for a player.
	const std::vector<std::string>& ids = page == magic_page ? m_spell_ids : m_effect_ids;
	const std::vector<std::string>& items = page_items(page);
	const std::string_view row_prefix = page == magic_page ? "spell_" : "effect_";
	for (std::size_t i = 0; i < items.size() && i < ids.size(); ++i)
	{
		const int row_y = m_top_y + static_cast<int>(i) * row_height;
		if (row_y + row_height < m_area.y || row_y > m_area.y + m_area.height)
		{
			continue;
		}
		add_widget_value(out, std::string(row_prefix) + ids[i], widget_kind::list_item, items[i],
		                 rect{m_area.x, row_y, m_area.width, row_height},
		                 std::string(checkbox_value(static_cast<int>(i) == m_selected_row[page])));
	}
	// the fixed footer: Clear, then the four blend overrides (Magic has no blend override, so those four
	// are drawn dim and refuse the click there - reported disabled rather than dropped)
	const std::string_view footer_ids[5] = {"clear", "blend_default", "blend_add", "blend_alpha",
	                                        "blend_none"};
	const bool blend_allowed = page != magic_page;
	for (int i = 0; i < static_cast<int>(button_labels.size()); ++i)
	{
		const bool is_clear = static_cast<footer_button>(i) == footer_button::clear;
		add_widget_value(out, std::string(footer_ids[i]), widget_kind::button, button_labels[i],
		                 m_button_rects[i],
		                 std::string(checkbox_value(button_is_lit(static_cast<footer_button>(i)))),
		                 is_clear || blend_allowed);
	}
}
#endif

} // namespace hb::client
