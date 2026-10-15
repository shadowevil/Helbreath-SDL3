#include "chat_dialog.h"

#include "emoji_store.h"
#include "font.h"
#include "font_cache.h"
#include "game_settings.h" // chat_font_offset (HB-0610)
#include "graphics_settings.h"
#include "lang.h"
#include "screen.h"
#include "sound_manager.h"
#include "ui_colors.h"
#include "ui_chat_log.h"
#include "ui_icon_button.h"
#include "ui_icons.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <format>

namespace hb::client
{
	using chat_history_file::line_channel;

	chat_dialog::chat_dialog(chat_overlay& chat)
		: closable_dialog(dialog_id::chat, std::string(lang::get(id_title)), dialog_tier::normal)
		, m_chat(chat)
	{
		for (std::size_t channel = 0; channel < m_chips.size(); ++channel)
		{
			m_chips[channel].set_label(std::string(lang::get(filter_label_ids[channel])));
			m_chips[channel].set_ink(filter_ink(channel));
			m_chips[channel].set_metrics(m_filter_metrics);
		}
		sync_chips_from_filter();
		set_size(default_content_width, default_content_height); // on_open fits it to the chrome
		center_in(dialog_classic_view_width, dialog_view_height);
	}

	namespace
	{
		bool same_rect(const rect& a, const rect& b)
		{
			return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
		}
	} // namespace

	void chat_dialog::sync_chips_from_filter()
	{
		for (std::size_t channel = 0; channel < m_chips.size(); ++channel)
		{
			m_chips[channel].set_on(m_chat.history_filters()[channel]);
		}
	}

	color chat_dialog::filter_ink(std::size_t channel)
	{
		switch (static_cast<line_channel>(channel))
		{
		case line_channel::say:
			return ui_colors::chat_say;
		case line_channel::faction:
			return ui_colors::chat_faction;
		case line_channel::system:
			return ui_colors::chat_notice;
		}
		return ui_colors::chat_say;
	}

	const chat_dialog::dialog_faces& chat_dialog::faces(screen_context& ctx) const
	{
		if (!m_faces)
		{
			font_cache& cache = ctx.fonts;
			const auto pinned = [&cache](font_face face, float height) -> font&
			{
				return cache.pin(face, height, font_density::dialog);
			};
			m_faces.emplace(dialog_faces{
				pinned(font_face::general, chat_face_dialog_height_for(m_face_offset)), ctx.dialog_font_label,
				pinned(font_face::general, chat_face_dialog_height_for(m_face_offset) + recent_pill_face_extra),
				pinned(font_face::general, m_chip_metrics.face_height),
				pinned(font_face::general, m_filter_metrics.face_height),
				pinned(font_face::emoji, emoji_store::emoji_face_height), pinned(font_face::icons, icon_button_em)});
		}
		return *m_faces;
	}

	void chat_dialog::on_open(screen_context& ctx)
	{
		set_content_size(default_content_width, default_content_height, ctx);
		center_in(ctx.target.ui_width(), dialog_view_height);
		m_input = std::make_unique<message_input>(ctx.dialog_font_label, hb::shared::net::chat_wire_text_size);
		m_input->set_placeholder(std::string(lang::get(id_placeholder)));
		m_input->field().set_syntax(rich_text::typed_syntax);
		// the new input is unplaced and the chips may have moved: nothing counts as seated
		m_chips_scale = 0.0f;
		m_placed_header = rect{};
		m_placed_footer = rect{};
		m_placed_footer_scale = 0.0f;
		m_chip_word.clear();
		m_input->field().set_visible_limit(hb::shared::net::chat_text_size);
		sync_chips_from_filter();
		m_following = true;
		m_settle = true;
		m_built_revision = never_built; // build against the live history on the first layout
	}

