#include "spell_book_dialog.h"

#include "asset_ids.h"   // ui_widgets frames (the dev kit buttons)
#include "content_box.h" // the shared rounded tooltip chrome
#include "content_cache.h"
#include "dialogs.h"     // study mode reuses the shop's confirm modal and gold price read-out
#include "font.h"
#include "font_cache.h"
#include "graphics_settings.h" // effective_ui_scale - the density a dialog actually draws at
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sound_manager.h"
#include "rich_text.h"
#include "tooltip_style.h"
#include "ui_colors.h"

#include "shared/game/localization.h" // the 'spell.<entity>.<field>' key shape

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	spell_book_dialog::spell_book_dialog(std::vector<spell_book_entry> spells,
	                                     std::vector<std::string> effect_ids,
	                                     std::vector<std::string> preview_spell_ids,
	                                     spell_book_callbacks callbacks)
		: dialog(dialog_id::spell_book, std::string(lang::get("spellbook.title")), dialog_tier::normal),
		  m_spells(std::move(spells)),
		  m_callbacks(std::move(callbacks)),
		  m_effect_ids(std::move(effect_ids)),
		  m_preview_spell_ids(std::move(preview_spell_ids))
	{
		// open on the LOWEST circle that holds a spell, so a book of circle-8 spells never opens on an empty page 0
		int lowest = last_circle;
		for (const spell_book_entry& entry : m_spells)
		{
			lowest = std::min(lowest, std::clamp(entry.circle, first_circle, last_circle));
		}
		m_circle = m_spells.empty() ? first_circle : lowest;
		rebuild_visible();
		set_size(placeholder_width, placeholder_height); // on_open fits the panel to its content
		center_in(dialog_classic_view_width, dialog_view_height);
	}

	void spell_book_dialog::measure_metrics(screen_context& ctx)
	{
		// measured at the density render draws at, not 1.0: the numbers match, but a 1.0 measure would bake a
		// second black_chancery atlas nothing ever draws from
		const float ui_scale = effective_ui_scale(ctx.graphics.ui_scale);
		font& name_font = ctx.fonts.at(font_face::fancy, name_face_height, ui_scale);
		m_name_line = name_font.get_line_height();
		m_element_line = ctx.dialog_font_label.get_line_height();
		m_circle_line = ctx.dialog_font_title.get_line_height();
		m_row_height = row_pad_top + m_name_line + m_element_line + row_pad_bottom;
		m_dev_button_size = kit_button::frame_size(ctx.ui_widgets[ui_widgets::buttons], ui_widgets::kit_btn_xs_normal);

		// study mode's auto-advance row: the taller of the checkbox and the label line, plus padding; sized in
		// every book, since a normal one simply never lays it out
		m_study_toggle_row_height = std::max(checkbox_size, m_element_line) + 2 * study_toggle_pad_y;

		// the widest of the list, the ten-cell strip and the title plate decides the panel - "never wraps, the
		// panel widens instead"; the title only wins while studying ("studying with <teacher>")
		const int list_width = row_pad_x * 2 + name_column_width + column_gap + mana_column_width;
		const int strip_width = strip_pad_x * 2 + circle_count * strip_min_cell;
		m_content_width = std::max({list_width, strip_width, title_content_width(ctx)});
	}

	int spell_book_dialog::strip_height() const
	{
		return footer_rule_thickness + strip_pad_top + m_circle_line + strip_pad_bottom;
	}

	// (see .claude/design/decisions/spell-book-and-shop-windows.md)
	void spell_book_dialog::on_open(screen_context& ctx)
	{
		measure_metrics(ctx);
		set_content_size(m_content_width, visible_rows * m_row_height + strip_height(), ctx);
		allow_fit_down_to(panel().height - (visible_rows - fit_min_rows) * m_row_height); // HB-0626: the page scrolls
		center_in(ctx.target.ui_width(), dialog_view_height);
	}

	void spell_book_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		// the tooltip dwell: moving to another row restarts the clock, so a tooltip only ever belongs to the
		// row the cursor has actually settled on
		const int hover_row = m_book_rows.hovered();
		if (hover_row != m_timed_row)
		{
			m_timed_row = hover_row;
			m_hover_seconds = 0.0;
		}
		else if (hover_row >= 0)
		{
			m_hover_seconds += step_seconds;
		}
	}

	void spell_book_dialog::clear_hover()
	{
		m_book_rows.clear_hover();
		m_hover_circle = -1;
		m_pressed_circle = -1;
		m_timed_row = -1;
		m_hover_seconds = 0.0;
		m_dev_rows.clear_hover();
		for (kit_button& button : m_dev_buttons)
		{
			button.clear_hover();
		}
	}

	void spell_book_dialog::clear_selection()
	{
		m_selected_index = -1;
		m_dev_selected_row.fill(-1);
	}

	std::optional<int> spell_book_dialog::next_learnable_circle(const std::vector<spell_book_entry>& spells,
	                                                            int from)
	{
		// from + 1, from + 2, ... wrapping past last_circle, looking at every circle once
		for (int step = 1; step <= circle_count; ++step)
		{
			const int circle = first_circle + (from - first_circle + step) % circle_count;
			for (const spell_book_entry& entry : spells)
			{
				if (std::clamp(entry.circle, first_circle, last_circle) == circle &&
				    entry.study == spell_study_state::learnable)
				{
					return circle;
				}
			}
		}
		return std::nullopt;
	}

	void spell_book_dialog::set_spells(std::vector<spell_book_entry> spells, bool after_learn)
	{
		// carry the arm across by IDENTITY: the rebuilt list may add or re-gate rows, so the old index is stale
		const std::string armed = m_selected_index >= 0 && m_selected_index < static_cast<int>(m_spells.size())
		                              ? m_spells[static_cast<std::size_t>(m_selected_index)].id
		                              : std::string{};
		m_spells = std::move(spells);
		m_selected_index = -1;
		if (!armed.empty())
		{
			for (std::size_t i = 0; i < m_spells.size(); ++i)
			{
				if (m_spells[i].id == armed)
				{
					m_selected_index = static_cast<int>(i);
					break;
				}
			}
		}
		m_book_rows.clear_hover();
		m_timed_row = -1;
		m_hover_seconds = 0.0;
		rebuild_visible();

		// AUTO-ADVANCE (magic-shop.md 5c.1, PM amendment 2026-09-15): only after a LEARN, while studying, with the
		// toggle on - a stat or gold refresh never pages the book out from under a reader
		if (after_learn && m_studying && m_study_toggle.value())
		{
			const bool still_learnable = std::any_of(m_visible.begin(), m_visible.end(), [this](std::size_t index)
			{ return m_spells[index].study == spell_study_state::learnable; });
			if (!still_learnable)
			{
				// nothing learnable anywhere: stay where the learn left the book
				if (const std::optional<int> next = next_learnable_circle(m_spells, m_circle); next.has_value())
				{
					m_circle = *next;
					rebuild_visible();
				}
			}
		}
	}

	// (see .claude/design/decisions/spell-book-and-shop-windows.md)
	void spell_book_dialog::begin_study(std::string title, std::vector<spell_book_entry> rows, bool auto_advance)
	{
		// a studying book is a shop and never arms (magic-shop.md 5c.1): drop whatever was lit
		m_studying = true;
		m_title = std::move(title);
		m_spells = std::move(rows);
		clear_selection();
		m_study_toggle.set_value(auto_advance);
		// open where the player can act: the lowest learnable circle (searched from last_circle, so the wrap
		// starts at 0), else circle 0
		m_circle = next_learnable_circle(m_spells, last_circle).value_or(first_circle);
		rebuild_visible();
	}

	// (see .claude/design/decisions/spell-book-and-shop-windows.md)
	std::vector<std::string> spell_book_dialog::tab_labels() const
	{
#ifdef DEF_CLAUDE_TESTING
		// the dev pages are HIDDEN while studying: an effect browser under a shop would arm what the study forbids
		if (m_studying)
		{
			return {};
		}
		// dev-only tabs, deliberately literal: they name a debug harness no player sees, so not lang.json's business
		return {"Spells", "Effects", "Magic"};
#else
		return {}; // one untabbed page: the book
#endif
	}

	void spell_book_dialog::rebuild_visible()
	{
		m_visible.clear();
		for (std::size_t i = 0; i < m_spells.size(); ++i)
		{
			if (std::clamp(m_spells[i].circle, first_circle, last_circle) == m_circle)
			{
				m_visible.push_back(i);
			}
		}
		m_book_rows.set_items(static_cast<int>(m_visible.size())); // live now, not only at the next layout
		m_book_rows.clear_hover();
		m_timed_row = -1;
		m_hover_seconds = 0.0;
	}

	// (see .claude/design/decisions/spell-book-and-shop-windows.md)
	void spell_book_dialog::set_circle(int circle)
	{
		const int clamped = std::clamp(circle, first_circle, last_circle);
		if (clamped == m_circle)
		{
			return;
		}
		m_circle = clamped;
		rebuild_visible();
	}

	int spell_book_dialog::page_content_height(int page) const
	{
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			return static_cast<int>(dev_page_items(page).size()) * dev_row_height;
		}
