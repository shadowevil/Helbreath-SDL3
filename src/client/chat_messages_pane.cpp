#include "chat_messages_pane.h"

#include "asset_ids.h"
#include "chat_overlay.h"
#include "emoji_store.h"
#include "font.h"
#include "font_cache.h"
#include "game_settings.h" // chat_font_offset (HB-0610)
#include "lang.h"
#include "screen.h"
#include "sound_manager.h"
#include "sprite.h"
#include "ui_colors.h"
#include "ui_controls.h" // scroll_view::scrollbar_width
#include "ui_icon_button.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <format>
#include <utility>

namespace hb::client
{

	chat_messages_pane::chat_messages_pane(chat_overlay& chat)
		: m_chat(chat)
	{
		two_pane_style style{};
		style.gutter = pane_gutter;
		m_panes.set_style(style);
		m_panes.set_scrollable(pane_side::left, true);
		m_panes.set_scrollable(pane_side::right, true);
		m_panes.set_footer_height(pane_side::right, input_height + 2 * input_pad);
	}

	std::string chat_messages_pane::format_name(std::string_view id, std::string_view name)
	{
		const std::string pattern(lang::get(id));
		try
		{
			return std::vformat(pattern, std::make_format_args(name));
		}
		catch (const std::format_error& failure)
		{
			hb::log::warning("chat: lang id '{}' is not a valid format string ({})", id, failure.what());
			return pattern;
		}
	}

	const chat_messages_pane::pane_faces& chat_messages_pane::faces(screen_context& ctx)
	{
		const int wanted = clamp_chat_font_offset(ctx.game.chat_font_offset);
		if (wanted != m_face_offset)
		{
			m_face_offset = wanted;
			m_faces.reset(); // the bubbles re-measure against the new face (their stamp holds the body face)
		}
		if (!m_faces)
		{
			font_cache& cache = ctx.fonts;
			m_faces.emplace(pane_faces{
				&cache.pin(font_face::general, chat_face_dialog_height_for(m_face_offset), font_density::dialog),
				&cache.pin(font_face::emoji, emoji_store::emoji_face_height, font_density::dialog),
				&cache.pin(font_face::icons, icon_button_em, font_density::dialog)});
		}
		return *m_faces;
	}

	conversation_faces chat_messages_pane::view_faces(screen_context& ctx)
	{
		const pane_faces& face_set = faces(ctx);
		return conversation_faces{*face_set.body, ctx.dialog_font_bold, ctx.dialog_font_label, face_set.emoji};
	}

	void chat_messages_pane::open(screen_context& ctx)
	{
		m_input = std::make_unique<message_input>(ctx.dialog_font_label, hb::shared::net::chat_wire_text_size);
		m_input->field().set_syntax(rich_text::typed_syntax);
		m_input->field().set_visible_limit(hb::shared::net::chat_text_size);
		m_rows_revision = never_built; // build against the live book on the first layout
		m_view_name.clear();
		m_view_follow = true;
		m_was_shown = false;
	}

	//========================================================================
	// the book -> the rows and the open conversation
	//========================================================================

	std::size_t chat_messages_pane::selected_index() const
	{
		return m_selected.empty() ? whisper_book::not_found : m_chat.whispers().index_of(m_selected);
	}

	void chat_messages_pane::select(std::size_t index)
	{
		const std::vector<whisper_book::conversation>& talks = m_chat.whispers().conversations();
		if (index >= talks.size())
		{
			return;
		}
		m_selected = talks[index].name;
		m_rows.set_selected(static_cast<int>(index));
		if (m_input)
		{
			m_input->set_placeholder(format_name(id_placeholder, m_selected));
		}
	}

	void chat_messages_pane::sync_rows(screen_context& ctx)
	{
		const whisper_book& book = m_chat.whispers();
		if (book.revision() == m_rows_revision)
		{
			return;
		}
		m_rows_revision = book.revision();
		font& name_face = ctx.dialog_font_regular;
		font& small_face = ctx.dialog_font_label;
		const int row_height =
			std::max({name_face.get_line_height(), small_face.get_line_height(), presence_dot_size}) + 2 * row_pad_y;
		m_rows.set_item_height(row_height);
		const std::vector<whisper_book::conversation>& talks = book.conversations();
		m_rows.set_items(static_cast<int>(talks.size()));
		m_row_texts.clear();
		m_row_texts.reserve(talks.size());
		for (const whisper_book::conversation& talk : talks)
		{
			row_text text;
			text.badge = unread_badge_text(talk.unread);
			text.badge_width = text.badge.empty() ? 0 : measure_unread_badge(small_face, text.badge).width;
			text.time_width = small_face.measure_text(talk.last_clock);
			m_row_texts.push_back(std::move(text));
		}
		if (talks.empty())
		{
			m_selected.clear(); // a new character's book starts empty
			return;
		}
		// the selection follows its name through a reorder; nothing selected (or gone) opens the newest
		const std::size_t index = selected_index();
		select(index == whisper_book::not_found ? 0 : index);
	}