	void chat_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_input)
		{
			m_input->update(step_seconds);
		}
	}

	void chat_dialog::clear_hover()
	{
		event away{};
		away.type = event_type::mouse_move;
		away.x = -1;
		away.y = -1;
		for (toggle_chip& chip : m_chips)
		{
			bool unchanged = false;
			chip.handle_event(away, unchanged);
		}
		m_recent_pill.clear_pointer();
	}

	std::vector<std::string> chat_dialog::tab_labels() const
	{
		return {std::string(lang::get(id_tab_chat)), std::string(lang::get(id_tab_messages)),
		        std::string(lang::get(id_tab_social))};
	}

	//========================================================================
	// the history cache (one layout per line, rebuilt only when something moved)
	//========================================================================

	bool chat_dialog::built_for(int viewport_width, const screen_context& ctx) const
	{
		return m_built_revision == m_chat.history_revision() && m_built_filter == m_chat.history_filters()
		       && m_built_width == viewport_width && m_built_scale == effective_ui_scale(ctx.graphics.ui_scale);
	}

	bool chat_dialog::ensure_built(int viewport_width, screen_context& ctx)
	{
		if (built_for(viewport_width, ctx))
		{
			return false;
		}
		rebuild(viewport_width, ctx);
		return true;
	}

	void chat_dialog::rebuild(int viewport_width, screen_context& ctx)
	{
		const dialog_faces& face_set = faces(ctx);
		const rich_text::faces rich{face_set.body, nullptr, nullptr, &face_set.emoji};
		const float scale = effective_ui_scale(ctx.graphics.ui_scale);
		m_time_width = face_set.body.measure_text(time_sample) + time_gap;
		m_row_pitch = chat_line_height_in_dialog_for(m_face_offset);
		// the rail's room is held back from the text whether or not the rail is showing, so a line never wraps
		// under it and the wrap does not depend on the overflow
		const int text_width = std::max(1, viewport_width - scrollbar_reserve - 2 * log_pad_x - m_time_width);
		if (viewport_width != m_built_width || scale != m_built_scale)
		{
			m_cache.clear(); // every layout was for another width or face
		}

		++m_generation;
		// the old rows, to find what was evicted above the reader (only meaningful at the same width and face)
		const bool same_layout = viewport_width == m_built_width && scale == m_built_scale;
		std::vector<shown_line> previous = std::move(m_shown);
		const int previous_offset = m_log_area.y - m_log_top;
		m_shown.clear();
		m_shown.reserve(m_chat.history().size());
		int top = 0;
		const chat_overlay::filter_set& filters = m_chat.history_filters();
		for (const chat_overlay::chat_line& line : m_chat.history())
		{
			// hidden lines are laid out too, so toggling a chip back on costs no layout
			auto [slot, added] = m_cache.try_emplace(line.serial);
			if (added)
			{
				slot->second.laid = rich_text::layout(m_chat.compose(line), rich, text_width);
			}
			slot->second.generation = m_generation;
			if (!filters[static_cast<std::size_t>(line.channel)])
			{
				continue;
			}
			shown_line shown;
			shown.serial = line.serial;
			shown.time = line.clock;
#ifdef DEF_CLAUDE_TESTING
			shown.label = line.notice ? line.text : "[" + line.speaker_name + "]: " + line.text;
#endif
			shown.channel = line.channel;
			shown.own = line.own;
			shown.notice = line.notice;
			shown.cached = &slot->second;
			shown.top = top;
			shown.height = std::max(1, static_cast<int>(slot->second.laid.rows.size())) * m_row_pitch;
			top += shown.height;
			m_shown.push_back(std::move(shown));
		}
		m_pending_shift = 0;
		if (same_layout)
		{
			for (const shown_line& old : previous)
			{
				const auto kept = m_cache.find(old.serial);
				const bool evicted = kept == m_cache.end() || kept->second.generation != m_generation;
				if (evicted && old.top + log_pad_y + old.height <= previous_offset)
				{
					m_pending_shift += old.height; // it sat wholly above the view: the content moves up by its height
				}
			}
		}
		if (m_cache.size() > m_chat.history().size())
		{
			std::erase_if(m_cache, [this](const auto& entry) { return entry.second.generation != m_generation; });
		}
		m_content_height = top > 0 ? top + 2 * log_pad_y : 0;
		m_built_revision = m_chat.history_revision();
		m_built_filter = filters;
		m_built_width = viewport_width;
		m_built_scale = scale;
	}

	//========================================================================
	// page 0 layout and drawing
	//========================================================================

	int chat_dialog::page_content_height(int page) const
	{
		return page == chat_page ? m_content_height : 0;
	}

	void chat_dialog::sync_face(screen_context& ctx)
	{
		const int wanted = clamp_chat_font_offset(ctx.game.chat_font_offset);
		if (wanted == m_face_offset)
		{
			return;
		}
		// one re-measure per change: new faces, every cached layout, and the header seated off the face's cap height
		m_face_offset = wanted;
		m_faces.reset();
		m_cache.clear();
		m_built_revision = never_built;
		m_placed_header = rect{};
		m_row_pitch = chat_line_height_in_dialog_for(wanted);
		// the typed line follows the chat size too: its row grows with the pitch, and the footer re-seats so the
		// input takes the new message face (the overlay's input line does the same)
		m_footer_input_height = std::max(footer_input_stock_height, m_row_pitch + footer_input_pitch_extra);
		m_placed_footer = rect{};
		m_placed_footer_scale = 0.0f;
	}

	void chat_dialog::before_page_bands(screen_context& ctx)
	{
		sync_face(ctx);
	}

	void chat_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		m_log_area = area;
		m_log_top = top_y;
		if (page != chat_page)
		{
			return;
		}
		m_overflowing = m_content_height > area.height;
		const int viewport_width = area.width + (m_overflowing ? scrollbar_reserve : 0);
		// The scroll still holds the height of the last build here, so this is the reader's position BEFORE the
		// change: at the end, the view stays at the end after it; scrolled up, it is left where it is.
		const bool rebuilt = ensure_built(viewport_width, ctx);
		const bool viewport_changed = area.height != m_viewport_height;
		m_viewport_height = area.height;
		if (rebuilt && m_pending_shift > 0 && !m_following)
		{
			shift_page_scroll(chat_page, -m_pending_shift); // eviction above must not move what the reader is reading
		}
		m_pending_shift = 0;
		if (rebuilt || viewport_changed)
		{
			// the scroll sees the new content height only next pass: a follower pins now and again then
			m_settle = true;
			if (m_following)
			{
				pin_to_end();
			}
		}
		else if (m_settle)
		{
			m_settle = false;
			if (m_following)
			{
				if (page_scroll_target(chat_page) == m_pinned_target)
				{
					pin_to_end(); // nothing moved it: go to the true end
				}
				else
				{
					m_following = page_at_end(chat_page); // a manual scroll in this pass wins
				}
			}
			// not following: the clamp of a shrunk content is never a return to the bottom
		}
		else
		{
			// otherwise the scroll position is the reader's: away from the end is a manual scroll (follow off),
			// back at the end is a return (follow on)
			m_following = page_at_end(chat_page);
		}
		place_recent_pill(area, ctx);
	}

	void chat_dialog::pin_to_end()
	{
		scroll_page_to_end(chat_page);
		m_pinned_target = page_scroll_target(chat_page);
	}

	void chat_dialog::place_recent_pill(const rect& area, screen_context& ctx)
	{
		if (m_following)
		{
			m_recent_pill.hide();
			return;
		}
		const float scale = effective_ui_scale(ctx.graphics.ui_scale);
		bool appeared = false;
		if (!m_recent_pill.shown() || scale != m_pill_scale)
		{
			const dialog_faces& face_set = faces(ctx);
			m_recent_pill.set_style(prominent_return_pill);
			m_recent_pill.set_text(std::string(lang::get(id_recent)), {}, {});
			m_recent_pill.set_icon(ui_icons::arrow_down);
			m_recent_pill.measure(face_set.pill, &face_set.icons);
			m_pill_scale = scale;
			appeared = true;
		}
		m_recent_pill.set_origin(area.x + (area.width - m_recent_pill.bounds().width) / 2,
		                         area.y + area.height - m_recent_pill.bounds().height - recent_pill_margin);
		if (appeared)
		{
			int pointer_x = 0;
			int pointer_y = 0;
			cursor_local_point(ctx, pointer_x, pointer_y);
			m_recent_pill.update_hover(pointer_x, pointer_y); // it can appear under a pointer that is not moving
		}
	}

	void chat_dialog::render_page_overlay(renderer& target, int page, screen_context& ctx)
	{
		if (page != chat_page || !m_recent_pill.shown())
		{
			return;
		}
		const dialog_faces& face_set = faces(ctx);
		m_recent_pill.render(target, face_set.pill, &face_set.icons);
	}

	void chat_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page != chat_page)
		{
			return; // Messages and Social show an empty pane
		}
		const dialog_faces& face_set = faces(ctx);
		const rich_text::faces rich{face_set.body, nullptr, nullptr, &face_set.emoji};
		const int first_y = m_log_top + log_pad_y;
		for (const shown_line& line : m_shown)
		{
			const int line_top = first_y + line.top;
			if (line_top + line.height < area.y)
			{
				continue;
			}
			if (line_top > area.y + area.height)
			{
				break;
			}
			const color ink = ui_colors::chat_line_ink(line.notice, line.own, line.channel == line_channel::faction);
			// the stamp leads the first row only: a continuation row can never pass for a fresh line
			draw_chat_stamp(target, face_set.body, m_row_pitch, line.time, area.x + log_pad_x, line_top,
			                ui_colors::bubble_time, ui_colors::text_shadow);
			for (std::size_t row = 0; row < line.cached->laid.rows.size(); ++row)
			{
				draw_chat_row(target, line.cached->laid, row, rich, face_set.body, m_row_pitch,
				              static_cast<float>(area.x + log_pad_x + m_time_width),
				              line_top + static_cast<int>(row) * m_row_pitch, ink, ui_colors::text_shadow, 1.0);
			}
		}
	}

	//========================================================================
	// header (filter chips) and footer (channel chip + input)
	//========================================================================

	int chat_dialog::page_header_height(int page) const
	{
		return page == chat_page ? band_inner : 0;
	}

	int chat_dialog::page_header_rise(int page) const
	{
		return page == chat_page ? band_rise : 0;
	}

	int chat_dialog::page_footer_height(int page) const
	{
		return page == chat_page ? m_footer_input_height + 2 * footer_pad_y : 0;
	}

	void chat_dialog::place_header(const rect& header, screen_context& ctx)
	{
		const float scale = effective_ui_scale(ctx.graphics.ui_scale);
		if (scale == m_chips_scale && same_rect(header, m_placed_header))
		{
			return; // seated already: re-seated only when the band moves or the scale does
		}
		if (scale != m_chips_scale)
		{
			const dialog_faces& face_set = faces(ctx);
			for (toggle_chip& chip : m_chips)
			{
				chip.measure(face_set.filter_chip);
			}
			m_chips_scale = scale;
		}
		m_placed_header = header;
		// centred between the visible top of the dark content (the header band starts at the frame border's inner
		// edge) and the first log row's CAP TOP: the viewport top, the log pad, the row's text offset, then down the
		// ascent to the baseline and back up the capital height
		const dialog_faces& face_set = faces(ctx);
		const int dark_top = header.y;
		const int viewport_top = header.y + header.height;
		const float baseline = static_cast<float>(viewport_top + log_pad_y +
		                                          chat_row_text_offset(face_set.body, m_row_pitch)) +
		                       face_set.body.get_ascent();
		const float cap_top = baseline - cap_height_share * chat_face_dialog_height_for(m_face_offset);
		const int chip_y = dark_top + static_cast<int>(std::lround(
			                       (cap_top - static_cast<float>(dark_top) - static_cast<float>(m_filter_metrics.height)) * centre_share));
		int x = header.x + chip_spacing;
		for (toggle_chip& chip : m_chips)
		{
			chip.set_origin(x, chip_y);
			x += chip.width() + chip_spacing;
		}
	}

	void chat_dialog::render_page_header(renderer& target, int page, const rect& header, screen_context& ctx)
	{
		if (page != chat_page)
		{
			return;
		}
		place_header(header, ctx);
		const dialog_faces& face_set = faces(ctx);
		for (const toggle_chip& chip : m_chips)
		{
			chip.render(target, face_set.filter_chip);
		}
	}

	bool chat_dialog::handle_page_header_event(const event& incoming, int page, const rect& header, screen_context& ctx)
	{
		if (page != chat_page || !is_mouse_event(incoming))
		{
			return false;
		}
		place_header(header, ctx);
		bool consumed = false;
		for (std::size_t channel = 0; channel < m_chips.size(); ++channel)
		{
			bool changed = false;
			consumed = m_chips[channel].handle_event(incoming, changed) || consumed;
			if (changed)
			{
				m_chat.set_history_filter(static_cast<line_channel>(channel), m_chips[channel].on());
			}
		}
		return consumed;
	}

	chat_overlay::channel_chip chat_dialog::input_chip() const
	{
		// a leading '/' makes the line a command, as in the input line
		if (m_input && !m_input->empty()
		    && m_input->field().get_value().front() == hb::shared::game::chat_command_prefix)
		{
			return m_chat.command_chip();
		}
		return m_chat.current_chip();
	}

	void chat_dialog::place_footer(const rect& footer, screen_context& ctx)
	{
		if (!m_input)
		{
			return;
		}
		const dialog_faces& face_set = faces(ctx);
		const chat_overlay::channel_chip chip = input_chip();
		const float scale = effective_ui_scale(ctx.graphics.ui_scale);
		if (m_chip_word == chip.word && scale == m_placed_footer_scale && same_rect(footer, m_placed_footer))
		{
			return; // seated already: re-seated when the band, the scale or the channel word moves
		}
		if (m_chip_word != chip.word || scale != m_placed_footer_scale)
		{
			m_chip_word = std::string(chip.word);
			m_chip_width = measure_chip(face_set.chip, chip.word, m_chip_metrics);
		}
		m_placed_footer = footer;
		m_placed_footer_scale = scale;
		const int row_y = footer.y + footer_pad_y;
		m_channel_chip = rect{footer.x + footer_pad_x, row_y + (m_footer_input_height - m_chip_metrics.height) / 2,
		                      m_chip_width, m_chip_metrics.height};
		const int input_x = m_channel_chip.x + m_chip_width + input_chip_gap;
		m_input->set_bounds(rect{input_x, row_y, std::max(1, footer.x + footer.width - footer_pad_x - input_x),
		                         m_footer_input_height});
		m_input->set_font(face_set.body);
		m_input->field().set_emoji_face(&face_set.emoji);
	}

	void chat_dialog::render_page_footer(renderer& target, int page, const rect& footer, screen_context& ctx)
	{
		if (page != chat_page || !m_input)
		{
			return;
		}
		place_footer(footer, ctx);
		const dialog_faces& face_set = faces(ctx);
		const chat_overlay::channel_chip chip = input_chip();
		draw_chip(target, face_set.chip, m_channel_chip, chip.word, chip.ink, chip_look::outline, false, m_chip_metrics);
		m_input->render(target, face_set.label, face_set.icons);
	}

	bool chat_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx)
	{
		if (page != chat_page || !m_input || !is_mouse_event(incoming))
		{
			return false;
		}
		place_footer(footer, ctx);
		bool submitted = false;
		const bool consumed = m_input->handle_event(incoming, submitted);
		if (submitted)
		{
			send();
		}
		return consumed;
	}

	void chat_dialog::send()
	{
		if (m_chat.send_typed(m_input->field().get_value()))
		{
			m_input->field().clear();
		}
	}

	bool chat_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		if (page != chat_page || !m_input)
		{
			return false;
		}
		if (is_mouse_event(incoming))
		{
			bool activated = false;
			const bool consumed = m_recent_pill.handle_event(incoming, activated);
			if (activated)
			{
				ctx.audio.play_ui_click();
				m_following = true; // back to the newest line; the next layout pass keeps it there
				m_settle = true;
				scroll_page_to_end(chat_page);
				m_recent_pill.hide();
			}
			if (consumed)
			{
				return true;
			}
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			bool submitted = false;
			m_input->handle_event(incoming, submitted); // a press on the log unfocuses the input
			return false;
		}
		const bool typed = incoming.type == event_type::text_input;
		const bool key = incoming.type == event_type::key_down && incoming.key != key_code::escape;
		if (!m_input->is_active() || (!typed && !key))
		{
			return false; // Escape belongs to the window; keys are ours only while the input has focus
		}
		if (typed && m_input->field().get_caret() == 0 && incoming.text.size() == 1
		    && m_chat.take_invoker(incoming.text.front()))
		{
			return true; // an invoker at position zero latches its channel and never enters the line
		}
		if (key && incoming.key == key_code::backspace && m_input->empty())
		{
			m_chat.press_empty_backspace(incoming.repeat);
			return true;
		}
		bool submitted = false;
		m_input->handle_event(incoming, submitted);
		if (submitted)
		{
			send();
		}
		return true; // every key, so the world's letter hotkeys cannot fire mid-sentence
	}