#else
		static_cast<void>(page);
#endif
		return static_cast<int>(m_visible.size()) * m_row_height;
	}

	void spell_book_dialog::layout_page(int page, const rect& area, int top_y, screen_context& /*ctx*/)
	{
		// `area` is the scroll viewport (the base already carves the footer out of it)
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			m_dev_rows.set_item_height(dev_row_height);
			m_dev_rows.set_items(static_cast<int>(dev_page_items(page).size()));
			m_dev_rows.layout(area, top_y);
			return;
		}
#else
		static_cast<void>(page);
#endif
		m_book_rows.set_item_height(m_row_height);
		m_book_rows.set_items(static_cast<int>(m_visible.size()));
		m_book_rows.layout(area, top_y);
	}

	void spell_book_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			font& body = ctx.dialog_font_regular;
			const std::vector<std::string>& items = dev_page_items(page);
			const int selected = m_dev_selected_row[dev_slot(page)];
			for (std::size_t i = 0; i < items.size(); ++i)
			{
				const int item = static_cast<int>(i);
				if (!m_dev_rows.item_visible(item))
				{
					continue; // scrolled out of the viewport
				}
				const rect row = m_dev_rows.item_rect(item);
				draw_row_wash(target, row, item == selected ? row_state::selected : m_dev_rows.state_of(item));
				const int text_y = row.y + (dev_row_height - body.get_line_height()) / 2;
				body.draw_text(target, items[i], area.x + dev_text_pad_x, text_y, ui_colors::panel_body);
			}
			return;
		}
#else
		static_cast<void>(page);