	void chat_messages_pane::sync_view()
	{
		const std::size_t index = selected_index();
		if (index == whisper_book::not_found)
		{
			if (!m_view_name.empty())
			{
				m_view.set_lines({});
				m_view_name.clear();
			}
			return;
		}
		const whisper_book::conversation& talk = m_chat.whispers().conversations()[index];
		const bool switched = !hb::shared::ascii::iequals(talk.name, m_view_name);
		if (!switched && talk.revision == m_view_revision)
		{
			return;
		}
		std::vector<conversation_line> lines;
		lines.reserve(talk.lines.size());
		for (const whisper_book::line& said : talk.lines)
		{
			// our own bubble carries our character's name; theirs carries the correspondent's (raw content both)
			lines.push_back(conversation_line{said.own ? m_chat.viewer_name() : talk.name, said.clock, said.text,
			                                  said.own});
		}
		m_view.set_lines(std::move(lines));
		m_view_name = talk.name;
		m_view_revision = talk.revision;
		if (switched)
		{
			m_view_follow = true; // a newly opened conversation starts at its newest line
		}
	}

	//========================================================================
	// layout
	//========================================================================

	void chat_messages_pane::layout(const rect& area, screen_context& ctx)
	{
		sync_rows(ctx);
		sync_view();

		two_pane_style style{};
		style.gutter = pane_gutter;
		style.left_width = std::clamp(area.width * list_percent / two_pane::percent_whole, list_min_width, list_max_width);
		m_panes.set_style(style);
		m_panes.layout(area);

		scroll_view& list_scroll = m_panes.scroll(pane_side::left);
		m_panes.set_content_height(pane_side::left, m_rows.content_height());
		const rect& list_view = list_scroll.viewport();
		m_rows.layout(m_panes.content_rect(pane_side::left), list_view.y - list_scroll.scroll_offset());

		// the bubbles wrap to the viewport less the rail's room, whether or not the rail shows, so the wrap never
		// depends on the overflow
		scroll_view& view_scroll = m_panes.scroll(pane_side::right);
		const rect& view = view_scroll.viewport();
		const int view_width = std::max(1, view.width - scroll_view::scrollbar_width - 2 * view_pad);
		m_view.measure(view_faces(ctx), view_width);
		const bool was_at_end = view_scroll.at_end();
		const int content = m_view.content_height() > 0 ? m_view.content_height() + 2 * view_pad : 0;
		m_panes.set_content_height(pane_side::right, content);
		if (content != m_view_content || m_view_follow)
		{
			// a new line keeps a reader at the newest one; a reader scrolled up is left where they are
			if (m_view_follow || was_at_end)
			{
				view_scroll.scroll_to_end();
			}
			m_view_content = content;
		}
		m_view_follow = false;

		if (m_input)
		{
			const rect footer = m_panes.footer_rect(pane_side::right);
			m_input->set_bounds(rect{footer.x + input_pad, footer.y + input_pad, std::max(1, footer.width - 2 * input_pad),
			                         input_height});
			m_input->set_font(*faces(ctx).body);
			m_input->field().set_emoji_face(faces(ctx).emoji);
		}
	}

	//========================================================================
	// drawing
	//========================================================================

	void chat_messages_pane::render(renderer& target, screen_context& ctx)
	{
		render_list(target, ctx);
		m_panes.draw_box(target, pane_side::right);
		if (m_chat.whispers().conversations().empty())
		{
			render_empty(target, ctx);
			return;
		}
		render_conversation(target, ctx);
	}