#ifdef DEF_CLAUDE_TESTING
	void chat_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		if (active_page() != chat_page || !m_input)
		{
			return;
		}
		place_header(agent_header_rect(ctx), ctx);
		for (std::size_t channel = 0; channel < m_chips.size(); ++channel)
		{
			add_widget_value(out, std::string(filter_widget_ids[channel]), widget_kind::checkbox,
			                 m_chips[channel].label(), m_chips[channel].bounds(),
			                 std::string(m_chips[channel].on() ? checkbox_on_value : checkbox_off_value));
		}
		place_footer(agent_footer_rect(ctx), ctx);
		add_widget(out, "channel", widget_kind::button, m_chip_word, m_channel_chip, false);
		add_widget_value(out, "input", widget_kind::text_field, {}, m_input->field_bounds(),
		                 m_input->field().get_value());
		add_widget(out, "send", widget_kind::button, {}, m_input->send_bounds(), !m_input->empty());
		if (m_recent_pill.shown())
		{
			add_widget(out, "recent", widget_kind::button, lang::get(id_recent), m_recent_pill.bounds());
		}
		const rect viewport = agent_scroll_viewport(ctx);
		const int first_y = m_log_top + log_pad_y;
		for (std::size_t index = 0; index < m_shown.size(); ++index)
		{
			const shown_line& line = m_shown[index];
			const rect box{m_log_area.x, first_y + line.top, m_log_area.width, line.height};
			add_widget_value(out, std::format("line{}", index), widget_kind::list_item, line.label, box, line.time);
			out.back().visible = box.y >= viewport.y && box.y + box.height <= viewport.y + viewport.height;
		}
	}
#endif

} // namespace hb::client