#endif

		const float ui_scale = target.active_ui_scale();
		// the two faces no pinned binding covers, at the density this draw lands at (font_cache.h: never
		// store the reference)
		static_cast<void>(ctx.fonts.at(font_face::fancy, name_face_height, ui_scale));
		static_cast<void>(ctx.fonts.at(font_face::general_bold, mana_face_height, ui_scale));
		font& name_font = ctx.fonts.at(font_face::fancy, name_face_height, ui_scale);
		font& mana_font = ctx.fonts.at(font_face::general_bold, mana_face_height, ui_scale);
		font& element_font = ctx.dialog_font_label;

		namespace loc = hb::shared::game::localization;
		const content_localization& strings = ctx.content.localization();
		const int mana_right = area.x + area.width - row_pad_x;

		for (std::size_t i = 0; i < m_visible.size(); ++i)
		{
			const int item = static_cast<int>(i);
			if (!m_book_rows.item_visible(item))
			{
				continue; // scrolled out of the viewport
			}
			const rect row = m_book_rows.item_rect(item);
			const int row_y = row.y;
			const spell_book_entry& entry = m_spells[m_visible[i]];
			// while studying, the study tail replaces the mana and lock reason on EVERY row (magic-shop.md sect. 5).
			// DIMMED = nothing to do with it: known or not for sale while studying, locked in the normal book.
			const bool studying = m_studying;
			const bool dimmed = studying ? (entry.study == spell_study_state::known ||
			                                entry.study == spell_study_state::not_for_sale)
			                             : entry.lock != spell_text::spell_lock::none;
			// the armed spell is lit by identity (m_selected_index), the hover by row
			draw_row_wash(target, row,
			              static_cast<int>(m_visible[i]) == m_selected_index ? row_state::selected
			                                                                  : m_book_rows.state_of(item));

			// the name is server content, resolved every render with the RAW internal name as the fallback
			const std::string display_name =
				strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id);
			const int name_y = row_y + row_pad_top;
			const double cooldown = (!studying && entry.spell_id != 0 && m_callbacks.cooldown_fraction_of)
			                            ? m_callbacks.cooldown_fraction_of(entry.spell_id)
			                            : 0.0;
			draw_name_with_shroud(target, name_font, display_name, area.x + row_pad_x, row_y, name_y,
			                      dimmed ? ui_colors::spell_disabled : ui_colors::panel_body, cooldown);

			// the mana cost, right-aligned on the name's line in the numeral face (a studying book draws its state here)
			if (!studying && entry.mana > 0)
			{
				const std::string cost = std::to_string(entry.mana);
				const int cost_x = mana_right - mana_font.measure_text(cost);
				// onto the name's optical baseline: the faces' line heights differ, so matching tops would float it
				const int cost_y = name_y + std::max(0, m_name_line - mana_font.get_line_height()) / 2;
				mana_font.draw_text(target, cost, cost_x, cost_y,
				                    dimmed ? ui_colors::spell_disabled : ui_colors::gold_label);
			}

			// the element, indented under the name in its own colour - dimmed toward the disabled grey rather
			// than replaced by it, so five elements do not collapse into one ink the moment a row locks
			const int sub_y = name_y + m_name_line;
			const std::string element = spell_text::element_name(entry.element);
			if (!element.empty())
			{
				const color base = ui_colors::element_color(entry.element);
				const color ink = dimmed ? ui_colors::mix_color(base, ui_colors::spell_disabled,
				                                                ui_colors::spell_disabled_element_mix)
				                         : base;
				element_font.draw_text(target, element, area.x + row_pad_x + element_indent, sub_y, ink);
			}
			// ...and the lock REASON, right-aligned on that line (4.17); while studying the figures say it instead
			if (!studying && dimmed)
			{
				const std::string reason = spell_text::lock_reason(entry.lock);
				if (!reason.empty())
				{
					const int reason_x = mana_right - element_font.measure_text(reason);
					element_font.draw_text(target, reason, reason_x, sub_y, ui_colors::spell_disabled);
				}
			}
			// a gear-granted row says where it came from, on the reason's spot when no reason holds it (HB-0643)
			else if (!studying && entry.from_equipment)
			{
				const std::string_view marker = lang::get("spellbook.from_equipment");
				element_font.draw_text(target, marker, mana_right - element_font.measure_text(marker), sub_y,
				                       ui_colors::panel_hint);
			}
			if (studying)
			{
				render_study_tail(target, ctx, entry, mana_right, name_y, sub_y);
			}
		}
	}

	void spell_book_dialog::draw_name_with_shroud(renderer& target, font& name_font, const std::string& text, int x,
	                                              int row_y, int name_y, const color& ink, double cooldown) const
	{
		if (cooldown <= 0.0)
		{
			name_font.draw_text(target, text, x, name_y, ink);
			return;
		}
		// the shrouded name whole, then the true ink over the slice the shroud has already receded from (right to left)
		name_font.draw_text(target, text, x, name_y, ui_colors::spell_cooldown_shroud);
		const int text_width = name_font.measure_text(text);
		const int revealed = static_cast<int>(std::lround((1.0 - cooldown) * text_width));
		if (revealed <= 0)
		{
			return;
		}
		target.push_clip(rect{x + text_width - revealed, row_y, revealed, m_row_height});
		name_font.draw_text(target, text, x, name_y, ink);
		target.pop_clip();
	}

	std::string_view spell_book_dialog::study_state_label(const spell_book_entry& entry)
	{
		switch (entry.study)
		{
		case spell_study_state::known:
			return lang::get("spellbook.study.known");
		case spell_study_state::not_for_sale:
			return lang::get("spellbook.study.not_for_sale");
		case spell_study_state::learnable:
		case spell_study_state::short_of:
		default:
			return {}; // priced states: the caller draws the gold price instead
		}
	}

	void spell_book_dialog::render_study_tail(renderer& target, screen_context& ctx, const spell_book_entry& entry,
	                                          int right, int name_y, int sub_y) const
	{
		// the name line's end: the price through the shop's own read-out (so it reads as on the counter), or the
		// state in words for a spell already known or never sold
		font& label = ctx.dialog_font_label;
		const int label_y = name_y + std::max(0, m_name_line - label.get_line_height()) / 2; // onto the name's line
		const bool dimmed = entry.study == spell_study_state::known ||
		                    entry.study == spell_study_state::not_for_sale;
		if (dimmed)
		{
			const std::string_view state = study_state_label(entry);
			label.draw_text(target, state, right - label.measure_text(state), label_y, ui_colors::spell_disabled);
		}
		else
		{
			gold_price::draw(target, ctx, right - gold_price::width(ctx, entry.price), label_y, entry.price,
			                 !entry.gold_unmet);
		}

		// the element line's end: INT then SPI on every row as ONE rich-text line, an unmet figure inside [unmet]
		// (magic-shop.md sect. 5) - on a dimmed known row too, where it says the spell can no longer be cast
		const auto figure = [](std::string_view id, int value, bool unmet)
		{
			const std::string text = rich_text::escape(std::vformat(lang::get(id), std::make_format_args(value)));
			return unmet ? std::string(unmet_open) + text + std::string(unmet_close) : text;
		};
		std::string figures;
		if (entry.required_int > 0)
		{
			figures = figure("spellbook.study.requires_int", entry.required_int, entry.int_unmet);
		}
		if (entry.required_spirit > 0)
		{
			figures += figures.empty() ? "" : " ";
			figures += figure("spellbook.study.requires_spirit", entry.required_spirit, entry.spirit_unmet);
		}
		if (figures.empty())
		{
			return;
		}
		// laid out once per spell row (the cache re-lays only when the figures change); right-aligned at `right`
		const rich_text::faces face_set{label};
		const rich_text::block& laid =
			m_requirement_text[entry.spell_id].layout(figures, {}, rich_text::all_syntax, face_set,
			                                          rich_text::unwrapped_width);
		const int width = laid.rows.empty() ? 0 : laid.rows.front().width;
		rich_text::draw(target, laid, face_set, right - width, width, static_cast<float>(sub_y), rich_text::align::left,
		                dimmed ? ui_colors::spell_disabled : ui_colors::panel_body, ui_colors::no_shadow, 1.0);
	}

	void spell_book_dialog::open_learn_confirm(const spell_book_entry& entry, screen_context& ctx)
	{
		// the shop's own confirm with the spell for its subject; nothing reaches the server until Yes, since a
		// spell cannot be sold back and prices reach 45,000 (magic-shop.md sect. 4)
		namespace loc = hb::shared::game::localization;
		shop_confirm_spec spec;
		spec.title = std::string(lang::get("spellbook.study.confirm_title"));
		spec.prompt = std::string(lang::get("spellbook.study.confirm_prompt"));
		spec.subject_name = ctx.content.localization().resolve(loc::ns_spell, entry.id, loc::field_name, entry.id);
		spec.price = entry.price;
		spec.show_skip = false;
		// the confirm holds a COPY of the callback and the spell id, never this book, which it can outlive
		std::function<void(std::uint16_t)> learn = m_callbacks.on_learn_spell;
		const std::uint16_t spell_id = entry.spell_id;
		spawn(std::make_unique<shop_confirm_dialog>(std::move(spec),
		                                            [learn = std::move(learn), spell_id](bool confirmed, bool /*skip*/)
		                                            {
			                                            if (confirmed && learn)
			                                            {
				                                            learn(spell_id);
			                                            }
		                                            }));
	}

	bool spell_book_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			const std::vector<std::string>& items = dev_page_items(page);
			const std::size_t slot = dev_slot(page);
			if (incoming.type == event_type::mouse_move)
			{
				m_dev_rows.track_hover(incoming);
				return false;
			}
			{
				const int row = m_dev_rows.pressed_item(incoming);
				if (row >= 0 && row < static_cast<int>(items.size()))
				{
					m_dev_selected_row.fill(-1);
					m_dev_selected_row[slot] = row;
					m_selected_index = -1; // arming a dev row disarms the book (one thing casts per click)
					ctx.audio.play_ui_click();
					const std::string& id = items[static_cast<std::size_t>(row)];
					if (page == magic_page)
					{
						if (m_callbacks.on_select_spell)
						{
							// spell_id 0: a spells.json DISPLAY entry, mostly with no server spell - visual only
							m_callbacks.on_select_spell(spell_arm{id, 0});
						}
					}
					else if (m_callbacks.on_select_effect)
					{
						m_callbacks.on_select_effect(id);
					}
					return true;
				}
			}
			return false;
		}
