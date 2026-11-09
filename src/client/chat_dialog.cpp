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
#include <cmath>
#include <format>

namespace hb::client
{
	using chat_history_file::line_channel;

	chat_dialog::chat_dialog(chat_overlay& chat, social_book& social)
		: closable_dialog(dialog_id::chat, std::string(lang::get(id_title)), dialog_tier::normal)
		, m_chat(chat)
		, m_messages(chat)
		, m_social(social)
	{
		m_picker.set_chat_line(true); // its lines go out through the chat overlay's send
		// a friend's message button opens that conversation in the Messages tab
		m_social.m_on_message = [this](const std::string& name)
		{
			select_tab(messages_page);
			m_messages.open_conversation(name);
		};
		for (std::size_t channel = 0; channel < m_chips.size(); ++channel)
		{
			m_chips[channel].set_label(std::string(lang::get(filter_label_ids[channel])));
			m_chips[channel].set_ink(filter_ink(channel));
			m_chips[channel].set_metrics(m_filter_metrics);
		}
		sync_chips_from_filter();
		measure_list_popups();
		set_size(default_content_width, default_content_height); // on_open fits it to the chrome
		center_in(dialog_classic_view_width, dialog_view_height);
	}

	chat_dialog::~chat_dialog()
	{
		// the overlay must never hold the field, picker or palette of a dialog that is gone (in_game_screen closes this
		// dialog before its overlay dies, so m_chat is alive here)
		if (m_input)
		{
			m_chat.detach_input(&m_input->field());
		}
	}

	void chat_dialog::sync_chips_from_filter()
	{
		for (std::size_t channel = 0; channel < m_chips.size(); ++channel)
		{
			m_chips[channel].set_on(m_chat.history_filters()[channel]);
		}
	}