	void chat_messages_pane::render_list(renderer& target, screen_context& ctx)
	{
		m_panes.draw_box(target, pane_side::left);
		m_panes.begin(target, pane_side::left);
		m_rows.draw_washes(target);
		m_rows.draw_dividers(target);
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			if (m_rows.item_visible(item))
			{
				render_row(target, ctx, item);
			}
		}
		m_panes.end(target, pane_side::left, ctx.ui_widgets[ui_widgets::content_box]);
	}

	void chat_messages_pane::render_row(renderer& target, screen_context& ctx, int item)
	{
		const std::vector<whisper_book::conversation>& talks = m_chat.whispers().conversations();
		const auto index = static_cast<std::size_t>(item);
		if (index >= talks.size() || index >= m_row_texts.size())
		{
			return;
		}
		const whisper_book::conversation& talk = talks[index];
		const row_text& text = m_row_texts[index];
		const rect row = m_rows.item_rect(item);
		font& name_face = ctx.dialog_font_regular;
		font& small_face = ctx.dialog_font_label;
		const int centre_y = row.y + row.height / 2;

		// the presence dot leads the row: green online, a stone ring offline (an ignorer reads offline too)
		const int dot_x = row.x + row_pad_x + presence_dot_size / 2;
		draw_presence_dot(target, dot_x, centre_y, talk.online);

		// the time sits at the right edge, the unread badge before it, and the name takes what is left
		const int right = row.x + row.width - row_pad_x;
		const int time_x = right - text.time_width;
		small_face.draw_text(target, talk.last_clock, time_x, centre_y - small_face.get_line_height() / 2,
		                     ui_colors::bubble_time);
		int name_right = time_x - trailing_gap;
		if (text.badge_width > 0)
		{
			const int badge_x = name_right - text.badge_width;
			draw_unread_badge(target, small_face, text.badge, badge_x, centre_y - small_face.get_line_height() / 2);
			name_right = badge_x - trailing_gap;
		}
		const int name_x = row.x + row_pad_x + presence_dot_size + dot_gap;
		const color ink = m_rows.state_of(item) == row_state::selected ? ui_colors::gold_title : ui_colors::panel_body;
		target.push_clip(rect{name_x, row.y, std::max(0, name_right - name_x), row.height});
		name_face.draw_text_shadowed(target, talk.name, name_x, centre_y - name_face.get_line_height() / 2, ink,
		                             ui_colors::text_shadow);
		target.pop_clip();
	}

	void chat_messages_pane::render_conversation(renderer& target, screen_context& ctx)
	{
		const conversation_faces face_set = view_faces(ctx);
		scroll_view& view_scroll = m_panes.scroll(pane_side::right);
		const rect& view = view_scroll.viewport();
		const rect area{view.x + view_pad, view.y + view_pad,
		                std::max(1, view.width - scroll_view::scrollbar_width - 2 * view_pad),
		                std::max(1, view.height - 2 * view_pad)};
		m_panes.begin(target, pane_side::right);
		m_view.render(target, face_set, area, m_view.top_in(area, view_scroll.scroll_offset()));
		m_panes.end(target, pane_side::right, ctx.ui_widgets[ui_widgets::content_box]);
		if (m_input)
		{
			m_input->render(target, ctx.dialog_font_label, *faces(ctx).icons);
		}
	}

	void chat_messages_pane::render_empty(renderer& target, screen_context& ctx)
	{
		// no conversation yet: a line saying how one starts, centred in the right pane
		const rect box = m_panes.content_rect(pane_side::right);
		const int width = std::max(1, box.width - 2 * view_pad);
		const rich_text::faces hint_faces{ctx.dialog_font_regular};
		if (width != m_empty_width)
		{
			m_empty_width = width;
			m_empty_laid = rich_text::layout(rich_text::parse(lang::get(id_empty), {}, rich_text::no_syntax), hint_faces,
			                                 width);
		}
		const int top = box.y + (box.height - m_empty_laid.height) / 2;
		rich_text::draw(target, m_empty_laid, hint_faces, box.x + view_pad, width, static_cast<float>(top),
		                rich_text::align::centre, ui_colors::input_placeholder, rich_text::no_shadow, 1.0);
	}

	//========================================================================
	// input
	//========================================================================

	void chat_messages_pane::submit()
	{
		if (!m_input || m_selected.empty())
		{
			return;
		}
		// the text stays in the field when a gate refuses it (the cooldown says why on the status feed)
		if (m_chat.send_whisper(m_selected, m_input->field().get_value()))
		{
			m_input->field().clear();
			m_view_follow = true; // our echo lands at the bottom and the view goes with it
		}
	}

	void chat_messages_pane::open_conversation(const std::string& name)
	{
		select(m_chat.whispers().ensure(name)); // the row, the placeholder and the selection by name
		m_view_follow = true;
		if (m_input)
		{
			m_input->set_active(true); // the first line can be typed at once
		}
	}

	bool chat_messages_pane::input_active() const
	{
		return m_input && m_input->is_active();
	}

	void chat_messages_pane::blur_input()
	{
		if (m_input)
		{
			m_input->set_active(false);
		}
	}

	void chat_messages_pane::blur_unless_on_input(int local_x, int local_y)
	{
		if (input_active() && !m_input->bounds().contains(local_x, local_y))
		{
			m_input->set_active(false);
		}
	}

	bool chat_messages_pane::handle_event(const event& incoming, screen_context& ctx)
	{
		const bool has_talk = !m_chat.whispers().conversations().empty();
		const bool keyboard = incoming.type == event_type::key_down || incoming.type == event_type::text_input;
		if (keyboard)
		{
			if (input_active())
			{
				bool submitted = false;
				m_input->handle_event(incoming, submitted);
				if (submitted)
				{
					submit();
				}
				return true; // a focused input takes every key, so the world's hotkeys cannot fire mid-sentence
			}
			if (incoming.type == event_type::key_down && incoming.key == key_code::enter && has_talk && m_input)
			{
				m_input->set_active(true); // Enter focuses the input, as it opens the chat line
				return true;
			}
			return false;
		}
		if (has_talk && m_input)
		{
			bool submitted = false;
			const bool consumed = m_input->handle_event(incoming, submitted);
			if (submitted)
			{
				submit();
			}
			if (consumed)
			{
				return true;
			}
		}
		if (m_panes.handle_event(incoming))
		{
			return true; // either pane's wheel, rail or thumb
		}
		if (incoming.type == event_type::mouse_move)
		{
			m_rows.track_hover(incoming);
			return false;
		}
		const int pressed = m_rows.pressed_item(incoming);
		if (pressed < 0)
		{
			return false;
		}
		if (static_cast<std::size_t>(pressed) != selected_index())
		{
			ctx.audio.play_ui_click();
			select(static_cast<std::size_t>(pressed));
		}
		return true;
	}

	void chat_messages_pane::update(double step_seconds, bool shown)
	{
		m_panes.update(step_seconds);
		if (m_input)
		{
			m_input->update(step_seconds);
		}
		if (!shown)
		{
			blur_input(); // another tab shows: the hidden input lets go of the keyboard
			m_was_shown = false;
			return;
		}
		// presence: asked as the pane appears, then on the interval (the overlay keeps the server's spacing)
		m_presence_countdown -= step_seconds;
		if (!m_was_shown || m_presence_countdown <= 0.0)
		{
			m_chat.request_presence();
			m_presence_countdown = presence_interval_seconds;
		}
		m_was_shown = true;
		// the conversation on screen is read
		if (!m_selected.empty())
		{
			m_chat.whispers().mark_read(m_selected);
		}
	}

	void chat_messages_pane::clear_hover()
	{
		m_rows.clear_hover();
	}