#else
		static_cast<void>(page);
#endif

		if (incoming.type == event_type::mouse_wheel)
		{
			// the base's scroll view already took the wheel if the list overflows under the cursor; everything
			// else pages by CIRCLE, one per notch, never wrapping - the strip is a scale with ends (4.25)
			set_circle(m_circle - incoming.wheel); // wheel up (+) = toward circle 0
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_book_rows.track_hover(incoming);
			return false;
		}
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			// a numeral press released OFF the strip never reaches the footer handler, so drop the held state here
			m_pressed_circle = -1;
			return false;
		}
		if (const int row = m_book_rows.pressed_item(incoming); row >= 0)
		{
			const std::size_t index = m_visible[static_cast<std::size_t>(row)];
			if (m_studying)
			{
				// a studying book arms nothing: a learnable row opens the confirm, every other row is inert
				if (m_spells[index].study == spell_study_state::learnable)
				{
					ctx.audio.play_ui_click();
					open_learn_confirm(m_spells[index], ctx);
				}
				return true;
			}
			if (m_spells[index].lock != spell_text::spell_lock::none)
			{
				return true; // shown, and refuses the click - the reason is already on the row
			}
			m_selected_index = static_cast<int>(index);
			m_dev_selected_row.fill(-1);
			ctx.audio.play_ui_click();
			if (m_callbacks.on_select_spell)
			{
				const spell_book_entry& armed = m_spells[index];
				// display_id falls back to `id` so a debug fixture (which carries no cache row, and whose id IS
				// a spells.json display entry) still arms the visual it names
				m_callbacks.on_select_spell(
					spell_arm{armed.display_id.empty() ? armed.id : armed.display_id, armed.spell_id});
			}
			return true;
		}
		return false;
	}

	//=============================================================================
	// The circle strip (the book page's footer band)
	//=============================================================================

	void spell_book_dialog::layout_circle_cells(const rect& footer)
	{
		const int span = std::max(circle_count, footer.width - 2 * strip_pad_x);
		const int top = footer.y + footer_rule_thickness + strip_pad_top;
		for (int i = 0; i < circle_count; ++i)
		{
			// exact cell edges from the span, so rounding cannot leave a one-pixel gap between two cells or
			// push the tenth one past the padding
			const int left = footer.x + strip_pad_x + span * i / circle_count;
			const int right = footer.x + strip_pad_x + span * (i + 1) / circle_count;
			m_circle_cells[i] = rect{left, top, right - left, m_circle_line};
		}
	}

	rect spell_book_dialog::circle_strip_footer(const rect& footer) const
	{
		if (!m_studying)
		{
			return footer;
		}
		// the toggle row sits ABOVE the strip, pinned to the footer's own top edge (layout_study_toggle) - the
		// strip gets whatever is left below it.
		return rect{footer.x, footer.y + m_study_toggle_row_height, footer.width,
		           footer.height - m_study_toggle_row_height};
	}

	void spell_book_dialog::layout_study_toggle(const rect& footer)
	{
		m_study_toggle.set_bounds(rect{footer.x + study_toggle_pad_x, footer.y,
		                               footer.width - 2 * study_toggle_pad_x, m_study_toggle_row_height});
	}

	int spell_book_dialog::page_footer_height(int page) const
	{
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			return dev_footer_height();
		}
