#include "spell_book_dialog.h"

#include "asset_ids.h"   // ui_widgets frames (the dev kit buttons)
#include "content_box.h" // draw_kit_button + the shared rounded tooltip chrome
#include "content_cache.h"
#include "font.h"
#include "font_cache.h"
#include "graphics_settings.h" // effective_ui_scale - the density a dialog actually draws at
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "shop_confirm_dialog.h" // study mode: the Yes / No learn confirm reuses the shop's modal
#include "shop_dialog.h"         // study mode: draw_gold_price / gold_price_width - the shop's own price read-out
#include "sound_manager.h"
#include "tooltip_style.h"
#include "ui_colors.h"

#include "shared/game/localization.h" // the 'spell.<entity>.<field>' key shape

#include <algorithm>
#include <array>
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
	namespace
	{

		// --- the book page -----------------------------------------------------------------------------------
		// The name column is the constraint the design measured (spells.md 4.25): the longest 1999 spell name
		// sets at 133 logical px in black_chancery at the size below, so 207 leaves the longest name a third of
		// the column spare and the row is bounded VERTICALLY instead - which is why the circle strip, not the
		// name, is what can widen the panel.
		constexpr int name_column_width = 207;
		constexpr int mana_column_width = 34; // three digits of avqest plus air; the cost is right-aligned in it
		constexpr int column_gap = 8;
		constexpr int row_pad_x = 8;
		constexpr int row_pad_top = 3;
		constexpr int row_pad_bottom = 5;
		constexpr int element_indent = 12; // the element line sits in from the name, as a subordinate of it
		// Rows shown before the page scrolls. EIGHT, because the full 1999 catalogue's deepest circle holds
		// exactly eight: 64 spells over ten circles, five of which (2, 3, 5, 6, 7) land on 8 and none of which
		// exceeds it. A page of 8 therefore shows every circle whole and the common case never scrolls - the
		// wheel over the list only becomes a scroll gesture if a circle ever grows past this (see
		// handle_page_event's wheel).
		//
		// The row could NOT be condensed to buy the eighth inside the old panel, and the numbers say why: a row
		// is row_pad_top(3) + name(19) + element(11) + row_pad_bottom(5) = 38 logical px, the two text lines sit
		// flush (sub_y = name_y + m_name_line, zero leading), so the only slack in it is the 8 px of padding.
		// Eight rows in the old 266 px list needs a 33 px row - 5 of those 8 px gone, leaving 3 px between one
		// row's element line and the next row's name. That is the two faces' ink boxes touching, so the panel
		// grows by one row (38 px) instead.
		constexpr int visible_rows = 8;

		// The three faces a row draws with. Heights are LOGICAL px, asked of the cache rather than resampled off
		// a pinned binding at another size (coding_standards.md sect. 14).
		//   name    - black_chancery (font_face::damage), the calligraphic face 4.26 puts every spell name in
		//   element - the pinned dialog label face (body at 11), reused rather than baked again
		//   mana    - avqest (font_face::title): the numerals, whose whole reason for being a second face is that
		//             black_chancery's old-style figures wander 254/1000 em off the baseline and a column of them
		//             reads as broken
		constexpr float name_face_height = 19.0f;
		constexpr float mana_face_height = 14.0f;

		// --- the circle strip --------------------------------------------------------------------------------
		// Plain text, not buttons: ten numerals equally spaced across the FULL panel width, with real padding at
		// the sides and below so the strip reads as the foot of the panel rather than as a row jammed against its
		// border. The panel WIDENS to fit them (see on_open) - the strip never wraps.
		constexpr int strip_pad_x = 10;
		constexpr int strip_pad_top = 6;
		constexpr int strip_pad_bottom = 8;
		constexpr int strip_min_cell = 18; // the narrowest a numeral cell may get before the panel has to grow
		constexpr color strip_separator{90, 78, 60, 180}; // the thin rule above the band

		// How long the cursor must REST on a row before its tooltip appears (spells.md 4.28). Deliberately
		// longer than the settings hint's 0.45 s dwell: a hint annotates the row the cursor is already reading,
		// while this is a full inspect panel that must not flash past as the mouse crosses the list.
		constexpr double tooltip_dwell_seconds = 1.0;

		constexpr color row_hover{255, 255, 255, 38};    // faint wash under the hovered row
		constexpr color row_selected{120, 180, 255, 74}; // the armed row stays lit

		// study mode: the air between a row's INT and SPI requirement figures on the element line
		constexpr int requirement_gap = 6;

		// study mode: the auto-advance toggle's row, pinned above the circle strip. Side padding matches the
		// strip's own (strip_pad_x) so the two bands read as one footer rather than two unrelated ones; the
		// vertical padding is its own constant because the row's height is measured from the checkbox art and
		// the label face rather than borrowed from a font metric the way the strip's is.
		constexpr int study_toggle_pad_x = strip_pad_x;
		constexpr int study_toggle_pad_y = 4;

		constexpr int view_height = 480; // the in-game UI view is 480 tall; its width fills the window

		// --- the dev pages (DEF_CLAUDE_TESTING) ---------------------------------------------------------------
		constexpr int dev_row_height = 16;
		constexpr int dev_text_pad_x = 6;
		constexpr int kit_btn_w = 44; // the kit_btn_xs baked art, measured rather than guessed
		constexpr int kit_btn_h = 17;
		constexpr int dev_btn_gap = 4;
		constexpr int dev_footer_pad = 3;
		constexpr int dev_footer_height = dev_footer_pad * 2 + kit_btn_h * 2 + dev_btn_gap;
		constexpr std::array<std::string_view, 5> dev_button_labels{"Clear", "Def", "Add", "Alpha", "None"};

	} // namespace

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
		// open on the LOWEST circle that actually holds a spell, so a book whose owner has only circle-8
		// spells does not open on an empty page 0 and read as empty
		int lowest = last_circle;
		for (const spell_book_entry& entry : m_spells)
		{
			lowest = std::min(lowest, std::clamp(entry.circle, first_circle, last_circle));
		}
		m_circle = m_spells.empty() ? first_circle : lowest;
		rebuild_visible();
		set_size(260, 340); // placeholder; on_open fits the panel to its content
		center_in(640, 480);
	}

	void spell_book_dialog::measure_metrics(screen_context& ctx)
	{
		// Measured ONCE, at open. font_cache reports metrics in LOGICAL units and a TrueType advance is
		// exactly linear in the bake size, so the density these are measured at cannot move the answer -
		// which is what lets the measure happen here instead of inside render.
		//
		// It still asks at the DIALOG density render will draw at, rather than at 1.0. The answer would be
		// the same either way; the atlas would not. A measure at 1.0 bakes a second black_chancery atlas
		// nothing ever draws from, which then sits in the lazy set until an eviction takes it - a pure cost
		// for an identical number.
		const float ui_scale = effective_ui_scale(ctx.graphics.ui_scale);
		font& name_font = ctx.fonts.at(font_face::damage, name_face_height, ui_scale);
		m_name_line = name_font.get_line_height();
		m_element_line = ctx.dialog_font_label.get_line_height();
		m_circle_line = ctx.dialog_font_title.get_line_height();
		m_row_height = row_pad_top + m_name_line + m_element_line + row_pad_bottom;

		// STUDY MODE's auto-advance row: tall enough for the taller of the checkbox art and the label's own
		// line, plus breathing room on both sides - measured once here rather than guessed as a literal, same
		// as every other row height on this page (coding_standards.md sect. 14). Sized whether or not this book
		// is studying: a normal book never lays the row out, but the constructor's shared spells vector means
		// there is no separate "studying" measure pass to skip it from.
		const auto checkbox_frame = ctx.ui_widgets[ui_widgets::content_box].get_frame(ui_widgets::checkbox_box);
		m_study_toggle_row_height =
			std::max(static_cast<int>(checkbox_frame.logical_height()), m_element_line) + 2 * study_toggle_pad_y;

		// The list wants name + gap + mana; the strip wants ten cells plus its side padding; and the TITLE wants
		// a plate wide enough for its own text, because the plate stretches to the title rather than clipping it
		// (content_box.h, dialog::title_content_width). The WIDEST of the three decides the panel, which is the
		// "never wraps - the panel widens instead" rule as arithmetic. The title only ever wins while STUDYING:
		// "Spells" asks for nothing, "Spells - studying with <teacher>" asks for a good deal more.
		const int list_width = row_pad_x * 2 + name_column_width + column_gap + mana_column_width;
		const int strip_width = strip_pad_x * 2 + circle_count * strip_min_cell;
		m_content_width = std::max({list_width, strip_width, title_content_width(ctx)});
	}

	void spell_book_dialog::on_open(screen_context& ctx)
	{
		measure_metrics(ctx);
		const int strip_height = 1 + strip_pad_top + m_circle_line + strip_pad_bottom;
		set_content_size(m_content_width, visible_rows * m_row_height + strip_height, ctx);
		center_in(ctx.target.ui_width(), view_height);
	}

	void spell_book_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		// the tooltip dwell: moving to another row restarts the clock, so a tooltip only ever belongs to the
		// row the cursor has actually settled on
		if (m_hover_row != m_timed_row)
		{
			m_timed_row = m_hover_row;
			m_hover_seconds = 0.0;
		}
		else if (m_hover_row >= 0)
		{
			m_hover_seconds += step_seconds;
		}
	}

	void spell_book_dialog::clear_hover()
	{
		m_hover_row = -1;
		m_hover_circle = -1;
		m_pressed_circle = -1;
		m_timed_row = -1;
		m_hover_seconds = 0.0;
		m_dev_hover_row = -1;
		m_dev_hover_button = -1;
	}

	void spell_book_dialog::clear_selection()
	{
		m_selected_index = -1;
		m_dev_selected_row[0] = -1;
		m_dev_selected_row[1] = -1;
	}

	std::optional<int> spell_book_dialog::next_learnable_circle(const std::vector<spell_book_entry>& spells,
	                                                            int from)
	{
		// searches from + 1, from + 2, ... wrapping past last_circle back to first_circle, and stopping once it
		// has looked at every circle once (circle_count steps) - see the callers for why this one scan serves
		// both of them.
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
		// carry the arm across by IDENTITY: a rebuilt list may hold a new row, or re-gate one, so the index
		// that pointed at the armed spell before is not the index that points at it now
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
		m_hover_row = -1;
		m_timed_row = -1;
		m_hover_seconds = 0.0;
		rebuild_visible();

		// AUTO-ADVANCE (magic-shop.md 5c.1, PM amendment 2026-09-15): only after a LEARN, only while studying,
		// and only with the footer toggle on - a stat or gold refresh must never page the book out from under a
		// player who is simply reading it. m_visible is already this circle's rows (rebuild_visible above), so
		// the "does it still hold one" check is a scan of what is already on screen, not a second full pass.
		if (after_learn && m_studying && m_study_toggle.value())
		{
			const bool still_learnable = std::any_of(m_visible.begin(), m_visible.end(), [this](std::size_t index)
			{ return m_spells[index].study == spell_study_state::learnable; });
			if (!still_learnable)
			{
				if (const std::optional<int> next = next_learnable_circle(m_spells, m_circle); next.has_value())
				{
					m_circle = *next;
					rebuild_visible();
				}
				// nothing anywhere left to learn: stay exactly where the learn left the book (the toggle's OFF
				// behaviour, and sect. 5c.1's original line either way).
			}
		}
	}

	void spell_book_dialog::begin_study(std::string title, std::vector<spell_book_entry> rows, bool auto_advance)
	{
		// THE BOOK BECOMES A SHOP, AND A SHOP NEVER ARMS (magic-shop.md 5c.1): whatever was lit is dropped here as
		// the screen drops its own arm, so a purchase click can never start a wind-up.
		m_studying = true;
		m_title = std::move(title);
		m_spells = std::move(rows);
		clear_selection();
		m_study_toggle.set_value(auto_advance);
		// OPEN WHERE THE PLAYER CAN ACT: the lowest circle holding a spell they can learn right now, so a
		// character with every low circle known does not open on a page of rows it cannot buy. With nothing
		// learnable anywhere, circle 0 - the start of the scale, not an arbitrary page. Searched from
		// last_circle, so the wrap starts the scan at circle 0 and next_learnable_circle's "next" order (0, 1,
		// 2, ...) is simply "the lowest circle with one anywhere" - the same helper the auto-advance toggle
		// reuses rather than a second copy of this rule.
		m_circle = next_learnable_circle(m_spells, last_circle).value_or(first_circle);
		rebuild_visible();
	}

	std::vector<std::string> spell_book_dialog::tab_labels() const
	{
#ifdef DEF_CLAUDE_TESTING
		// the dev pages are HIDDEN while studying (magic-shop.md 5c.1): a studying book is a shop, and an effect
		// browser under it would arm what the study forbids. The strip is built once at the first draw, which is
		// why begin_study runs on a freshly minted book.
		if (m_studying)
		{
			return {};
		}
		// dev-only tabs, and deliberately literal: they name a debug harness that never reaches a player, so
		// they are not lang.json's business (a release build has neither page and shows no tab strip at all)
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
		m_hover_row = -1;
		m_timed_row = -1;
		m_hover_seconds = 0.0;
	}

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

	int spell_book_dialog::row_at(int local_y) const
	{
		if (m_row_height <= 0)
		{
			return -1;
		}
		const int row = (local_y - m_top_y) / m_row_height;
		return (row >= 0 && row < static_cast<int>(m_visible.size())) ? row : -1;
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

	void spell_book_dialog::layout_page(int /*page*/, const rect& area, int top_y, screen_context& /*ctx*/)
	{
		m_area = area; // the scroll viewport (the base already carves the footer out of it)
		m_top_y = top_y;
	}

	void spell_book_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			font& body = ctx.dialog_font_regular;
			const std::vector<std::string>& items = dev_page_items(page);
			const int selected = m_dev_selected_row[page == magic_page ? 1 : 0];
			for (std::size_t i = 0; i < items.size(); ++i)
			{
				const int row_y = m_top_y + static_cast<int>(i) * dev_row_height;
				if (row_y + dev_row_height < area.y || row_y > area.y + area.height)
				{
					continue; // scrolled out of the viewport
				}
				const rect row{area.x, row_y, area.width, dev_row_height};
				if (static_cast<int>(i) == selected)
				{
					target.fill_rect(row, row_selected);
				}
				else if (static_cast<int>(i) == m_dev_hover_row)
				{
					target.fill_rect(row, row_hover);
				}
				const int text_y = row_y + (dev_row_height - body.get_line_height()) / 2;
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
		static_cast<void>(ctx.fonts.at(font_face::damage, name_face_height, ui_scale));
		static_cast<void>(ctx.fonts.at(font_face::title, mana_face_height, ui_scale));
		font& name_font = ctx.fonts.at(font_face::damage, name_face_height, ui_scale);
		font& mana_font = ctx.fonts.at(font_face::title, mana_face_height, ui_scale);
		font& element_font = ctx.dialog_font_label;

		namespace loc = hb::shared::game::localization;
		const content_localization& strings = ctx.content.localization();
		const int mana_right = area.x + area.width - row_pad_x;

		for (std::size_t i = 0; i < m_visible.size(); ++i)
		{
			const int row_y = m_top_y + static_cast<int>(i) * m_row_height;
			if (row_y + m_row_height < area.y || row_y > area.y + area.height)
			{
				continue; // scrolled out of the viewport
			}
			const spell_book_entry& entry = m_spells[m_visible[i]];
			// A STUDYING BOOK DRAWS THE SHOP'S PRESENTATION ON EVERY ROW (magic-shop.md sect. 5) - the player's
			// own known rows included. The study tail (the price, "Known" or "Not for sale", plus the
			// requirement) takes the place of the mana and the lock reason, so a row that is already in the book
			// says so instead of reading as one more thing to buy. A row is DIMMED when nothing can be done with
			// it: known or not for sale while studying, locked in the normal book.
			const bool studying = m_studying;
			const bool dimmed = studying ? (entry.study == spell_study_state::known ||
			                                entry.study == spell_study_state::not_for_sale)
			                             : entry.lock != spell_text::spell_lock::none;
			const rect row{area.x, row_y, area.width, m_row_height};
			if (static_cast<int>(m_visible[i]) == m_selected_index)
			{
				target.fill_rect(row, row_selected);
			}
			else if (static_cast<int>(i) == m_hover_row)
			{
				target.fill_rect(row, row_hover);
			}

			// THE NAME is server-authored content: resolved every render through the cache, falling back to
			// the RAW internal name, so an un-localized book reads `blizzard` on purpose (.claude/design/decisions.md,
			// "Localization splits by ORIGIN") and a live cache push re-localizes it on the next frame.
			const std::string display_name =
				strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id);
			const int name_y = row_y + row_pad_top;
			name_font.draw_text(target, display_name, area.x + row_pad_x, name_y,
			                    dimmed ? ui_colors::spell_disabled : ui_colors::panel_body);

			// the mana cost, right-aligned on the name's own line, in the numeral face. A STUDYING book draws its
			// study state here instead, on every row (render_study_tail): the book is a shop, and what a spell
			// costs to CAST is not what the player is being asked to decide.
			if (!studying && entry.mana > 0)
			{
				const std::string cost = std::to_string(entry.mana);
				const int cost_x = mana_right - mana_font.measure_text(cost);
				// nudge the numerals onto the name's optical baseline: the two faces have different line
				// heights, so aligning their TOPS would leave the cost floating above the name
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
			// ...and the REASON it is locked, right-aligned on the same line. The row stays visible with its
			// reason on it (4.17): losing the INT disables a spell, it never unlearns it. While STUDYING the
			// requirement FIGURES say the same thing in the same place, and say it for every row, so the word
			// would only be repeating them.
			if (!studying && dimmed)
			{
				const std::string reason = spell_text::lock_reason(entry.lock);
				if (!reason.empty())
				{
					const int reason_x = mana_right - element_font.measure_text(reason);
					element_font.draw_text(target, reason, reason_x, sub_y, ui_colors::spell_disabled);
				}
			}
			if (studying)
			{
				render_study_tail(target, ctx, entry, mana_right, name_y, sub_y);
			}
		}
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
		// THE NAME LINE'S END: the row's STUDY STATE, where the normal book's mana sits. A for-sale row shows its
		// price through the shop's own read-out (draw_gold_price - the coin, the grouped figure, red when the
		// player cannot pay), so a price reads the same in the book as on Marta's counter. The two states that
		// are not a purchase say so in words in the same place: a spell already in the book, and one the shop
		// lists but never sells.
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
			draw_gold_price(target, ctx, right - gold_price_width(ctx, entry.price), label_y, entry.price,
			                !entry.gold_unmet);
		}

		// THE ELEMENT LINE'S END: the requirement, INT and then SPI where the spell has one - on EVERY row, so the
		// page reads as one table rather than two. Each figure is its own run so an unmet one draws red ON ITS OWN
		// (magic-shop.md sect. 5): the red is the answer to "why can I not buy this", and a row short on SPI alone
		// must not accuse its INT. A dimmed row's met figures dim with it; an unmet one still reddens, because a
		// spell already learned whose INT has since been spent elsewhere is exactly what a player needs told.
		const auto figure_ink = [dimmed](bool unmet)
		{
			return unmet    ? tooltip_style::restriction_color
			       : dimmed ? ui_colors::spell_disabled
			                : ui_colors::panel_body;
		};
		std::string spirit_text;
		if (entry.required_spirit > 0)
		{
			spirit_text = std::vformat(lang::get("spellbook.study.requires_spirit"),
			                           std::make_format_args(entry.required_spirit));
		}
		std::string int_text;
		if (entry.required_int > 0)
		{
			int_text = std::vformat(lang::get("spellbook.study.requires_int"), std::make_format_args(entry.required_int));
		}
		// the element line's own face (the pinned dialog label face), right-aligned from SPI back to INT
		int x = right;
		if (!spirit_text.empty())
		{
			x -= label.measure_text(spirit_text);
			label.draw_text(target, spirit_text, x, sub_y, figure_ink(entry.spirit_unmet));
			x -= requirement_gap;
		}
		if (!int_text.empty())
		{
			x -= label.measure_text(int_text);
			label.draw_text(target, int_text, x, sub_y, figure_ink(entry.int_unmet));
		}
	}

	void spell_book_dialog::open_learn_confirm(const spell_book_entry& entry, screen_context& ctx)
	{
		// THE SHOP'S OWN CONFIRM, with a spell for its subject: the title, the prompt, the spell's name where an
		// item's would sit, and the price in the shop's price box. Nothing is asked of the server until Yes
		// (magic-shop.md sect. 4 - a spell cannot be sold back, and prices reach 45,000).
		namespace loc = hb::shared::game::localization;
		shop_confirm_spec spec;
		spec.title = std::string(lang::get("spellbook.study.confirm_title"));
		spec.prompt = std::string(lang::get("spellbook.study.confirm_prompt"));
		spec.subject_name = ctx.content.localization().resolve(loc::ns_spell, entry.id, loc::field_name, entry.id);
		spec.price = entry.price;
		spec.show_skip = false;
		// The confirm holds a COPY of the screen's callback and the spell id - never this book - because it is a
		// window of its own and can outlive the book (a server end closes the book under an open confirm).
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
			const int slot = page == magic_page ? 1 : 0;
			if (incoming.type == event_type::mouse_move)
			{
				m_dev_hover_row = -1;
				if (m_area.contains(incoming.x, incoming.y))
				{
					const int row = (incoming.y - m_top_y) / dev_row_height;
					if (row >= 0 && row < static_cast<int>(items.size()))
					{
						m_dev_hover_row = row;
					}
				}
				return false;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
			    m_area.contains(incoming.x, incoming.y))
			{
				const int row = (incoming.y - m_top_y) / dev_row_height;
				if (row >= 0 && row < static_cast<int>(items.size()))
				{
					m_dev_selected_row[slot] = row;
					m_dev_selected_row[1 - slot] = -1;
					m_selected_index = -1; // arming a dev row disarms the book (one thing casts per click)
					ctx.audio.play_ui_click();
					const std::string& id = items[static_cast<std::size_t>(row)];
					if (page == magic_page)
					{
						if (m_callbacks.on_select_spell)
						{
							// spell_id 0: the dev Magic page lists spells.json DISPLAY entries, most of which no
							// server spell exists for. It arms the visual and sends no cast request.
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
			// THE WHEEL IS REGION-AWARE, and the base's own routing is what makes it so: the page scroll gets
			// first refusal and takes the wheel ONLY when the cursor is over the list viewport AND the list
			// overflows it (scroll_view::handle_event tests both). Everything else reaches here - the circle
			// strip, which is a FOOTER band outside that viewport, and a list short enough to fit - and pages
			// by CIRCLE, which stays the book's primary gesture. With eight rows on the page no circle in the
			// catalogue overflows, so today the wheel pages circles wherever it is spun, exactly as before;
			// the day a ninth spell lands in a circle, the wheel over its list scrolls it and the strip below
			// still pages.
			//
			// Paging does NOT wrap: scrolling past 9 stays on 9 (4.25). A wrap would make the strip's two ends
			// adjacent, and the strip's whole job is to be a scale with ends. One notch, one circle - and an
			// event carrying several notches moves that many, so a fast flick pages as far as it was spun
			// rather than one page per event.
			set_circle(m_circle - incoming.wheel); // wheel up (+) = toward circle 0
			return true;
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_hover_row = m_area.contains(incoming.x, incoming.y) ? row_at(incoming.y) : -1;
			return false;
		}
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			// a press that began on a numeral and released OFF the strip never reaches the footer handler, so
			// the held state has to be dropped here or a numeral stays drawn pressed for good
			m_pressed_circle = -1;
			return false;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		    m_area.contains(incoming.x, incoming.y))
		{
			const int row = row_at(incoming.y);
			if (row < 0)
			{
				return false;
			}
			const std::size_t index = m_visible[static_cast<std::size_t>(row)];
			if (m_studying)
			{
				// THE BOOK IS A SHOP UNTIL THE STUDY ENDS (magic-shop.md 5c.1): nothing arms. A learnable row opens
				// the confirm; a known row, a short one (the red figure is the answer) and a not-for-sale one are
				// shown and inert.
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
			m_dev_selected_row[0] = -1;
			m_dev_selected_row[1] = -1;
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
		const int top = footer.y + 1 + strip_pad_top;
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
			return dev_footer_height;
		}
#else
		static_cast<void>(page);
#endif
		const int strip_height = 1 + strip_pad_top + m_circle_line + strip_pad_bottom;
		// STUDY MODE grows the footer by the auto-advance row, pinned above the strip (magic-shop.md 5c.1, PM
		// amendment 2026-09-15). The normal book never lays this row out, so its height never changes for it.
		return m_studying ? strip_height + m_study_toggle_row_height : strip_height;
	}

	void spell_book_dialog::render_page_footer(renderer& target, int page, const rect& footer,
	                                           screen_context& ctx)
	{
		target.fill_rect(rect{footer.x, footer.y, footer.width, 1}, strip_separator);
#ifdef DEF_CLAUDE_TESTING
		if (page != book_page)
		{
			layout_dev_buttons(footer);
			sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
			for (int i = 0; i < static_cast<int>(dev_button_labels.size()); ++i)
			{
				const auto which = static_cast<dev_button>(i);
				if (page == magic_page && which != dev_button::clear)
				{
					continue; // the blend override is effect-preview only
				}
				draw_kit_button(target, buttons, ctx.dialog_font_label, m_dev_button_rects[i],
				                dev_button_labels[i], ui_widgets::kit_btn_xs_normal, m_dev_hover_button == i,
				                dev_button_is_lit(which));
			}
			return;
		}
#else
		static_cast<void>(page);
#endif

		if (m_studying)
		{
			// the auto-advance toggle draws its own label; the row needs no caller-drawn text beside it, unlike
			// the sound page's bare ticks (settings_dialog), which sit next to a slider that already has one.
			layout_study_toggle(footer);
			m_study_toggle.render(target, ctx.ui_widgets[ui_widgets::content_box], ctx.dialog_font_label,
			                      lang::get("spellbook.study.auto_advance"));
		}
		layout_circle_cells(circle_strip_footer(footer));
		font& numerals = ctx.dialog_font_title; // avqest, the LINING-figure face (4.26)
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
			layout_dev_buttons(footer);
			const bool blend_allowed = page != magic_page;
			if (incoming.type == event_type::mouse_move)
			{
				m_dev_hover_button = -1;
				for (int i = 0; i < static_cast<int>(dev_button_labels.size()); ++i)
				{
					if (!blend_allowed && static_cast<dev_button>(i) != dev_button::clear)
					{
						continue;
					}
					if (m_dev_button_rects[i].contains(incoming.x, incoming.y))
					{
						m_dev_hover_button = i;
						break;
					}
				}
				return false;
			}
			if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
			{
				return false;
			}
			for (int i = 0; i < static_cast<int>(dev_button_labels.size()); ++i)
			{
				const auto which = static_cast<dev_button>(i);
				if ((!blend_allowed && which != dev_button::clear) ||
				    !m_dev_button_rects[i].contains(incoming.x, incoming.y))
				{
					continue;
				}
				ctx.audio.play_ui_click();
				switch (which)
				{
				case dev_button::clear:
					clear_selection();
					if (m_callbacks.on_clear)
					{
						m_callbacks.on_clear();
					}
					break;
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
				if (which != dev_button::clear && m_callbacks.on_set_blend)
				{
					m_callbacks.on_set_blend(m_blend);
				}
				return true;
			}
			return false;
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
		if (active_page() != book_page || m_hover_row < 0 || m_hover_seconds < tooltip_dwell_seconds)
		{
			return;
		}
		if (m_hover_row >= static_cast<int>(m_visible.size()))
		{
			return;
		}
		draw_row_tooltip(target, ctx, m_spells[m_visible[static_cast<std::size_t>(m_hover_row)]]);
	}

	void spell_book_dialog::draw_row_tooltip(renderer& target, screen_context& ctx,
	                                         const spell_book_entry& entry) const
	{
		// THE ITEM TOOLTIP'S DESIGN, not a lookalike (4.28): every colour, padding, radius and gap below comes
		// from tooltip_style.h, which is the item tooltip's own set. Exactly one binding differs - the name
		// pins to the calligraphic face - and the name/body ratio does not follow the item scales, because a
		// face with no bold has to build its hierarchy out of size (tooltip_style.h, spell_*_scale).
		namespace ts = tooltip_style;
		const float overlay_scale = target.active_ui_scale();
		const ts::fonts faces = ts::bind_fonts(ctx, overlay_scale, font_face::damage, ts::spell_name_scale,
		                                       ts::spell_stat_scale, ts::spell_desc_scale);
		font& name_font = faces.name;
		font& stat_font = faces.stat;
		font& body_font = faces.desc;

		namespace loc = hb::shared::game::localization;
		const content_localization& strings = ctx.content.localization();
		const std::string display_name = strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id);
		const std::string display_desc =
			strings.resolve(loc::ns_spell, entry.id, loc::field_description, entry.description);

		// LISTED: mana, element, required INT, required SPI (4.29). Each is a "Label: value" row from
		// lang.json; an absent value returns "" and is simply not drawn - which is why the SPI row costs
		// nothing on the spells that have no spirit gate, i.e. all of them but the resurrection line.
		const std::string mana_str = spell_text::mana_line(entry.mana);
		const std::string element_str = spell_text::element_line(entry.element);
		const std::string int_str = spell_text::required_int_line(entry.required_int);
		const std::string spirit_str = spell_text::required_spirit_line(entry.required_spirit);
		// A row in the NORMAL book reddens only the gate that LOCKED it (below), which is the one reason its grey
		// states. A row at a TEACHER reddens each figure it falls short of, because that row draws every unmet
		// figure red and the tooltip must say the same thing the row does.
		const bool int_unmet =
			m_studying ? entry.int_unmet : entry.lock == spell_text::spell_lock::insufficient_int;
		const bool spirit_unmet =
			m_studying ? entry.spirit_unmet : entry.lock == spell_text::spell_lock::insufficient_spirit;

		// WOVEN: the description's named placeholders, resolved against what the client actually holds. The
		// three listed values are always available; anything else rides on the row.
		std::vector<spell_text::description_value> values;
		values.reserve(entry.description_values.size() + 3);
		values.emplace_back("mana", std::to_string(entry.mana));
		values.emplace_back("required_int", std::to_string(entry.required_int));
		values.emplace_back("required_spirit", std::to_string(entry.required_spirit));
		values.emplace_back("element", spell_text::element_name(entry.element));
		values.insert(values.end(), entry.description_values.begin(), entry.description_values.end());
		const std::vector<spell_text::description_span> spans = spell_text::weave(display_desc, values);
		const int desc_wrap_width = static_cast<int>(static_cast<float>(ts::desc_wrap) / ts::spell_desc_scale);
		const std::vector<std::vector<spell_text::description_span>> lines = spell_text::wrap_spans(
			spans, desc_wrap_width,
			[&body_font](std::string_view piece) { return body_font.measure_text(piece); });

		// STUDY MODE FOOTER: a last line naming what this row costs or says - the price, or "Known" / "Not for
		// sale" - so a player deciding what to buy sees it in the tooltip without reading the row (the user's
		// ask). Built from study_state_label and draw_gold_price, the SAME two calls the row's own tail draws
		// with (render_study_tail), so a tooltip and its row can never disagree. The normal book never sets
		// m_studying, so its tooltip carries no footer and is otherwise UNCHANGED. Drawn at the row's own
		// (unscaled) label face rather than the tooltip's post-scaled faces, because draw_gold_price always
		// draws at that face and the two would otherwise sit at different sizes on the same line.
		font& footer_font = ctx.dialog_font_label;
		const std::string_view footer_label = m_studying ? study_state_label(entry) : std::string_view{};
		const bool footer_priced = m_studying && footer_label.empty();
		const bool has_footer = m_studying;
		const int footer_h = has_footer ? footer_font.get_line_height() : 0;
		int footer_w = 0;
		if (has_footer)
		{
			footer_w = footer_priced ? gold_price_width(ctx, entry.price) : footer_font.measure_text(footer_label);
		}

		const bool has_name = !display_name.empty();
		const bool has_stats =
			!mana_str.empty() || !element_str.empty() || !int_str.empty() || !spirit_str.empty();
		const bool has_desc = !lines.empty();
		if (!has_name && !has_stats && !has_desc && !has_footer)
		{
			return;
		}
		// the footer separates from whatever is above it with the same gap-rule-gap the description uses to
		// separate from the stats; with nothing above (a bare footer) it needs no leading rule of its own
		const bool footer_needs_rule = has_name || has_stats || has_desc;

		const int name_h = ts::scaled_height(name_font, ts::spell_name_scale);
		const int stat_h = ts::scaled_height(stat_font, ts::spell_stat_scale);
		const int line_h = ts::scaled_height(body_font, ts::spell_desc_scale);

		int content_w = has_name ? ts::scaled_width(name_font, display_name, ts::spell_name_scale) : 0;
		content_w = std::max(content_w, ts::scaled_width(stat_font, mana_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::scaled_width(stat_font, element_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::scaled_width(stat_font, int_str, ts::spell_stat_scale));
		content_w = std::max(content_w, ts::scaled_width(stat_font, spirit_str, ts::spell_stat_scale));
		for (const std::vector<spell_text::description_span>& line : lines)
		{
			int width = 0;
			for (const spell_text::description_span& run : line)
			{
				width += ts::scaled_width(body_font, run.text, ts::spell_desc_scale);
			}
			content_w = std::max(content_w, width);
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
			         (spirit_str.empty() ? 0 : stat_h);
		}
		if (has_desc)
		{
			box_h += 2 * ts::section_gap + 1 + static_cast<int>(lines.size()) * line_h; // gap + divider + gap
		}
		if (has_footer)
		{
			box_h += (footer_needs_rule ? 2 * ts::section_gap + 1 : 0) + footer_h; // gap + divider + gap, or bare
		}
		box_h += ts::pad_y;
		const int box_w = content_w + 2 * ts::pad_x;

		// anchor near the cursor, clamped to the UI view - the bounds are the pre-image of the view under the
		// active scale-about-cursor scope, the same helper the item tooltip places itself with
		const overlay_bounds x_range =
			cursor_overlay_bounds(overlay_scale, ctx.mouse_x, box_w, ctx.target.ui_width());
		const overlay_bounds y_range = cursor_overlay_bounds(overlay_scale, ctx.mouse_y, box_h, view_height);
		const int box_x = std::clamp(ctx.mouse_x + ts::cursor_offset, x_range.low, x_range.high);
		const int box_y = std::clamp(ctx.mouse_y + ts::cursor_offset, y_range.low, y_range.high);

		const rect box{box_x, box_y, box_w, box_h};
		fill_rounded_rect(target, box, ts::corner_radius, ts::fill_color);
		stroke_rounded_rect(target, box, ts::corner_radius, ts::border_color);

		const int text_x = box_x + ts::pad_x;
		int y = box_y + ts::pad_y;
		if (has_name)
		{
			name_font.draw_text_scaled(target, display_name, static_cast<float>(text_x), static_cast<float>(y),
			                           ts::spell_name_scale, ts::name_color);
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
				stat_font.draw_text_scaled(target, text, static_cast<float>(text_x), static_cast<float>(y),
				                           ts::spell_stat_scale, ink);
				y += stat_h;
			};
			stat_row(mana_str, ts::stat_color);
			// the element row carries the element's own colour: it is the same palette the row line and the
			// floating damage number draw from, so the tooltip cannot say a different element than the row
			stat_row(element_str, ui_colors::element_color(entry.element));
			// a requirement the player VIOLATES is what tooltip_style::restriction_color already means. In the
			// NORMAL book only the gate that actually locked the row reddens: with both unmet the lock names INT,
			// and reddening the SPI row too would claim two reasons where the greyed row states one. While
			// STUDYING both redden, because the row itself reddens both (render_study_tail).
			stat_row(int_str, int_unmet ? ts::restriction_color : ts::stat_color);
			stat_row(spirit_str, spirit_unmet ? ts::restriction_color : ts::stat_color);
		}
		if (has_desc)
		{
			y += ts::section_gap;
			target.fill_rect(rect{text_x, y, box_w - 2 * ts::pad_x, 1}, ts::divider_color);
			y += 1 + ts::section_gap;
			for (const std::vector<spell_text::description_span>& line : lines)
			{
				float x = static_cast<float>(text_x);
				for (const spell_text::description_span& run : line)
				{
					body_font.draw_text_scaled(target, run.text, x, static_cast<float>(y),
					                           ts::spell_desc_scale,
					                           run.emphasis ? ts::desc_value_color : ts::desc_color);
					x += static_cast<float>(ts::scaled_width(body_font, run.text, ts::spell_desc_scale));
				}
				y += line_h;
			}
		}
		if (has_footer)
		{
			if (footer_needs_rule)
			{
				y += ts::section_gap;
				target.fill_rect(rect{text_x, y, box_w - 2 * ts::pad_x, 1}, ts::divider_color);
				y += 1 + ts::section_gap;
			}
			if (footer_priced)
			{
				draw_gold_price(target, ctx, text_x, y, entry.price, !entry.gold_unmet);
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

	void spell_book_dialog::layout_dev_buttons(const rect& footer)
	{
		const int row1_y = footer.y + dev_footer_pad;
		const int row2_y = row1_y + kit_btn_h + dev_btn_gap;
		const int blend_span = 4 * kit_btn_w + 3 * dev_btn_gap;
		const int blend_x0 = footer.x + (footer.width - blend_span) / 2;
		const int stride = kit_btn_w + dev_btn_gap;
		m_dev_button_rects[static_cast<int>(dev_button::blend_default)] =
			rect{blend_x0, row1_y, kit_btn_w, kit_btn_h};
		m_dev_button_rects[static_cast<int>(dev_button::blend_add)] =
			rect{blend_x0 + stride, row1_y, kit_btn_w, kit_btn_h};
		m_dev_button_rects[static_cast<int>(dev_button::blend_alpha)] =
			rect{blend_x0 + 2 * stride, row1_y, kit_btn_w, kit_btn_h};
		m_dev_button_rects[static_cast<int>(dev_button::blend_none)] =
			rect{blend_x0 + 3 * stride, row1_y, kit_btn_w, kit_btn_h};
		m_dev_button_rects[static_cast<int>(dev_button::clear)] =
			rect{footer.x + (footer.width - kit_btn_w) / 2, row2_y, kit_btn_w, kit_btn_h};
	}

	bool spell_book_dialog::dev_button_is_lit(dev_button which) const
	{
		switch (which)
		{
		case dev_button::clear:
			return m_selected_index >= 0 || m_dev_selected_row[0] >= 0 || m_dev_selected_row[1] >= 0;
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

	void spell_book_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		const int page = active_page();
		// the footer band is laid out by RENDER, not by layout_page, so a window asked about before its first
		// draw would report a row of empty rects. Rebuild it from the base's own band (dialog::agent_footer_rect
		// is that computation, kept beside render's) exactly as render does.
		const rect footer = agent_footer_rect(ctx);
		if (page != book_page)
		{
			layout_dev_buttons(footer);
			// the dev lists: rows are named by the EFFECT or SPELL id they arm, not by row number - an id is
			// stable across a re-ordered or grown catalog, a row index across neither. Only the rows inside
			// the viewport are reported, the same clip the render draws through.
			const std::vector<std::string>& items = dev_page_items(page);
			const std::string_view row_prefix = page == magic_page ? "spell_" : "effect_";
			const int selected = m_dev_selected_row[page == magic_page ? 1 : 0];
			for (std::size_t i = 0; i < items.size(); ++i)
			{
				const int row_y = m_top_y + static_cast<int>(i) * dev_row_height;
				if (row_y + dev_row_height < m_area.y || row_y > m_area.y + m_area.height)
				{
					continue;
				}
				add_widget_value(out, std::string(row_prefix) + items[i], widget_kind::list_item, items[i],
				                 rect{m_area.x, row_y, m_area.width, dev_row_height},
				                 std::string(checkbox_value(static_cast<int>(i) == selected)));
			}
			const std::array<std::string_view, 5> dev_ids{"clear", "blend_default", "blend_add", "blend_alpha",
			                                              "blend_none"};
			const bool blend_allowed = page != magic_page;
			for (int i = 0; i < static_cast<int>(dev_button_labels.size()); ++i)
			{
				const bool is_clear = static_cast<dev_button>(i) == dev_button::clear;
				add_widget_value(out, std::string(dev_ids[i]), widget_kind::button, dev_button_labels[i],
				                 m_dev_button_rects[i],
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
			const int row_y = m_top_y + static_cast<int>(i) * m_row_height;
			if (row_y + m_row_height < m_area.y || row_y > m_area.y + m_area.height)
			{
				continue;
			}
			const spell_book_entry& entry = m_spells[m_visible[i]];
			if (m_studying)
			{
				// STUDY ROWS (magic-shop.md 5c.1): `study_<internal name>`, every row of the page, known ones too.
				// The value is the row's STATE - known / learnable / not_for_sale, or short_of with the figures it
				// falls short of (short_of:int+gold) - so a script can assert the red figures without a screenshot.
				// Enabled only where a click does something: a learnable row, which opens the confirm whose buttons
				// report as shop_confirm.yes / shop_confirm.no.
				std::string state;
				switch (entry.study)
				{
				case spell_study_state::learnable:
					state = "learnable";
					break;
				case spell_study_state::not_for_sale:
					state = "not_for_sale";
					break;
				case spell_study_state::short_of:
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
					state = "short_of:" + figures;
					break;
				}
				case spell_study_state::known:
				default:
					state = "known";
					break;
				}
				add_widget_value(out, "study_" + entry.id, widget_kind::list_item,
				                 strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id),
				                 rect{m_area.x, row_y, m_area.width, m_row_height}, std::move(state),
				                 entry.study == spell_study_state::learnable);
				continue;
			}
			add_widget_value(out, "spell_" + entry.id, widget_kind::list_item,
			                 strings.resolve(loc::ns_spell, entry.id, loc::field_name, entry.id),
			                 rect{m_area.x, row_y, m_area.width, m_row_height},
			                 std::string(checkbox_value(static_cast<int>(m_visible[i]) == m_selected_index)),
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

} // namespace hb::client