#ifdef DEF_CLAUDE_TESTING
	void chat_messages_pane::agent_widgets(std::vector<agent_widget>& out) const
	{
		const std::vector<whisper_book::conversation>& talks = m_chat.whispers().conversations();
		for (int item = 0; item < m_rows.item_count(); ++item)
		{
			const auto index = static_cast<std::size_t>(item);
			if (index >= talks.size())
			{
				break;
			}
			const whisper_book::conversation& talk = talks[index];
			add_widget_value(out, std::format("messages.correspondent{}", item), widget_kind::list_item, talk.name,
			                 m_rows.item_rect(item),
			                 std::format("{} unread={} last={}{}", talk.online ? "online" : "offline", talk.unread,
			                             talk.last_clock, m_rows.selected() == item ? " selected" : ""));
			out.back().visible = m_rows.item_visible(item);
		}
		if (!m_input || talks.empty())
		{
			return;
		}
		add_widget_value(out, "messages.input", widget_kind::text_field, m_selected, m_input->field_bounds(),
		                 m_input->field().get_value());
		add_widget(out, "messages.send", widget_kind::button, {}, m_input->send_bounds(), !m_input->empty());
		add_widget_value(out, "messages.conversation", widget_kind::list_item, m_selected,
		                 m_panes.box(pane_side::right), std::format("{}", m_view.line_count()));
	}
#endif

} // namespace hb::client