#else
		static_cast<void>(page);
#endif
		// study mode grows the footer by the auto-advance row above the strip (magic-shop.md 5c.1)
		return m_studying ? strip_height() + m_study_toggle_row_height : strip_height();
	}

	void spell_book_dialog::render_page_footer(renderer& target, int page, const rect& footer,
	                                           screen_context& ctx)
	{
		draw_footer_rule(target, footer);
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
			layout_dev_buttons(footer, buttons);
			for (std::size_t i = 0; i < dev_button_count; ++i)
			{
				const auto which = static_cast<dev_button>(i);
				if (page == magic_page && which != dev_button::clear)
				{
					continue; // the blend override is effect-preview only
				}
				m_dev_buttons[i].set_latched(dev_button_is_lit(which));
				m_dev_buttons[i].render(target, buttons, ctx.dialog_font_label, dev_button_labels[i]);
			}
			return;
		}
#else
		static_cast<void>(page);
#endif

		if (m_studying)
		{
			// the toggle draws its own label, unlike the sound page's bare ticks beside a labelled slider
			layout_study_toggle(footer);
			m_study_toggle.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), ctx.dialog_font_label,
			                      lang::get("spellbook.study.auto_advance"));
		}
		layout_circle_cells(circle_strip_footer(footer));
		font& numerals = ctx.dialog_font_title; // avqest, the LINING-figure face (4.26); kept by user ruling
		for (int i = 0; i < circle_count; ++i)
		{
			const std::string label = std::to_string(first_circle + i);
			const color ink = (first_circle + i) == m_circle ? ui_colors::circle_current
			                  : i == m_pressed_circle       ? ui_colors::circle_pressed
			                  : i == m_hover_circle         ? ui_colors::circle_hover
			                                                : ui_colors::circle_normal;
			numerals.draw_text_centered(target, label, m_circle_cells[i].x, m_circle_cells[i].width,
			                            m_circle_cells[i].y, ink);
		}
	}

	bool spell_book_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer,
	                                                 screen_context& ctx)
	{
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			layout_dev_buttons(footer, ctx.ui_widgets[ui_widgets::buttons]);
			const bool blend_allowed = page != magic_page;
			bool consumed = false;
			for (std::size_t i = 0; i < dev_button_count; ++i)
			{
				const auto which = static_cast<dev_button>(i);
				if (!blend_allowed && which != dev_button::clear)
				{
					continue; // not drawn on the magic page
				}
				bool activated = false;
				consumed = m_dev_buttons[i].handle_event(incoming, ctx.audio, activated) || consumed;
				if (!activated)
				{
					continue;
				}
				if (which == dev_button::clear)
				{
					dev_clear_clicked();
				}
				else
				{
					dev_blend_clicked(which);
				}
			}
			return consumed;
		}
#else
		static_cast<void>(page);