	color chat_dialog::filter_ink(std::size_t channel)
	{
		// a filter chip wears the ink its channel's lines are drawn in (someone else's line, for faction)
		const auto which = static_cast<line_channel>(channel);
		return ui_colors::chat_line_ink(which == line_channel::system, false, which == line_channel::faction,
		                                which == line_channel::whisper);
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
				pinned(font_face::emoji, emoji_store::emoji_face_height), pinned(font_face::icons, icon_button_em),
				pinned(font_face::general, chip_face_height * chat_to_dialog_units)});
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
		// HB-0612: the input runs the overlay input line's own behaviour on this field, with this dialog's two lists
		m_chat.attach_input(chat_overlay::input_surface{&m_input->field(), &m_picker, &m_palette,
		                                                [this]() { refresh_palette(); },
		                                                [this]() { return active_page() == chat_page; }});
		sync_chips_from_filter();
		m_following = true;
		m_settle = true;
		m_built_revision = never_built; // build against the live history on the first layout
		m_messages.open(ctx);
		m_messages_badge = 0;
		m_social.open(ctx);
	}

	void chat_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		if (m_input)
		{
			m_input->update(step_seconds);
			sync_focus(); // the overlay may have put the line away (a send, Escape, a reply) or the hide just landed
		}
		m_messages.update(step_seconds, active_page() == messages_page);
		m_social.update(step_seconds, active_page() == social_page);
		// the Messages tab carries the unread count, so a whisper is seen from the Chat tab too
		if (const int unread = m_chat.whispers().total_unread(); unread != m_messages_badge)
		{
			m_messages_badge = unread;
			set_tab_badge(messages_page, unread);
		}
	}

	void chat_dialog::dismiss()
	{
		if (m_messages.input().active())
		{
			m_messages.input().blur();
			return;
		}
		if (m_social.input().active())
		{
			m_social.input().blur();
			return;
		}
		closable_dialog::dismiss();
	}

	//========================================================================
	// the attached input (HB-0612)
	//========================================================================

	void chat_dialog::sync_focus()
	{
		if (!m_input)
		{
			return;
		}
		if (active_page() != chat_page && m_input->is_active())
		{
			m_input->set_active(false); // Messages or Social shows: the hidden input lets go of the keyboard
		}
		const bool focused = m_input->is_active();
		if (focused && !m_chat.attached_input_open())
		{
			m_chat.open_attached_input();
		}
		else if (!focused && m_chat.attached_input_open())
		{
			m_chat.blur_attached_input();
		}
	}

	void chat_dialog::blur_on_outside_press(const screen_context& ctx, const event& press)
	{
		if (press.type != event_type::mouse_button_down || press.button != mouse_button::left)
		{
			return;
		}
		int local_x = 0;
		int local_y = 0;
		screen_point_local(ctx, press.x, press.y, local_x, local_y);
		m_messages.input().blur_unless_on(local_x, local_y);
		m_social.input().blur_unless_on(local_x, local_y);
		if (!m_input || !m_input->is_active())
		{
			return;
		}
		const bool on_list = m_palette.contains(local_x, local_y) ||
		                     (m_picker.panel().width > 0 && m_picker.panel().contains(local_x, local_y));
		if (m_input->bounds().contains(local_x, local_y) || on_list)
		{
			return; // the input's own controls, or a list that handles the press itself
		}
		m_input->set_active(false);
		sync_focus();
	}

	void chat_dialog::measure_list_popups()
	{
		list_popup_metrics base{};
		base.row_height = chat_overlay::picker_row_height_for(m_face_offset);
		m_list_popup_metrics = scaled_list_popup_metrics(base, chat_to_dialog_units);
		m_palette.invalidate();
	}

	void chat_dialog::refresh_palette()
	{
		if (!m_faces || m_palette_width <= 0)
		{
			return; // not laid out yet: the first render builds it
		}
		m_chat.refresh_palette(m_palette, command_palette::faces{m_faces->body, m_faces->palette_small, m_faces->emoji},
		                       m_list_popup_metrics, m_palette_scale, m_palette_width);
	}

	list_popup_anchor chat_dialog::list_popup_anchor_now() const
	{
		// over the input row, the footer's width; never above the log's top, so both lists stay inside the window
		const int edge_y = m_input ? m_input->bounds().y : m_placed_footer.y;
		return list_popup_anchor{m_placed_footer.x + footer_band_pad, m_palette_width, edge_y, list_popup_direction::up,
		                       std::max(0, edge_y - m_log_area.y)};
	}

	void chat_dialog::render_list_popups(renderer& target, const dialog_faces& face_set)
	{
		if (!m_input || !m_chat.attached_input_open())
		{
			m_palette.hide();
			return; // a put-away line shows neither list (the picker closed with it)
		}
		// (the palette was refreshed before the footer drew, this frame)
		const list_popup_anchor anchor = list_popup_anchor_now();
		// the emoji list owns the space while it is up, as on the input line
		if (m_chat.command_mode() && !m_picker.is_open())
		{
			m_palette.render(target, command_palette::faces{face_set.body, face_set.palette_small, face_set.emoji}, anchor,
			                 m_list_popup_metrics, m_chat.command_strip_text(), m_chat.command_waiting());
		}
		else
		{
			m_palette.hide();
		}
		m_picker.render(target, emoji_picker::faces{face_set.body, face_set.emoji}, anchor, m_list_popup_metrics);
	}

	bool chat_dialog::page_has_open_list_popup(int page) const
	{
		return page == chat_page && (m_palette.panel().width > 0 || m_picker.panel().width > 0);
	}

	bool chat_dialog::page_has_open_popup(int page) const
	{
		return page == social_page && m_social.has_open_popup();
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
		m_messages.clear_hover();
		m_social.clear_hover();
	}

	void chat_dialog::render_cursor_overlay(renderer& target, screen_context& ctx, const tooltip_style::scope& tip)
	{
		if (active_page() != social_page)
		{
			return;
		}
		int local_x = 0;
		int local_y = 0;
		cursor_local_point(ctx, local_x, local_y);
		m_social.render_tip(target, ctx, tip, local_x, local_y);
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
			shown.text = &line.text;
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
		measure_list_popups(); // the lists' rows ride the chat pitch too
	}

	void chat_dialog::before_page_bands(screen_context& ctx)
	{
		sync_face(ctx);
	}

	void chat_dialog::layout_page(int page, const rect& area, int top_y, screen_context& ctx)
	{
		m_log_area = area;
		m_log_top = top_y;
		if (page == messages_page)
		{
			m_messages.layout(area, ctx);
			return;
		}
		if (page == social_page)
		{
			m_social.layout(area, ctx);
			return;
		}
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
			m_recent_pill.set_text(lang::get(id_recent));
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
		if (page != chat_page)
		{
			m_palette.hide();
			if (page == social_page)
			{
				m_social.render_overlay(target, ctx);
			}
			return;
		}
		const dialog_faces& face_set = faces(ctx);
		if (m_recent_pill.shown())
		{
			m_recent_pill.render(target, face_set.pill, &face_set.icons);
		}
		render_list_popups(target, face_set); // over the log and the pill, opening up from the input
	}

	void chat_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page == messages_page)
		{
			m_messages.render(target, ctx);
			return;
		}
		if (page == social_page)
		{
			m_social.render(target, ctx);
			return;
		}
		const dialog_faces& face_set = faces(ctx);
		const rich_text::faces rich{face_set.body, nullptr, nullptr, &face_set.emoji};
		const int first_y = m_log_top + log_pad_y;
		int pointer_x = 0;
		int pointer_y = 0;
		cursor_local_point(ctx, pointer_x, pointer_y);
		const bool pointer_in_log = area.contains(pointer_x, pointer_y);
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
			const color ink = ui_colors::chat_line_ink(line.notice, line.own, line.channel == line_channel::faction,
			                                           line.channel == line_channel::whisper);
			// the stamp leads the first row only: a continuation row can never pass for a fresh line
			draw_chat_stamp(target, face_set.body, m_row_pitch, line.time, area.x + log_pad_x, line_top,
			                ui_colors::secondary_ink, ui_colors::text_shadow);
			if (pointer_in_log && line.text != nullptr && pointer_y >= line_top && pointer_y < line_top + line.height)
			{
				// HB-0844: a link under the pointer is the hovered one (its tooltip draws with the world's)
				const auto row = static_cast<std::size_t>((pointer_y - line_top) / m_row_pitch);
				const int text_left = area.x + log_pad_x + m_time_width;
				if (const std::uint32_t uiid =
				        chat_link_book::link_at(*line.text, line.cached->laid, row, pointer_x - text_left);
				    uiid != 0)
				{
					m_chat.links().hover(uiid);
				}
			}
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
		return page == chat_page ? footer_band_height(m_footer_input_height) : 0;
	}

	void chat_dialog::place_header(const rect& header, screen_context& ctx)
	{
		const float scale = effective_ui_scale(ctx.graphics.ui_scale);
		if (scale == m_chips_scale && header == m_placed_header)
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
		// the overlay's latch: a consumed '/' shows the command chip, as on the input line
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
		if (m_chip_word == chip.word && scale == m_placed_footer_scale && footer == m_placed_footer)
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
		// the lists span the footer's width; a new column or scale re-lays the palette out (refresh_palette's stamp)
		m_palette_width = std::max(1, footer.width - 2 * footer_band_pad);
		m_palette_scale = scale;
		const int row_y = footer.y + footer_band_pad;
		m_channel_chip = rect{footer.x + footer_band_pad, row_y + (m_footer_input_height - m_chip_metrics.height) / 2,
		                      m_chip_width, m_chip_metrics.height};
		const int input_x = m_channel_chip.x + m_chip_width + input_chip_gap;
		m_input->set_bounds(rect{input_x, row_y, std::max(1, footer.x + footer.width - footer_band_pad - input_x),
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
		refresh_palette(); // before the grey completion is drawn, so it is never a keystroke behind
		const chat_overlay::channel_chip chip = input_chip();
		draw_chip(target, face_set.chip, m_channel_chip, chip.word, chip.ink, chip_look::outline, false, m_chip_metrics);
		// as on the input line: the typed text in the channel's colour, and no placeholder where the empty field means a
		// command line or the armed-clear hint shows
		m_input->field().set_boxed_ink(m_chat.input_ink());
		m_input->set_placeholder_visible(!m_chat.command_mode() && !m_chat.channel_clear_armed());
		m_input->render(target, face_set.icons);
		if (m_chat.attached_input_open())
		{
			// the armed-clear hint, the grey completion and the gold hairline (dimmed during the send cooldown), drawn by
			// the input line's own code; the hairline runs under the chip and the field
			const rect& box = m_input->field_bounds();
			const int hairline = static_cast<int>(std::ceil(chat_overlay::input_hairline_height() * chat_to_dialog_units));
			m_chat.draw_input_marks(target, face_set.body, m_input->field(),
			                        rect{m_channel_chip.x, box.y + box.height, box.x + box.width - m_channel_chip.x, hairline},
			                        chat_to_dialog_units);
		}
	}

	bool chat_dialog::handle_page_footer_event(const event& incoming, int page, const rect& footer, screen_context& ctx)
	{
		if (page != chat_page || !m_input || !is_mouse_event(incoming))
		{
			return false;
		}
		place_footer(footer, ctx);
		bool submitted = false;
		const bool consumed = m_input->handle_event(incoming, ctx.audio, submitted);
		const bool field_press = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left &&
		                         m_input->field_bounds().contains(incoming.x, incoming.y);
		sync_focus();
		if (field_press)
		{
			m_chat.attached_field_pressed();
		}
		if (submitted)
		{
			// the send button is the input line's Enter
			m_chat.open_attached_input();
			m_chat.submit_attached();
			sync_focus();
		}
		return consumed;
	}

	bool chat_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		if (page == messages_page)
		{
			return m_messages.handle_event(incoming, ctx);
		}
		if (page == social_page)
		{
			return m_social.handle_event(incoming, ctx);
		}
		if (page != chat_page || !m_input)
		{
			return false;
		}
		if (is_mouse_event(incoming))
		{
			// HB-0612: the emoji list and the palette over the input take the pointer first
			if (m_chat.handle_attached_event(incoming))
			{
				return true;
			}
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
		// (a press on the log unfocuses the input through blur_on_outside_press, like any press outside it)
		if (incoming.type == event_type::key_down || incoming.type == event_type::text_input)
		{
			// the input line's own behaviour: Enter focuses a put-away input; a focused one takes every key, so the
			// world's letter hotkeys cannot fire mid-sentence (Escape reaches it ahead of the window, in_game_screen)
			return m_chat.handle_attached_event(incoming);
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	void chat_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx)
	{
		if (active_page() == messages_page)
		{
			m_messages.agent_widgets(out);
			return;
		}
		if (active_page() == social_page)
		{
			m_social.agent_widgets(out);
			return;
		}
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
		                 m_input->field().get_value(), !m_chat.command_waiting());
		add_widget(out, "send", widget_kind::button, {}, m_input->send_bounds(), !m_input->empty());
		// HB-0612: the input's lists, as the overlay reports its own (local rects: the base maps them to the screen)
		if (m_chat.attached_input_open())
		{
			const std::function<rect(const rect&)> local = [](const rect& area) { return area; };
			m_picker.agent_widgets(out, "emoji.", local);
			if (m_chat.command_mode())
			{
				m_palette.agent_widgets(out, "command.", local, m_chat.command_strip_text(), m_chat.command_ghost(),
				                        m_input->field_bounds(), m_chat.command_waiting());
			}
		}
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

	void chat_dialog::cancel_page_press()
	{
		for (toggle_chip& chip : m_chips)
		{
			chip.cancel_press();
		}
		m_recent_pill.cancel_press();
		if (m_input)
		{
			m_input->cancel_press();
		}
		m_messages.cancel_press();
		m_social.cancel_press();
	}

} // namespace hb::client