#endif

		if (m_studying)
		{
			layout_study_toggle(footer);
			bool changed = false;
			if (m_study_toggle.handle_event(incoming, changed))
			{
				if (changed)
				{
					ctx.audio.play_ui_click();
					if (m_callbacks.on_set_study_auto_advance)
					{
						m_callbacks.on_set_study_auto_advance(m_study_toggle.value());
					}
				}
				return true;
			}
		}

		layout_circle_cells(circle_strip_footer(footer));
		const auto cell_at = [this](int x, int y)
		{
			for (int i = 0; i < circle_count; ++i)
			{
				// the whole BAND height is clickable, not just the glyph box: a numeral is a small target and
				// the padding around it belongs to it
				const rect hit{m_circle_cells[i].x, m_circle_cells[i].y - strip_pad_top,
				               m_circle_cells[i].width, m_circle_cells[i].height + strip_pad_top +
				                                            strip_pad_bottom};
				if (hit.contains(x, y))
				{
					return i;
				}
			}
			return -1;
		};

		if (incoming.type == event_type::mouse_move)
		{
			m_hover_circle = cell_at(incoming.x, incoming.y);
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			m_pressed_circle = cell_at(incoming.x, incoming.y);
			return m_pressed_circle >= 0;
		}
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			const int released = cell_at(incoming.x, incoming.y);
			const bool commits = m_pressed_circle >= 0 && released == m_pressed_circle;
			m_pressed_circle = -1;
			if (commits)
			{
				ctx.audio.play_ui_click();
				set_circle(first_circle + released);
				return true;
			}
		}
		return false;
	}

	//=============================================================================
	// The row tooltip
	//=============================================================================

	void spell_book_dialog::render_cursor_overlay(renderer& target, screen_context& ctx)
	{
		const int hover_row = m_book_rows.hovered();
		if (active_page() != book_page || hover_row < 0 || m_hover_seconds < tooltip_dwell_seconds)
		{
			return;
		}
		if (hover_row >= static_cast<int>(m_visible.size()))
		{
			return;
		}
		draw_row_tooltip(target, ctx, m_spells[m_visible[static_cast<std::size_t>(hover_row)]]);
	}

	void spell_book_dialog::draw_row_tooltip(renderer& target, screen_context& ctx,
	                                         const spell_book_entry& entry) const
	{
		// the ITEM tooltip's design (tooltip_style.h, 4.28), with the name pinned to the calligraphic face and
		// the hierarchy built from size, since that face has no bold (spell_*_scale)
		namespace ts = tooltip_style;
		const float overlay_scale = target.active_ui_scale();
		const ts::fonts faces = ts::bind_fonts(ctx, overlay_scale, font_face::fancy, ts::spell_name_scale,
		                                       ts::spell_stat_scale, ts::spell_desc_scale);
		font& name_font = faces.name;
		font& stat_font = faces.stat;
		font& body_font = faces.desc;

		namespace loc = hb::shared::game::localization;
		const content_localization& strings = ctx.content.localization();
		const std::string display_name = strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id);
		const std::string display_desc =
			strings.resolve(loc::ns_spell, entry.id, loc::field_description, entry.description);

		// LISTED: mana, element, required INT, required SPI (4.29), each a lang.json "Label: value" row; an
		// absent value returns "" and is not drawn
		const std::string mana_str = spell_text::mana_line(entry.mana);
		const std::string element_str = spell_text::element_line(entry.element);
		const std::string int_str = spell_text::required_int_line(entry.required_int);
		const std::string spirit_str = spell_text::required_spirit_line(entry.required_spirit);
		// the item to wear (HB-0388): its name is server content, raw until localized and absent on a cache miss
		const hb::shared::net::item_cache_row* required_item =
			entry.required_item_id != 0 ? ctx.content.item_of(entry.required_item_id) : nullptr;
		const std::string item_str = spell_text::required_item_line(
			required_item != nullptr ? strings.resolve(loc::ns_item, required_item->item_name, loc::field_name,
		                                               required_item->item_name)
		                             : std::string{});
		// the normal book reddens only the gate that LOCKED the row; a studying row reddens every unmet figure,
		// as the row itself does
		const bool int_unmet =
			m_studying ? entry.int_unmet : entry.lock == spell_text::spell_lock::insufficient_int;
		const bool spirit_unmet =
			m_studying ? entry.spirit_unmet : entry.lock == spell_text::spell_lock::insufficient_spirit;
		// the item and hand rows redden whenever unmet, as a studying row's figures do: they gate the cast
		const bool item_unmet = entry.item_unmet;
		const std::string hands_str = spell_text::requires_wand_line(entry.requires_wand);

		// WOVEN: the description's named placeholders, resolved against what the client actually holds. The
		// listed values are always available; anything else rides on the row.
		std::vector<spell_text::description_value> values;
		values.reserve(entry.description_values.size() + woven_stat_count);
		values.emplace_back("mana", std::to_string(entry.mana));
		values.emplace_back("required_int", std::to_string(entry.required_int));
		values.emplace_back("required_spirit", std::to_string(entry.required_spirit));
		values.emplace_back("element", spell_text::element_name(entry.element));
		values.insert(values.end(), entry.description_values.begin(), entry.description_values.end());
		// the server's sentence escaped, its values in the "value" colour: one rich-text block, laid out once here
		const rich_text::faces desc_faces{body_font, nullptr, nullptr, nullptr, ts::spell_desc_scale};
		const rich_text::block desc = rich_text::layout(
			rich_text::parse(spell_text::weave_markup(display_desc, values), {}, rich_text::all_syntax), desc_faces,
			ts::desc_wrap);

		// STUDY FOOTER: the price or the state word, from the same two calls the row tail uses so they agree; at
		// the row's unscaled label face, because gold_price::draw always draws at that face
		font& footer_font = ctx.dialog_font_label;
		const std::string_view footer_label = m_studying ? study_state_label(entry) : std::string_view{};
		const bool footer_priced = m_studying && footer_label.empty();
		const bool has_footer = m_studying;
		const int footer_h = has_footer ? footer_font.get_line_height() : 0;
		int footer_w = 0;
		if (has_footer)
		{
			footer_w = footer_priced ? gold_price::width(ctx, entry.price) : footer_font.measure_text(footer_label);
		}

		const bool has_name = !display_name.empty();
		const bool has_stats = !mana_str.empty() || !element_str.empty() || !int_str.empty() ||
		                       !spirit_str.empty() || !item_str.empty() || !hands_str.empty();
		const bool has_desc = !desc.rows.empty();
		if (!has_name && !has_stats && !has_desc && !has_footer)
		{
			return;
		}
		// the footer separates from whatever is above it with the same gap-rule-gap the description uses to
		// separate from the stats; with nothing above (a bare footer) it needs no leading rule of its own
		const bool footer_needs_rule = has_name || has_stats || has_desc;
		const int divided_gap = 2 * ts::section_gap + ts::divider_thickness; // gap + divider + gap

		const int name_h = ts::scaled_height(name_font, ts::spell_name_scale);
		const int stat_h = ts::scaled_height(stat_font, ts::spell_stat_scale);

		int content_w = has_name ? ts::scaled_width(name_font, display_name, ts::spell_name_scale) : 0;
		content_w = std::max(content_w, ts::template_width(stat_font, mana_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::template_width(stat_font, element_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::template_width(stat_font, int_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::template_width(stat_font, spirit_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::template_width(stat_font, item_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::template_width(stat_font, hands_str, ts::spell_stat_scale));
		for (const rich_text::row& line : desc.rows)
		{
			content_w = std::max(content_w, line.width);
		}
		content_w = std::max(content_w, footer_w);
		content_w = std::min(content_w, ts::max_content_width);

		int box_h = ts::pad_y;
		if (has_name)
		{
			box_h += name_h;
		}
		if (has_stats)
		{
			box_h += (has_name ? ts::section_gap : 0) + (mana_str.empty() ? 0 : stat_h) +
			         (element_str.empty() ? 0 : stat_h) + (int_str.empty() ? 0 : stat_h) +
			         (spirit_str.empty() ? 0 : stat_h) + (item_str.empty() ? 0 : stat_h) +
			         (hands_str.empty() ? 0 : stat_h);
		}
		if (has_desc)
		{
			box_h += divided_gap + desc.height;
		}
		if (has_footer)
		{
			box_h += (footer_needs_rule ? divided_gap : 0) + footer_h; // a divided footer, or a bare one
		}
		box_h += ts::pad_y;
		const int box_w = content_w + 2 * ts::pad_x;

		// anchor near the cursor, clamped to the view's pre-image under the scale-about-cursor scope (as the item
		// tooltip does)
		const overlay_bounds x_range =
			cursor_overlay_bounds(overlay_scale, ctx.mouse_x, box_w, ctx.target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, box_h, dialog_view_height);
		const int box_x = std::clamp(ctx.mouse_x + ts::cursor_offset, x_range.low, x_range.high);
		const int box_y = std::clamp(ctx.mouse_y + ts::cursor_offset, y_range.low, y_range.high);

		tooltip_style::draw_box(target, rect{box_x, box_y, box_w, box_h});

		const int text_x = box_x + ts::pad_x;
		const int divider_w = box_w - 2 * ts::pad_x;
		int y = box_y + ts::pad_y;
		if (has_name)
		{
			name_font.draw_text_scaled(target, display_name, static_cast<float>(text_x), static_cast<float>(y),
			                           ts::spell_name_scale, ui_colors::tooltip_name);
			y += name_h;
		}
		if (has_stats)
		{
			y += has_name ? ts::section_gap : 0;
			const auto stat_row = [&](const std::string& text, const color& ink)
			{
				if (text.empty())
				{
					return;
				}
				ts::draw_template(target, stat_font, text, text_x, y, ts::spell_stat_scale, ink);
				y += stat_h;
			};
			stat_row(mana_str, ui_colors::tooltip_stat);
			// the element row carries the element's own colour: it is the same palette the row line and the
			// floating damage number draw from, so the tooltip cannot say a different element than the row
			stat_row(element_str, ui_colors::element_color(entry.element));
			// only the gates the row itself reddens redden here (int_unmet / spirit_unmet above)
			stat_row(int_str, int_unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat);
			stat_row(spirit_str, spirit_unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat);
			stat_row(item_str, item_unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat);
			stat_row(hands_str, entry.hands_unmet ? ui_colors::requirement_unmet : ui_colors::tooltip_stat);
		}
		if (has_desc)
		{
			y += ts::section_gap;
			ts::draw_divider(target, text_x, y, divider_w);
			y += ts::divider_thickness + ts::section_gap;
			rich_text::draw(target, desc, desc_faces, text_x, desc.wrap_width, static_cast<float>(y),
			                rich_text::align::left, ui_colors::tooltip_desc, ui_colors::no_shadow, 1.0);
			y += desc.height;
		}
		if (has_footer)
		{
			if (footer_needs_rule)
			{
				y += ts::section_gap;
				ts::draw_divider(target, text_x, y, divider_w);
				y += ts::divider_thickness + ts::section_gap;
			}
			if (footer_priced)
			{
				gold_price::draw(target, ctx, text_x, y, entry.price, !entry.gold_unmet);
			}
			else
			{
				footer_font.draw_text(target, footer_label, text_x, y, ui_colors::spell_disabled);
			}
		}
	}

	//=============================================================================
	// The dev pages (DEF_CLAUDE_TESTING only)
	//=============================================================================

#ifdef DEF_CLAUDE_TESTING

	const std::vector<std::string>& spell_book_dialog::dev_page_items(int page) const
	{
		return page == magic_page ? m_preview_spell_ids : m_effect_ids;
	}

	std::size_t spell_book_dialog::dev_slot(int page)
	{
		return page == magic_page ? dev_slot_magic : dev_slot_effects;
	}

	void spell_book_dialog::layout_dev_buttons(const rect& footer, sprite& buttons)
	{
		const int button_w = m_dev_button_size.width;
		const int row1_y = footer.y + dev_footer_pad;
		const int row2_y = row1_y + m_dev_button_size.height + dev_btn_gap;
		const int blend_span = blend_button_count * button_w + (blend_button_count - 1) * dev_btn_gap;
		const int blend_x0 = footer.x + (footer.width - blend_span) / 2;
		const int stride = button_w + dev_btn_gap;
		const int first_blend = static_cast<int>(dev_button::blend_default);
		for (int i = 0; i < blend_button_count; ++i)
		{
			m_dev_buttons[static_cast<std::size_t>(first_blend + i)].place(buttons, blend_x0 + i * stride, row1_y);
		}
		m_dev_buttons[static_cast<std::size_t>(dev_button::clear)].place(buttons, footer.x + (footer.width - button_w) / 2,
		                                                                  row2_y);
	}

	bool spell_book_dialog::dev_button_is_lit(dev_button which) const
	{
		switch (which)
		{
		case dev_button::clear:
			return m_selected_index >= 0 || m_dev_selected_row[dev_slot_effects] >= 0 ||
			       m_dev_selected_row[dev_slot_magic] >= 0;
		case dev_button::blend_default:
			return !m_blend.has_value();
		case dev_button::blend_add:
			return m_blend == effect_player::blend_mode::additive;
		case dev_button::blend_alpha:
			return m_blend == effect_player::blend_mode::alpha;
		case dev_button::blend_none:
			return m_blend == effect_player::blend_mode::none;
		default:
			return false;
		}
	}

	void spell_book_dialog::dev_clear_clicked()
	{
		clear_selection();
		if (m_callbacks.on_clear)
		{
			m_callbacks.on_clear();
		}
	}

	void spell_book_dialog::dev_blend_clicked(dev_button which)
	{
		switch (which)
		{
		case dev_button::blend_default:
			m_blend = std::nullopt;
			break;
		case dev_button::blend_add:
			m_blend = effect_player::blend_mode::additive;
			break;
		case dev_button::blend_alpha:
			m_blend = effect_player::blend_mode::alpha;
			break;
		case dev_button::blend_none:
			m_blend = effect_player::blend_mode::none;
			break;
		default:
			break;
		}
		if (m_callbacks.on_set_blend)
		{
			m_callbacks.on_set_blend(m_blend);
		}
	}

	std::string spell_book_dialog::agent_short_of_figures(const spell_book_entry& entry)
	{
		std::string figures;
		const auto note = [&figures](bool unmet, std::string_view name)
		{
			if (unmet)
			{
				figures += figures.empty() ? "" : "+";
				figures += name;
			}
		};
		note(entry.int_unmet, "int");
		note(entry.spirit_unmet, "spirit");
		note(entry.gold_unmet, "gold");
		return figures;
	}

	std::string spell_book_dialog::agent_study_state(const spell_book_entry& entry)
	{
		switch (entry.study)
		{
		case spell_study_state::learnable:
			return "learnable";
		case spell_study_state::not_for_sale:
			return "not_for_sale";
		case spell_study_state::short_of:
			return "short_of:" + agent_short_of_figures(entry);
		case spell_study_state::known:
		default:
			return "known";
		}
	}

	void spell_book_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		const int page = active_page();
		// the footer is laid out by RENDER, so rebuild it from the base's own band (agent_footer_rect) for a
		// window asked about before its first draw
		const rect footer = agent_footer_rect(ctx);
		if (page != book_page)
		{
			layout_dev_buttons(footer, ctx.ui_widgets[ui_widgets::buttons]);
			// dev rows are named by the id they arm (stable across a re-ordered catalog), clipped to the viewport
			const std::vector<std::string>& items = dev_page_items(page);
			const std::string_view row_prefix = page == magic_page ? "spell_" : "effect_";
			const int selected = m_dev_selected_row[dev_slot(page)];
			for (std::size_t i = 0; i < items.size(); ++i)
			{
				if (!m_dev_rows.item_visible(static_cast<int>(i)))
				{
					continue;
				}
				add_widget_value(out, std::string(row_prefix) + items[i], widget_kind::list_item, items[i],
				                 m_dev_rows.item_rect(static_cast<int>(i)),
				                 std::string(checkbox_value(static_cast<int>(i) == selected)));
			}
			const bool blend_allowed = page != magic_page;
			for (int i = 0; i < static_cast<int>(dev_button_labels.size()); ++i)
			{
				const bool is_clear = static_cast<dev_button>(i) == dev_button::clear;
				add_widget_value(out, std::string(dev_button_ids[i]), widget_kind::button, dev_button_labels[i],
				                 m_dev_buttons[static_cast<std::size_t>(i)].bounds(),
				                 std::string(checkbox_value(dev_button_is_lit(static_cast<dev_button>(i)))),
				                 is_clear || blend_allowed);
			}
			return;
		}

		// The BOOK page.
		if (m_studying)
		{
			layout_study_toggle(footer);
			// STUDY MODE: the auto-advance toggle, in the same "study_" widget family as the rows below - a
			// checkbox rather than a list_item, since it is not one of the shop's spells.
			add_widget_value(out, "study_auto_advance", widget_kind::checkbox,
			                 lang::get("spellbook.study.auto_advance"), m_study_toggle.bounds(),
			                 std::string(checkbox_value(m_study_toggle.value())));
		}
		layout_circle_cells(circle_strip_footer(footer));
		// Rows report the name AS DRAWN - resolved through the content cache, raw fallback and
		// all - because a report that said something the screen does not is worse than no report.
		namespace loc = hb::shared::game::localization;
		const content_localization& strings = ctx.content.localization();
		for (std::size_t i = 0; i < m_visible.size(); ++i)
		{
			if (!m_book_rows.item_visible(static_cast<int>(i)))
			{
				continue;
			}
			const rect row = m_book_rows.item_rect(static_cast<int>(i));
			const spell_book_entry& entry = m_spells[m_visible[i]];
			if (m_studying)
			{
				// study rows are `study_<internal name>`, valued with their state, enabled only where a click acts
				// (a learnable row opens the confirm, reported as shop_confirm.yes / .no)
				std::string state = agent_study_state(entry);
				add_widget_value(out, "study_" + entry.id, widget_kind::list_item,
				                 strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id),
				                 row, std::move(state),
				                 entry.study == spell_study_state::learnable);
				continue;
			}
			add_widget_value(out, "spell_" + entry.id, widget_kind::list_item,
			                 strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id),
			                 row, std::string(checkbox_value(static_cast<int>(m_visible[i]) == m_selected_index)),
			                 entry.lock == spell_text::spell_lock::none);
		}
		// the circle strip: ten text controls, reported as tabs because that is what they are - one page each
		for (int i = 0; i < circle_count; ++i)
		{
			add_widget_value(out, "circle" + std::to_string(first_circle + i), widget_kind::tab,
			                 std::to_string(first_circle + i), m_circle_cells[i],
			                 std::string(checkbox_value((first_circle + i) == m_circle)));
		}
	}

#endif // DEF_CLAUDE_TESTING

	void spell_book_dialog::cancel_page_press()
	{
		m_study_toggle.cancel_press();
		m_pressed_circle = -1; // the circle strip commits nothing
		for (kit_button& button : m_dev_buttons)
		{
			button.cancel_press();
		}
	}

} // namespace hb::client
