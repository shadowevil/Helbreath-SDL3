#include "chat_overlay.h"
#include "clipboard.h"
#include "client_logistics.h" // the emoji usage the bare ':' pins rank by

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect - the pill and the picker panel
#include "emoji_store.h"
#include "font.h"
#include "font_cache.h"
#include "chat_history_file.h"
#include "game_settings.h"     // chat_resizable - the grip's gate
#include "graphics_settings.h" // effective_chat_scale - chat's own reference, not the dialogs' 0.75
#include "lang.h"
#include "sound_manager.h" // play_ui_click - the interface-feedback id every widget activation plays
#include "ui_colors.h"
#include "ui_controls.h" // draw_scrubber, fill_fade - the log scrubber and the scrim
#include "ui_math.h"     // scaled_alpha, with_alpha

#include "shared/game/loc_reference.h" // parse_typed_argument: HB-0902 reply arguments
#include "shared/game/chat_item_link.h" // chat_item_link_token: Shift+click inserts a link (HB-0844)
#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_journal.h"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <span>
#include <utility>

namespace hb::client
{
	using hb::shared::game::faction;
	using hb::shared::net::chat_channel;

	//============================================================================
	// text helpers
	//============================================================================

	[[nodiscard]] std::string_view chat_overlay::reject_word(hb::shared::net::chat_reject reason)
	{
		using hb::shared::net::chat_reject;
		switch (reason)
		{
		case chat_reject::rate_limited:
			return lang::get(id_reject_rate_limited);
		case chat_reject::dead:
			return lang::get(id_reject_dead);
		case chat_reject::no_faction:
			return lang::get(id_reject_no_faction);
		case chat_reject::too_long:
			return lang::get(id_reject_too_long);
		case chat_reject::empty:
			return lang::get(id_reject_empty);
		case chat_reject::not_printable:
			return lang::get(id_reject_not_printable);
		case chat_reject::bad_channel:
			return lang::get(id_reject_bad_channel);
		case chat_reject::command_as_chat:
			return lang::get(id_reject_command_as_chat);
		}
		return lang::get(id_reject_unknown);
	}

	[[nodiscard]] std::string_view chat_overlay::side_word(hb::shared::game::faction side)
	{
		switch (side)
		{
		case faction::aresden:
			return lang::get(id_side_aresden);
		case faction::elvine:
			return lang::get(id_side_elvine);
		default:
			return {};
		}
	}

	std::string_view chat_overlay::channel_name(chat_channel channel)
	{
		switch (channel)
		{
		case chat_channel::say:
			return "say";
		case chat_channel::faction:
			return "faction";
		case chat_channel::whisper:
			return "whisper";
		}
		return "unknown";
	}

	chat_overlay::chat_overlay(screen_context& context)
		: m_context(context)
		, m_field(rect{0, 0, chat_log_default_width, chat_input_stock_height}, context.font_label, false,
		          hb::shared::net::chat_wire_text_size)
	{
		m_links.m_content = &context.content; // HB-0844: link names resolve from the items cache
		m_picker.set_chat_line(true); // its lines go out through m_on_send
		// the input line is a chromeless field on a transparent overlay: a channel chip and a gold
		// hairline, no panel and no fill
		m_field.set_chromeless(true, ui_colors::chat_say);
		// a player may format chat: bold, italic and emoji, never a colour (HB-0481)
		m_field.set_syntax(rich_text::typed_syntax);
		// the visible cap (markers free) and the wire's byte cap: typing stops at whichever comes first
		m_field.set_visible_limit(hb::shared::net::chat_text_size);
		// HB-0612: the input line's own pieces; an attached dialog input brings its own in their place
		m_own_surface = input_surface{&m_field, &m_picker, &m_palette, [this]() { refresh_command_panel(faces()); }};
		m_notice_format = [this](std::uint16_t code, const std::vector<std::string>& args)
		{
			return format_command_notice(code, args);
		};
	}

	chat_overlay::~chat_overlay()
	{
		try
		{
			flush_history();
		}
		catch (const std::exception& failure)
		{
			hb::log::warning("chat history: not saved at exit ({})", failure.what());
		}
	}

	//============================================================================
	// scale + the faces the block draws with
	//============================================================================

	void chat_overlay::sync_scale()
	{
		const float wanted = effective_chat_scale(m_context.graphics.ui_scale);
		if (std::abs(wanted - m_scale) <= chat_scale_epsilon)
		{
			return;
		}
		m_scale = wanted;
		// the scrollbar's whole-pixel floors are scale-derived, so the measured block moves with it
		m_layout_dirty = true;
		// the atlases wait for the scale to settle; metrics are logical, so only sharpness lags
		m_scale_settle_seconds = chat_scale_settle_seconds;
	}

	void chat_overlay::settle_font_scale(double step_seconds)
	{
		if (std::abs(m_font_scale - m_scale) <= chat_scale_epsilon)
		{
			return;
		}
		m_scale_settle_seconds -= step_seconds;
		if (m_scale_settle_seconds <= 0.0)
		{
			// drop the size being left rather than letting the cache accumulate them
			const float leaving = m_font_scale;
			m_font_scale = m_scale;
			static_cast<void>(m_context.fonts.drop(font_face::emoji, emoji_store::emoji_face_height,
			                                       leaving));
		}
	}

	chat_overlay::chat_faces chat_overlay::faces()
	{
		// Warmed first, then bound, so a later lookup cannot re-bake an earlier reference (font_cache.h);
		// at scale 1 the body and emoji land on the pinned screen-density entries.
		const float body_height = chat_face_height_for(m_face_offset); // the one chat message size (chat_message_face.h)
		static_cast<void>(m_context.fonts.at(font_face::general, body_height, m_font_scale));
		static_cast<void>(m_context.fonts.at(font_face::emoji, emoji_store::emoji_face_height, m_font_scale));
		static_cast<void>(m_context.fonts.at(font_face::general, chip_face_height, m_font_scale));
		return chat_faces{m_context.fonts.at(font_face::general, body_height, m_font_scale),
		                  m_context.fonts.at(font_face::emoji, emoji_store::emoji_face_height, m_font_scale),
		                  m_context.fonts.at(font_face::general, chip_face_height, m_font_scale)};
	}

	void chat_overlay::sync_face()
	{
		const int wanted = clamp_chat_font_offset(m_context.game.chat_font_offset);
		if (wanted == m_face_offset)
		{
			return;
		}
		m_face_offset = wanted;
		m_line_pitch = chat_line_height_for(wanted);
		// the typed line and the picker ride the same pitch, floored at their stock size (the chip and emoji are fixed)
		m_input_height = std::max(chat_input_stock_height, m_line_pitch + chat_input_pitch_extra);
		m_picker_row_height = picker_row_height_for(wanted);
		m_list_popup_metrics.row_height = m_picker_row_height; // the command rows re-measure too: their stamp holds the face
		const chat_faces face_set = faces();
		for (chat_line& line : m_lines)
		{
			rewrap(line, face_set);
		}
		rebuild_rows();
		// the visible-row count follows the pitch: ensure_layout recomputes it, then clamps the scroll against it
		m_layout_dirty = true;
	}

	int chat_overlay::pixel_floor(int logical) const
	{
		const float scale = std::max(m_scale, chat_min_scale);
		return std::max(logical, static_cast<int>(std::ceil(1.0f / scale)));
	}

	int chat_overlay::to_chat(int logical, int anchor) const
	{
		const float scale = std::max(m_scale, chat_min_scale);
		return anchor + static_cast<int>(std::lround(static_cast<float>(logical - anchor) / scale));
	}

	//============================================================================
	// identity + ingest
	//============================================================================

	void chat_overlay::set_viewer(std::uint32_t entity_id, std::string name, faction side)
	{
		const bool side_changed = side != m_viewer_side;
		m_viewer_id = entity_id;
		m_viewer_name = std::move(name);
		m_viewer_side = side;
		if (!m_viewer_name.empty() && m_viewer_name != m_history_owner)
		{
			flush_history(); // the previous character's lines go to its own file first
			begin_session();
		}
		if (side_changed)
		{
			// the traveler's side tag appears or disappears, so every retained line re-wraps
			const chat_faces face_set = faces();
			for (chat_line& line : m_lines)
			{
				rewrap(line, face_set);
				line.serial = m_next_serial++; // the tag changed the text: cached layouts are stale
			}
			rebuild_rows();
			m_layout_dirty = true;
			++m_history_revision;
		}
	}

	bool chat_overlay::viewer_has_side() const
	{
		return m_viewer_side == faction::aresden || m_viewer_side == faction::elvine;
	}

	void chat_overlay::set_viewer_gm(bool gm_mode)
	{
		m_viewer_gm = gm_mode;
	}

	bool chat_overlay::viewer_may_speak_faction() const
	{
		return viewer_has_side() || m_viewer_gm;
	}

	bool chat_overlay::viewer_is_dead() const
	{
		return m_viewer_dead && m_viewer_dead();
	}

	void chat_overlay::receive(const hb::shared::net::chat_message& incoming)
	{
		const bool own = (incoming.speaker_id != 0 && incoming.speaker_id == m_viewer_id)
		                 || (!m_viewer_name.empty() && incoming.speaker_name == m_viewer_name);

#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_line", [&](journal_fields& fields)
		{
			fields.add("channel", channel_name(incoming.channel))
				.add("speaker_id", incoming.speaker_id)
				.add("speaker", incoming.speaker_name)
				.add("side", static_cast<int>(incoming.speaker_side))
				.add("own", own)
				.add("speaker_gm", incoming.speaker_gm)
				.add("text", incoming.text);
		});
#endif

		const bool is_faction = incoming.channel == chat_channel::faction;
		if (!is_faction && m_on_say)
		{
			m_on_say(incoming); // say goes over the speaker's head (say_bubbles) as well as into the history
		}

		chat_line line;
		line.channel = is_faction ? line_channel::faction : line_channel::say;
		line.speaker_id = incoming.speaker_id;
		line.speaker_name = incoming.speaker_name;
		// The side the MESSAGE carries, never the entity's: illusion deliberately does not reach the log
		// (spells.md 4.50 item 25), so checking it is counterplay.
		line.speaker_side = static_cast<faction>(incoming.speaker_side);
		line.text = incoming.text;
		line.own = own;
		line.speaker_gm = incoming.speaker_gm == hb::shared::net::gm_mode_gm;
		line.speaker_bot = incoming.speaker_gm == hb::shared::net::gm_mode_bot;
		append_line(std::move(line));
	}

	//============================================================================
	// whispers (HB-0562)
	//============================================================================

	void chat_overlay::receive_whisper(const hb::shared::net::whisper_message& incoming)
	{
		const bool own = incoming.direction == hb::shared::net::whisper_direction::sent;
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "whisper_line", [&](journal_fields& fields)
		{
			fields.add("direction", own ? "sent" : "received")
				.add("correspondent", incoming.correspondent_name)
				.add("gm", incoming.correspondent_gm)
				.add("text", incoming.text);
		});
#endif
		chat_line line;
		line.channel = line_channel::whisper;
		line.speaker_name = incoming.correspondent_name;
		line.speaker_side = static_cast<faction>(incoming.correspondent_side);
		line.text = incoming.text;
		line.own = own;
		// the gm_tag leads a line FROM a GM; on our own echo the flag describes the recipient, so it is not drawn
		line.speaker_gm = !own && incoming.correspondent_gm == hb::shared::net::gm_mode_gm;
		line.speaker_bot = !own && incoming.correspondent_gm == hb::shared::net::gm_mode_bot;
		line.arrived_at = chat_history_file::now_seconds();
		std::string clock = chat_history_file::clock_text(line.arrived_at);
		append_line(std::move(line));

		m_whispers.record(incoming.correspondent_name, incoming.text, own, std::move(clock));
		m_whispers.set_online(incoming.correspondent_name, true); // a whisper either way means they are on
		if (own && m_channel == chat_channel::whisper
		    && hb::shared::ascii::iequals(m_whisper_target, incoming.correspondent_name))
		{
			set_whisper_target(incoming.correspondent_name); // the chip takes the server's spelling of the name
		}
	}

	std::string chat_overlay::undelivered_text(const hb::shared::net::whisper_undelivered& notice)
	{
		using hb::shared::net::whisper_undelivered_reason;
		switch (notice.reason)
		{
		case whisper_undelivered_reason::not_online:
			return lang::format(id_whisper_not_online, {notice.target_name});
		case whisper_undelivered_reason::no_such_character:
			return lang::format(id_whisper_no_such_character, {notice.target_name});
		case whisper_undelivered_reason::to_self:
			return std::string(lang::get(id_whisper_to_self));
		}
		return lang::format(id_whisper_undelivered, {notice.target_name});
	}

	void chat_overlay::receive_undelivered(const hb::shared::net::whisper_undelivered& notice)
	{
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "whisper_undelivered", [&](journal_fields& fields)
		{
			fields.add("target", notice.target_name).add("reason", static_cast<int>(notice.reason));
		});
#endif
		if (notice.reason != hb::shared::net::whisper_undelivered_reason::to_self)
		{
			m_whispers.set_online(notice.target_name, false);
		}
		append_system_line(undelivered_text(notice));
	}

	void chat_overlay::receive_presence(const hb::shared::net::whisper_presence& answer)
	{
		for (const hb::shared::net::whisper_presence_entry& entry : answer.entries)
		{
			m_whispers.set_online(entry.name, entry.online != 0);
		}
	}

	void chat_overlay::request_presence()
	{
		if (m_clock_seconds - m_last_presence_query < min_presence_query_seconds || !m_on_presence_query)
		{
			return;
		}
		const std::vector<std::string> names = m_whispers.take_presence_query_names();
		if (names.empty())
		{
			return;
		}
		m_last_presence_query = m_clock_seconds;
		m_on_presence_query(names);
	}

	std::size_t chat_overlay::word_count(std::string_view typed)
	{
		std::size_t words = 0;
		bool in_word = false;
		for (const char letter : typed)
		{
			const bool space = letter == ' ';
			if (!space && !in_word)
			{
				++words;
			}
			in_word = !space;
		}
		return words;
	}

	bool chat_overlay::carries_channel() const
	{
		// a whisper with no target has nobody to go to, so a fresh line opens on say instead
		return channel_is_sticky(m_channel) && !(m_channel == chat_channel::whisper && m_whisper_target.empty());
	}

	std::string chat_overlay::recorded_target() const
	{
		return m_channel == chat_channel::whisper ? m_whisper_target : std::string{};
	}

	std::optional<hb::shared::net::chat_reject> chat_overlay::local_text_refusal(std::string_view text)
	{
		using hb::shared::net::chat_reject;
		if (text.find_first_not_of(' ') == std::string_view::npos)
		{
			return chat_reject::empty; // nothing, or nothing but spaces
		}
		if (text.front() == hb::shared::game::chat_command_prefix)
		{
			return chat_reject::command_as_chat; // a '/' line is a command, never chat
		}
		const bool printable = std::ranges::all_of(text, [](char letter)
		{
			const auto byte = static_cast<std::uint8_t>(letter);
			return byte >= hb::shared::ascii::printable_first && byte <= hb::shared::ascii::printable_last;
		});
		if (!printable)
		{
			return chat_reject::not_printable;
		}
		return std::nullopt;
	}

	bool chat_overlay::cooldown_allows(bool announce)
	{
		if (m_cooldown_seconds <= 0.0)
		{
			return true;
		}
		if (announce)
		{
			// the typed text is kept; the refusal is said once per attempt, never a silent drop
			announce_refusal(hb::shared::net::chat_reject::rate_limited);
		}
		return false; // the local rate limit
	}

	bool chat_overlay::send_whisper(const std::string& target, const std::string& text)
	{
		// the dead may whisper (it touches nothing in the world): the gates are the input line's text checks and the
		// shared cooldown, each said on the status feed, the typed text kept
		if (target.empty())
		{
			return false;
		}
		if (const std::optional<hb::shared::net::chat_reject> refusal = local_text_refusal(text); refusal.has_value())
		{
			announce_refusal(*refusal);
			return false;
		}
		if (!cooldown_allows(true))
		{
			return false;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "whisper_send", [&](journal_fields& fields)
		{
			fields.add("target", target).add("text", text).add("from", "messages");
		});
#endif
		if (m_on_whisper)
		{
			m_on_whisper(target, text);
		}
		m_cooldown_seconds = chat_send_cooldown_seconds;
		return true;
	}

	void chat_overlay::set_whisper_target(std::string target)
	{
		m_whisper_target = std::move(target);
		m_whisper_chip = lang::format(id_chip_whisper, {m_whisper_target});
	}

	void chat_overlay::retarget_whisper(const std::string& target, std::string_view reason)
	{
		set_whisper_target(target);
		set_channel(chat_channel::whisper, reason);
	}

	void chat_overlay::enter_whisper(const std::string& target)
	{
		retarget_whisper(target, "to_command");
		// the command line becomes an empty whisper line, still open, so the first message can be typed at once
		m_command_mode = false;
		m_command_error.clear();
		m_command_error_value.clear();
		live_field().clear();
		live_picker().close("whisper_entered");
	}

	void chat_overlay::append_line(chat_line&& line)
	{
		if (!line.notice)
		{
			m_links.want_links_of(line.text); // HB-0844: names and tints fill in without a hover
		}
		rewrap(line, faces());
		if (line.arrived_at == 0)
		{
			line.arrived_at = chat_history_file::now_seconds();
		}
		line.clock = chat_history_file::clock_text(line.arrived_at);
		line.serial = m_next_serial++;

		const auto added_rows = static_cast<int>(line.laid.rows.size());
		queue_for_disk(line);
		m_lines.push_back(std::move(line));
		trim_to_limit();
		rebuild_rows();
		bump_history_revision();

		if (m_scroll > 0 && added_rows > 0) // a say line adds no overlay row, so nothing is unseen
		{
			// hold the reader's position: the new rows push in below what they are looking at
			m_scroll = std::min(m_scroll + added_rows, max_scroll());
			++m_unseen;
		}
	}

	std::string chat_overlay::notice_text(hb::shared::net::chat_reject reason, int repeats)
	{
		std::string composed(reject_word(reason));
		if (repeats >= chat_notice_first_repeat)
		{
			composed += lang::format(id_reject_repeat, {std::format("{}", repeats)});
		}
		return composed;
	}

	void chat_overlay::reject(hb::shared::net::chat_reject reason)
	{
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_rejected", [&](journal_fields& fields)
		{
			fields.add("reason", static_cast<int>(reason)).add("text", reject_word(reason));
		});
#endif
		hb::log::debug("chat: the server refused the line (reason {})", static_cast<int>(reason));

		if (fold_repeat_notice(reason))
		{
			return;
		}
		chat_line line;
		line.channel = line_channel::system;
		line.notice = true;
		line.notice_reason = reason;
		line.notice_repeats = 1;
		line.text = notice_text(reason, line.notice_repeats);
		append_line(std::move(line));
	}

	bool chat_overlay::fold_repeat_notice(hb::shared::net::chat_reject reason)
	{
		// Only onto the line IMMEDIATELY before, already a notice with the SAME reason: anything in between
		// ends the run, and ordinary chat never dedupes.
		chat_line* previous = last_overlay_line(); // say lines are not in the overlay, so they never end a run
		if (previous == nullptr || !previous->notice || previous->notice_repeats < 1
		    || previous->notice_reason != reason)
		{
			return false;
		}
		chat_line& last = *previous;
		last.serial = m_next_serial++; // its text changed: the dialog lays it out again
		const auto before_rows = static_cast<int>(last.laid.rows.size());
		++last.notice_repeats;
		last.text = notice_text(reason, last.notice_repeats);
		last.age_seconds = 0.0; // the refusal just happened again, so the line is current again
		rewrap(last, faces());
		requeue_folded_notice(last);
		bump_history_revision();
		const int row_delta = static_cast<int>(last.laid.rows.size()) - before_rows;
		rebuild_rows();
		if (m_scroll > 0 && row_delta != 0)
		{
			// hold the reader's position; no unseen bump, since this is the same line updated
			m_scroll = std::clamp(m_scroll + row_delta, 0, max_scroll());
		}
		return true;
	}

	//============================================================================
	// composition + wrapping (measured once, never per frame)
	//============================================================================

	std::vector<rich_text::span> chat_overlay::compose(const chat_line& line) const
	{
		if (line.notice)
		{
			// a notice has no speaker, so there is no tag to put in front of it; server text is never parsed
			return rich_text::parse(line.text, {}, rich_text::no_syntax);
		}
		std::vector<rich_text::span> composed;
		const auto append = [&composed](std::vector<rich_text::span>&& part)
		{
			composed.insert(composed.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
		};
		if (line.channel == line_channel::whisper)
		{
			// HB-0562: "[From Name]: " or "[To Name]: " says which way it went; the name is data, as for a speaker
			const std::array<std::string, 1> correspondent{line.speaker_name};
			append(rich_text::parse(lang::get(line.own ? id_tag_whisper_to : id_tag_whisper_from), correspondent));
			append(m_links.parse_text(line.text, rich_text::typed_syntax)); // HB-0844
			return composed;
		}
		if (!viewer_has_side())
		{
			// a traveler receives BOTH faction channels and needs the side to tell them apart
			if (const std::string_view side = side_word(line.speaker_side); !side.empty())
			{
				const std::array<std::string, 1> argument{std::string(side)};
				append(rich_text::parse(lang::get(id_tag_side), argument));
			}
		}
		// the speaker's name is an argument: inserted as data, never read as markup
		const std::array<std::string, 1> speaker{line.speaker_name};
		append(rich_text::parse(lang::get(id_tag_speaker), speaker));
		append(m_links.parse_text(line.text, rich_text::typed_syntax)); // HB-0844
		return composed;
	}

	rich_text::faces chat_overlay::rich_faces(const chat_faces& face_set)
	{
		// no bold or italic face is baked for chat: both are synthetic styles of the body face
		return rich_text::faces{face_set.body, nullptr, nullptr, &face_set.emoji};
	}

	void chat_overlay::rewrap(chat_line& line, const chat_faces& face_set)
	{
		if (line.channel == line_channel::say)
		{
			line.laid = rich_text::block{}; // never drawn in the overlay: no rows, so it never scrolls or fades there
			line.gm_tag_width = 0;
			return;
		}
		const int column = m_layout.text.width > 0 ? m_layout.text.width
		                                           : chat_log_default_width - chat_scroll_gutter;
		// emoji-aware: an authored ":shortcode:" is measured as the glyph it draws as
		// HB-0479: the gm_tag takes its width, at the text height, off the first row
		line.gm_tag_width = 0;
		if (gm_tag_art* const tag = tag_for(line); tag != nullptr && !line.notice)
		{
			tag->load(m_context.target, m_context.archives, m_context.resampler);
			const int tag_width = tag->width_at(gm_tag_height(face_set.body.get_line_height()));
			line.gm_tag_width = tag_width > 0 ? tag_width + gm_tag_gap : 0;
		}
		line.laid = rich_text::layout(compose(line), rich_faces(face_set), column - line.gm_tag_width,
		                              column - chat_hanging_indent);
	}

	void chat_overlay::rebuild_rows()
	{
		m_rows.clear();
		for (std::size_t message = 0; message < m_lines.size(); ++message)
		{
			const chat_line& line = m_lines[message];
			for (std::size_t row = 0; row < line.laid.rows.size(); ++row)
			{
				m_rows.push_back(row_ref{static_cast<std::uint32_t>(message), static_cast<std::uint32_t>(row)});
			}
		}
		m_scroll = std::clamp(m_scroll, 0, max_scroll());
		if (m_scroll == 0)
		{
			m_unseen = 0; // back at the bottom (by scroll or by the history trimming past it): nothing unseen
		}
	}

	void chat_overlay::trim_to_limit()
	{
		while (m_lines.size() > chat_history_limit)
		{
			const auto evicted = std::find_if(m_lines.begin(), m_lines.end(), [](const chat_line& line)
			                                  { return line.channel == chat_first_evicted; });
			m_lines.erase(evicted != m_lines.end() ? evicted : m_lines.begin());
		}
	}

	chat_overlay::chat_line* chat_overlay::last_overlay_line()
	{
		for (auto line = m_lines.rbegin(); line != m_lines.rend(); ++line)
		{
			if (line->channel != line_channel::say)
			{
				return &*line;
			}
		}
		return nullptr;
	}

	void chat_overlay::bump_history_revision()
	{
		++m_history_revision;
	}

	chat_history_file::entry chat_overlay::disk_entry(const chat_line& line)
	{
		chat_history_file::entry saved;
		saved.arrived_at = line.arrived_at;
		saved.channel = line.channel;
		saved.speaker_name = line.speaker_name;
		saved.side = static_cast<std::uint8_t>(line.speaker_side);
		saved.text = line.text;
		saved.own = line.own;
		saved.gm = line.speaker_gm;
		return saved;
	}

	void chat_overlay::queue_for_disk(const chat_line& line)
	{
		if (!history_has_unwritten())
		{
			m_history_save_countdown = chat_history_save_seconds;
		}
		if (m_held_notice.has_value())
		{
			m_history_pending.push_back(std::move(*m_held_notice)); // a later line ends the notice's run
			m_held_notice.reset();
		}
		if (line.notice)
		{
			m_held_notice = disk_entry(line); // held until its run ends, so the file carries the final count
		}
		else
		{
			m_history_pending.push_back(disk_entry(line));
		}
		if (m_history_pending.size() > max_pending_history)
		{
			m_history_pending.erase(m_history_pending.begin());
			if (!m_history_overflow_logged)
			{
				m_history_overflow_logged = true;
				hb::log::warning("chat history: the unwritten queue is full, dropping the oldest lines");
			}
		}
	}

	void chat_overlay::requeue_folded_notice(const chat_line& line)
	{
		if (!history_has_unwritten())
		{
			m_history_save_countdown = chat_history_save_seconds;
		}
		if (m_held_notice.has_value())
		{
			m_held_notice = disk_entry(line); // still held: the count updates in place
			return;
		}
		m_history_pending.push_back(disk_entry(line)); // already written once: the file gets the updated record
	}

	void chat_overlay::begin_session()
	{
		// The memory store is this session's lines only. Lines that arrived before the character was known belong to
		// it and stay; a different character replaces the store (its predecessor's lines are flushed already).
		const bool first_character = m_history_owner.empty();
		m_history_owner = m_viewer_name;
		if (!first_character)
		{
			if (history_has_unwritten())
			{
				// the old character's flush failed: its lines must never land in the new character's file
				hb::log::warning("chat history: {} unwritten lines of the previous character were lost",
				                 m_history_pending.size() + (m_held_notice.has_value() ? 1 : 0));
			}
			m_history_pending.clear();
			m_held_notice.reset();
			m_lines.clear();
			m_rows.clear();
			// the conversations, the target and the recalled whispers are this character's session too
			m_whispers.clear();
			m_whisper_target.clear();
			m_whisper_chip.clear();
			std::erase_if(m_history, [](const sent_line& line) { return line.channel == chat_channel::whisper; });
			m_history_cursor = -1;
			if (m_channel == chat_channel::whisper)
			{
				set_channel(chat_channel::say, "new_character");
			}
			m_scroll = 0;
			m_unseen = 0;
			m_layout_dirty = true;
			++m_history_revision;
		}
		const std::int64_t now = chat_history_file::now_seconds();
		m_history_file = chat_history_file::session_path(m_context.asset_root, m_history_owner, now);
		m_history_write_failed = false;
		m_history_overflow_logged = false;
		chat_history_file::sweep_expired(m_context.asset_root, now);
	}

	void chat_overlay::flush_history()
	{
		if (m_history_owner.empty())
		{
			m_history_save_countdown = chat_history_save_seconds; // no file yet: wait, never retry per frame
			return;
		}
		if (m_held_notice.has_value())
		{
			m_history_pending.push_back(std::move(*m_held_notice));
			m_held_notice.reset();
		}
		if (m_history_pending.empty())
		{
			return;
		}
		if (chat_history_file::append(m_history_file, m_history_pending))
		{
			m_history_pending.clear();
			m_history_write_failed = false;
			return;
		}
		if (!m_history_write_failed)
		{
			m_history_write_failed = true; // one warning per outage; the retries stay quiet
			hb::log::warning("chat history: could not write {}", m_history_file.string());
		}
		m_history_save_countdown = chat_history_save_seconds; // the lines stay queued for the next throttle
	}

	int chat_overlay::max_scroll() const
	{
		return std::max(0, static_cast<int>(m_rows.size()) - m_layout.visible_rows);
	}

	int chat_overlay::scroll_track_width() const
	{
		return std::max(chat_scroll_track_width, m_layout.scroll_clear * 2 + m_layout.scrubber_width);
	}

	//============================================================================
	// layout + the resize grip
	//============================================================================

	bool chat_overlay::resize_allowed() const
	{
		return m_context.game.chat_resizable;
	}

	int chat_overlay::max_log_width(int ui_width) const
	{
		const int ceiling =
			static_cast<int>(std::lround(static_cast<double>(ui_width) * chat_log_max_width_fraction));
		return std::max(chat_log_min_width, ceiling);
	}

	void chat_overlay::restore_log_size(int width, int height)
	{
		// Zero is "never set". The ceiling here is the ABSOLUTE one; ensure_layout narrows it per window
		// without writing back, so a stored 512 survives a spell in a 4:3 window.
		if (width > 0)
		{
			m_log_width = std::clamp(width, chat_log_min_width, chat_log_max_width);
		}
		if (height > 0)
		{
			m_log_height = std::clamp(height, chat_log_min_height, chat_log_max_height);
		}
		m_layout_dirty = true;
	}

	void chat_overlay::apply_log_size(int width, int height, int ui_width)
	{
		// the clamp applies to the STORED logical size; ui_scale multiplies whatever survives it
		const int clamped_width = std::clamp(width, chat_log_min_width, max_log_width(ui_width));
		const int clamped_height = std::clamp(height, chat_log_min_height, chat_log_max_height);
		if (clamped_width == m_log_width && clamped_height == m_log_height)
		{
			return;
		}
		m_log_width = clamped_width;
		m_log_height = clamped_height;
		// the visible-row count is height / the live pitch, so a resize re-measures the whole block
		m_layout_dirty = true;
	}

	void chat_overlay::persist_log_size()
	{
		// never from apply_log_size, which runs every frame of a drag and would rewrite the profile throughout
		if (m_log_size_sink)
		{
			m_log_size_sink(m_log_width, m_log_height);
		}
	}

	void chat_overlay::note_resize(std::string_view reason) const
	{
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_resize", [&](journal_fields& fields)
		{
			fields.add("width", m_log_width)
				.add("height", m_log_height)
				.add("rows", m_log_height / m_line_pitch)
				.add("reason", reason);
		});
#else
		static_cast<void>(reason);
#endif
	}

	void chat_overlay::ensure_layout(renderer& target, const chat_faces& face_set)
	{
		const int ui_w = target.ui_width();
		m_layout_ui_height = target.ui_height();
		if (!m_layout_dirty && ui_w == m_layout_ui_width)
		{
			return;
		}
		m_layout_ui_width = ui_w;
		m_layout_dirty = false;

		// the stored size is the player's own; a narrow window only lowers the ceiling over it
		const int width = std::clamp(m_log_width, chat_log_min_width, max_log_width(ui_w));
		const int height = std::clamp(m_log_height, chat_log_min_height, chat_log_max_height);
		const int previous_column = m_layout.text.width;

		// the scrollbar's parts, floored to whole device pixels for the live scale
		m_layout.scroll_clear = pixel_floor(chat_scroll_clear);
		m_layout.scrubber_width = pixel_floor(chat_scroll_scrubber_width);
		const int track_width = scroll_track_width();
		const int gutter = track_width + (chat_scroll_gutter - chat_scroll_track_width);
		// the list popups' scrollbars share the log's whole-pixel parts
		m_list_popup_metrics.scroll_clear = m_layout.scroll_clear;
		m_list_popup_metrics.scrubber_width = m_layout.scrubber_width;
		m_list_popup_metrics.track_width = track_width;

		m_layout.log = rect{chat_anchor_x, chat_anchor_y, width, height};
		m_layout.text = rect{m_layout.log.x, m_layout.log.y, width - gutter, height};
		m_layout.track = rect{m_layout.log.x + width - track_width, m_layout.log.y, track_width, height};
		// the grip OVERLAPS the bottom of the track and is tested first, so the corner resizes
		m_layout.grip = resize_grip_rect(m_layout.log.x + width, m_layout.log.y + height);
		m_layout.visible_rows = std::max(1, height / m_line_pitch);

		const int input_x = m_layout.log.x;
		m_layout.input = rect{input_x, 0, width, m_input_height}; // y is placed per frame (below the pill)
		// the chip box and the field follow the current word; place_input measures it on a label change
		m_chip_word.clear();

		if (m_layout.text.width != previous_column)
		{
			for (chat_line& line : m_lines)
			{
				rewrap(line, face_set);
			}
			rebuild_rows();
		}
		m_scroll = std::clamp(m_scroll, 0, max_scroll());
		m_pill_unseen = pill_unmeasured; // re-measure the pill against the new column
	}

	//============================================================================
	// the emoji picker
	//============================================================================

	void chat_overlay::update_picker()
	{
		if (!m_input_open)
		{
			live_picker().close("input_closed");
			return;
		}
		live_picker().update(live_field());
	}

	void chat_overlay::picked_emoji(bool inserted)
	{
		if (inserted)
		{
			// the COMMIT is a widget activation and clicks like one; opening, filtering and moving stay silent
			m_context.audio.play_ui_click();
		}
	}

	//============================================================================
	// the live input + the attached dialog input (HB-0612)
	//============================================================================

	text_box& chat_overlay::live_field() const
	{
		return using_attached() ? *m_attached.field : *m_own_surface.field;
	}

	emoji_picker& chat_overlay::live_picker() const
	{
		return using_attached() ? *m_attached.picker : *m_own_surface.picker;
	}

	command_palette& chat_overlay::live_palette() const
	{
		return using_attached() ? *m_attached.palette : *m_own_surface.palette;
	}

	void chat_overlay::attach_input(input_surface surface)
	{
		detach_input(m_attached.field);
		if (own_input_open())
		{
			close_input(); // one input at a time: the line is put away before the dialog's takes over
		}
		m_attached = std::move(surface);
		m_attached_blurred = false; // a fresh input starts as a put-away line does
		m_command_mode = false;
		m_history_cursor = -1;
	}

	void chat_overlay::detach_input(const text_box* field)
	{
		if (m_attached.field == nullptr || m_attached.field != field)
		{
			return;
		}
		if (using_attached() && m_input_open)
		{
			close_input(); // a line left open in the closing dialog is put away while its pieces still exist
		}
		m_attached = input_surface{};
		m_attached_blurred = false;
	}

	bool chat_overlay::attached_input_open() const
	{
		return using_attached() && m_input_open;
	}

	bool chat_overlay::attached_input_showing() const
	{
		return using_attached() && (!m_attached.showing || m_attached.showing());
	}

	void chat_overlay::open_attached_input()
	{
		if (!attached_input_showing() || m_input_open)
		{
			return; // nothing attached, its page is not the one shown, or already open
		}
		if (!m_attached_blurred)
		{
			// the line was put away (sent, Escape, a reply): it starts afresh exactly as open_input's does - no command
			// mode, no refusal, and a sticky channel carried (HB-0508) else say. Its field is empty already.
			m_command_mode = false;
			m_command_pending_id = 0;
			m_command_error.clear();
			m_command_error_value.clear();
			if (carries_channel())
			{
				set_channel(m_channel, "open_sticky");
			}
			else
			{
				set_channel(chat_channel::say, "open");
			}
		}
		// a blurred line comes back as it was left: its text, command mode and channel
		m_attached_blurred = false;
		m_input_open = true;
		m_history_cursor = -1;
		m_escape_pending = false;
		m_channel_clear_presses = 0;
		m_attached.field->set_active(true);
		update_picker();
	}

	void chat_overlay::blur_attached_input()
	{
		if (!attached_input_open())
		{
			return;
		}
		m_input_open = false;
		m_attached_blurred = true;
		m_escape_pending = false;
		m_channel_clear_presses = 0;
		m_attached.field->set_active(false);
		m_attached.picker->close("input_blurred");
	}

	bool chat_overlay::handle_attached_event(const event& incoming)
	{
		if (!attached_input_showing())
		{
			return false; // the dialog shows another page: its input takes nothing
		}
		if (!m_input_open)
		{
			// Enter focuses the dialog's input exactly where it would open the input line
			if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
			{
				open_attached_input();
				return true;
			}
			return false;
		}
		if (incoming.type == event_type::key_down || incoming.type == event_type::text_input)
		{
			return handle_input_keyboard(incoming);
		}
		return handle_list_popup_pointer(incoming, incoming.x, incoming.y);
	}

	void chat_overlay::attached_field_pressed()
	{
		if (!attached_input_open())
		{
			return;
		}
		m_channel_clear_presses = 0; // reaching for the mouse is not the second backspace
		m_escape_pending = false;    // ...nor the character a leading backslash was guarding
		update_picker();
	}

	void chat_overlay::submit_attached()
	{
		if (!attached_input_open() || m_command_pending_id != 0)
		{
			return;
		}
		submit();
	}

	void chat_overlay::refresh_palette(command_palette& palette, const command_palette::faces& face_set,
	                                   const list_popup_metrics& metrics, float scale, int width)
	{
		const chat_command_defs* held = m_commands ? m_commands() : nullptr;
		const command_palette::stamp state{held, held != nullptr ? held->size() : 0, m_palette_revision, scale, width,
		                                   face_set.body.get_line_height(), m_command_mode};
		const std::string& typed = live_field().get_value();
		if (!palette.stale(state, typed))
		{
			return;
		}
		const command_palette::source from{held, m_command_recent, &m_value_candidates, &m_resolve_text,
		                                   &m_notice_format};
		palette.rebuild(state, typed, from, face_set, metrics);
	}

	//============================================================================
	// channel + escape
	//============================================================================

	void chat_overlay::set_channel(chat_channel channel, std::string_view reason)
	{
		m_channel = channel;
		m_channel_clear_presses = 0; // whatever the channel just did, an armed clear is no longer armed
		note_channel(reason);
	}

	void chat_overlay::note_channel(std::string_view reason) const
	{
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_channel", [&](journal_fields& fields)
		{
			fields.add("channel", channel_name(m_channel))
				.add("reason", reason)
				.add("presses", m_channel_clear_presses);
		});
#else
		static_cast<void>(reason);
#endif
	}

	bool chat_overlay::handle_invoker_text(char typed)
	{
		if (m_escape_pending)
		{
			return resolve_escape(typed);
		}
		if (live_field().get_caret() != 0)
		{
			return false; // an invoker is only an invoker at position zero
		}
		if (const channel_invoker* row = find_channel_invoker(typed); row != nullptr)
		{
			// consumed on the keystroke, whichever channel it names - the table is the whole rule
			set_channel(row->channel, "invoker");
			return true;
		}
		if (typed == hb::shared::game::chat_command_prefix)
		{
			// consumed like a channel invoker: a '/' line is always a command
			m_command_mode = true;
			note_channel("command");
			return true;
		}
		if (typed == chat_invoker_escape)
		{
			return arm_escape(typed);
		}
		return false;
	}

	bool chat_overlay::resolve_escape(char typed)
	{
		const std::string& value = live_field().get_value();
		// the backslash is still exactly where it was left, and nothing has moved the caret off it
		const bool armed =
			live_field().get_caret() == 1 && !value.empty() && value.front() == chat_invoker_escape;
		m_escape_pending = false;
		if (armed && is_escapable(typed) && live_field().replace_range(0, 1, std::string_view(&typed, 1)))
		{
			// the backslash was a dead key: consumed, and the character it guarded goes in literally
			note_channel("escaped");
			update_picker();
			return true;
		}
		// nothing was being escaped, so BOTH characters stay exactly as typed
		note_channel("escape_literal");
		return false;
	}

	bool chat_overlay::arm_escape(char typed)
	{
		// The backslash goes in, visible for its one keystroke, so there is no invisible mode. A refused
		// insert (the line is full) arms nothing and is left to the field to reject.
		if (!live_field().replace_range(0, 0, std::string_view(&typed, 1)))
		{
			return false;
		}
		m_escape_pending = true;
		m_channel_clear_presses = 0;
		note_channel("escape_armed");
		update_picker();
		return true;
	}

	//============================================================================
	// input handling
	//============================================================================

	void chat_overlay::open_input()
	{
		m_input_open = true;
		m_command_mode = false;
		m_command_pending_id = 0;
		m_command_error.clear();
		m_command_error_value.clear();
		m_history_cursor = -1;
		m_field.clear();
		m_field.set_active(true);
		// HB-0508: a sticky channel carries into the new line; otherwise the line starts on say. Command mode is
		// never carried (reset above): a '/' line is one-shot
		if (carries_channel())
		{
			set_channel(m_channel, "open_sticky");
		}
		else
		{
			set_channel(chat_channel::say, "open");
		}
		m_escape_pending = false;
		m_picker.close("input_opened");
	}

	void chat_overlay::values_changed()
	{
		++m_palette_revision; // every palette rebuilds its rows with the new values on its next refresh
	}

	void chat_overlay::close_input()
	{
		client_logistics::forget_emoji_picks(); // a sent line already counted them; any other close drops them
		if (m_on_command_closed)
		{
			m_on_command_closed();
		}
		m_input_open = false;
		m_attached_blurred = false; // put away, not blurred: the next focus starts afresh
		m_command_mode = false;
		m_command_pending_id = 0; // a closed input waits for nothing; a late reply is stale
		m_command_error.clear();
		m_command_error_value.clear();
		text_box& field = live_field();
		field.set_active(false);
		field.clear();
		m_channel_clear_presses = 0;
		m_escape_pending = false;
		live_picker().close("input_closed");
	}

	void chat_overlay::submit()
	{
		// the channel is the LATCH; the invoker was eaten, so the field holds exactly what goes on the wire
		const std::string payload = live_field().get_value();
		if (m_command_mode)
		{
			client_logistics::forget_emoji_picks();
			submit_command(payload);
			return;
		}
		if (payload.empty())
		{
			close_input(); // Enter on an empty line just puts the line away
			return;
		}
		if (payload.front() == hb::shared::game::chat_command_prefix)
		{
			// a pasted leading '/' is still a command: no '/' line ever reaches chat_send. The line becomes the command
			// line it would have been typed as, so a refusal shows under it as it does for a typed one.
			const std::string typed = payload.substr(1);
			live_field().set_value(typed);
			m_command_mode = true;
			note_channel("command");
			client_logistics::forget_emoji_picks();
			submit_command(typed);
			return;
		}
		if (transmit(payload, true))
		{
			close_input(); // the line renders when the server's broadcast arrives - never echoed locally
		}
	}

	void chat_overlay::announce_refusal(hb::shared::net::chat_reject reason)
	{
		if (m_refusal_quiet_seconds > 0.0 && m_refusal_quiet_reason == reason)
		{
			return;
		}
		m_refusal_quiet_reason = reason;
		m_refusal_quiet_seconds = chat_refusal_quiet_seconds;
		report_command_error(std::string(reject_word(reason)));
	}

	bool chat_overlay::transmit(const std::string& payload, bool announce)
	{
		if (m_channel == chat_channel::whisper && m_whisper_target.empty())
		{
			// a whisper never goes out to nobody: the line drops back to say and the typed text is kept
			set_channel(chat_channel::say, "whisper_no_target");
			return false;
		}
		const chat_channel channel = m_channel;
		const bool whisper = channel == chat_channel::whisper;
		// the dead may whisper (HB-0562: it touches nothing in the world), never say or faction
		if (!whisper && viewer_is_dead())
		{
			// the server refuses the dead on both channels; the typed text is kept and the chip says why
			note_channel("dead");
			if (announce)
			{
				announce_refusal(hb::shared::net::chat_reject::dead);
			}
			return false;
		}
		if (channel == chat_channel::faction && !viewer_may_speak_faction())
		{
			// a traveler reads both faction channels and may speak on neither; the chip says so
			if (announce)
			{
				announce_refusal(hb::shared::net::chat_reject::no_faction);
			}
			return false;
		}
		if (const std::optional<hb::shared::net::chat_reject> refusal = local_text_refusal(payload); refusal.has_value())
		{
			if (announce)
			{
				announce_refusal(*refusal);
			}
			return false;
		}
		if (!cooldown_allows(announce))
		{
			return false;
		}

#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_send", [&](journal_fields& fields)
		{
			fields.add("channel", channel_name(channel)).add("text", payload);
			if (whisper)
			{
				fields.add("target", m_whisper_target);
			}
		});
#endif
		if (whisper)
		{
			if (m_on_whisper)
			{
				m_on_whisper(m_whisper_target, payload);
				client_logistics::emoji_line_sent(payload); // its ":code:"s count toward the bare ':' pins
			}
		}
		else if (m_on_send)
		{
			m_on_send(channel, payload);
			client_logistics::emoji_line_sent(payload); // its ":code:"s count toward the bare ':' pins
		}
		remember_sent(sent_line{channel, false, payload, recorded_target()});
		m_cooldown_seconds = chat_send_cooldown_seconds;
		return true;
	}

	void chat_overlay::report_command_error(std::string text)
	{
		if (m_on_status)
		{
			m_on_status(std::move(text));
			return;
		}
		append_system_line(std::move(text));
	}

	void chat_overlay::submit_command(const std::string& typed)
	{
		using namespace hb::shared::game;
		if (m_command_pending_id != 0)
		{
			return; // one command in flight: the input waits for its reply
		}
		const chat_command_word word = chat_command_input::first_word(typed);
		if (word.invoker.empty())
		{
			close_input(); // a bare '/' just puts the line away
			return;
		}
		const chat_command_defs* held = m_commands ? m_commands() : nullptr;
		const chat_command_def* entry = held != nullptr ? chat_command_input::find(*held, word.invoker) : nullptr;
		m_last_command_invoker = word.invoker;
		if (entry != nullptr && entry->id == command_id_whisper_to && word_count(typed) > to_command_words)
		{
			// HB-0562 (user, 2026-10-16): "/to name text" is refused with a hint - nothing is sent, the channel is not
			// entered, and the line stays to be corrected
			m_command_error = std::string(lang::get(id_whisper_to_name_only));
			m_command_error_value = live_field().get_value();
			return;
		}
		if (entry == nullptr)
		{
			// unknown (or above this session's role: the server never lists those) is answered here, never sent
			m_command_error = format_command_notice(
				static_cast<std::uint16_t>(hb::shared::net::chat_command_notice::unknown_command), {word.invoker});
			m_command_error_value = live_field().get_value();
			return;
		}
		// the shared parser pre-checks the line; the server re-runs it on what arrives
		std::vector<parsed_argument> parsed;
		const chat_command_parse_result verdict =
			parse_chat_command(std::string(1, chat_command_prefix) + typed, *entry, player_role_level, parsed);
		if (verdict.code != hb::shared::net::chat_command_notice::ok)
		{
			m_command_error = format_command_notice(static_cast<std::uint16_t>(verdict.code), verdict.notice_arguments);
			m_command_error_value = live_field().get_value();
			return; // the typed line is kept so it can be corrected
		}
		// the words as typed, dash flags included (HB-0732): the server re-runs the parse on them
		const std::vector<std::string> args =
			chat_command_arguments(std::string(1, chat_command_prefix) + typed, *entry, player_role_level);
		if (entry->id == command_id_whisper_to && !args.empty())
		{
			// HB-0562: the whisper channel is client state, so /to runs here and never goes on the wire
			note_recent_command(entry->id);
			remember_sent(sent_line{m_channel, true, typed, recorded_target()});
			enter_whisper(args.front());
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_command", [&](journal_fields& fields)
		{
			fields.add("invoker", entry->invoker).add("id", static_cast<int>(entry->id)).add("args", args.size());
		});
#endif
		// request ids are never 0 (the server's "no request"); the counter wraps past it
		const std::uint16_t request_id = m_next_request_id;
		m_next_request_id = static_cast<std::uint16_t>(m_next_request_id + 1);
		if (m_next_request_id == 0)
		{
			m_next_request_id = 1;
		}
		note_recent_command(entry->id);
		remember_sent(sent_line{m_channel, true, typed, recorded_target()});
		if (m_on_command && m_on_command(entry->id, request_id, args))
		{
			m_command_pending_id = request_id; // the input stays, showing "sending", until the reply arrives
			m_command_error.clear();
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::chat_message, "chat_command_sending", [&](journal_fields& fields)
			{
				fields.add("request_id", static_cast<int>(request_id)).add("id", static_cast<int>(entry->id));
			});
#endif
			return;
		}
		close_input(); // nothing went out (no link): nothing to wait for
	}

	void chat_overlay::note_recent_command(std::uint16_t command_id)
	{
		std::erase(m_command_recent, command_id);
		m_command_recent.insert(m_command_recent.begin(), command_id);
		if (m_command_recent.size() > command_recent_limit)
		{
			m_command_recent.resize(command_recent_limit);
		}
		++m_palette_revision; // the recents lead an empty query's list
	}

	void chat_overlay::remember_sent(sent_line line)
	{
		if (m_history.empty() || m_history.back() != line)
		{
			m_history.push_back(std::move(line));
		}
		if (m_history.size() > chat_input_history_limit)
		{
			m_history.pop_front();
		}
	}

	bool chat_overlay::command_list_open() const
	{
		// a resolved panel still lists value candidates (HB-0570): the arrows move that selection too
		return m_command_mode && live_palette().list_open();
	}

	void chat_overlay::apply_line(const sent_line& line)
	{
		live_picker().close("history");
		if (line.channel == chat_channel::whisper && line.whisper_target.empty())
		{
			set_channel(chat_channel::say, "history_no_target"); // a whisper with nobody to go to is never restored
		}
		else
		{
			if (line.channel == chat_channel::whisper)
			{
				set_whisper_target(line.whisper_target); // a recalled whisper goes back to whoever it went to
			}
			set_channel(line.channel, "history");
		}
		m_command_mode = line.command;
		live_field().set_value(line.text); // the caret lands at the end
	}

	void chat_overlay::recall_history(int step)
	{
		const int newest = static_cast<int>(m_history.size());
		if (m_history_cursor < 0)
		{
			if (step > 0 || newest == 0)
			{
				return; // Down with nothing recalled has nowhere to go
			}
			m_history_draft = sent_line{m_channel, m_command_mode, live_field().get_value(), recorded_target()};
			m_history_cursor = newest;
		}
		m_history_cursor = std::clamp(m_history_cursor + step, 0, newest);
		if (m_history_cursor == newest)
		{
			apply_line(m_history_draft); // past the newest: the line being typed comes back
			m_history_cursor = -1;
			return;
		}
		apply_line(m_history[static_cast<std::size_t>(m_history_cursor)]);
	}

	void chat_overlay::receive_command_result(std::uint16_t request_id, std::uint16_t code,
	                                          const std::vector<std::string>& wire_args)
	{
		// HB-0902: typed content arguments become their localized names once, here; every line below reads these
		const std::vector<std::string> args = resolve_typed_arguments(wire_args);
		const bool waited_on = m_command_pending_id != 0 && request_id == m_command_pending_id;
#ifdef DEF_CLAUDE_TESTING
		// the reply as the player reads it (resolved, as shown), so a test asserts the words, not only the code
		const std::string shown_text =
			code == command_code_ok ? command_ok_text(args) : format_command_notice(code, args);
		journal_record(journal_channel::chat_message, "chat_command_reply", [&](journal_fields& fields)
		{
			fields.add("request_id", static_cast<int>(request_id))
				.add("code", static_cast<int>(code))
				.add("matched", waited_on)
				.add("text", shown_text);
		});
#endif
		// HB-0634: a sent /reply latches the whisper channel on its target, as /to does; keyed on the result key.
		// Deliberately before the stale check: the player did send /r, so a late ok still retargets (the input is kept)
		if (code == command_code_ok && args.size() > reply_ok_target_index && args[0] == command_key_reply_ok)
		{
			retarget_whisper(args[reply_ok_target_index], "reply_command");
		}
		if (!waited_on)
		{
			// stale (an older request, or the input was closed meanwhile): an ok still lands on the status feed,
			// an error has no line left to attach to
			if (code == command_code_ok)
			{
				deliver_command_line(code, command_ok_text(args));
			}
			return;
		}
		m_command_pending_id = 0;
		if (code == command_code_ok)
		{
			deliver_command_line(code, command_ok_text(args));
			close_input();
			return;
		}
		m_command_error = format_command_notice(code, args);
		m_command_error_value = live_field().get_value(); // the line stays, and so does the reason, until it is edited
	}

	std::vector<std::string> chat_overlay::resolve_typed_arguments(const std::vector<std::string>& wire_args) const
	{
		namespace ref = hb::shared::game::loc_reference;
		std::vector<std::string> resolved = wire_args;
		if (!m_resolve_argument)
		{
			return resolved;
		}
		for (std::string& text : resolved)
		{
			// only a well-formed token is typed; anything else shows as received. The sinks draw plain text (no markup)
			if (!text.starts_with(ref::argument_prefix))
			{
				continue;
			}
			if (const std::optional<ref::argument> typed = ref::parse_typed_argument(text); typed.has_value())
			{
				text = m_resolve_argument(typed->kind, typed->value);
			}
		}
		return resolved;
	}

	std::string chat_overlay::command_ok_text(const std::vector<std::string>& args) const
	{
		// HB-0479: an ok naming its own loc key (chatcmd.gm.ok.on) reads that text from the cache
		if (!args.empty() && args[0].starts_with(command_key_prefix) && m_resolve_text)
		{
			// HB-0477: the rest of the arguments fill {0}.. of that text (counts, refused group names)
			return fill_command_slots(m_resolve_text(args[0]), std::span<const std::string>(args).subspan(1));
		}
		return format_command_notice(command_code_ok, args);
	}

	std::string chat_overlay::fill_command_slots(std::string_view pattern, std::span<const std::string> values)
	{
		// a command text's {0}..{3} the server sent no value for read as nothing, never as the placeholder
		std::array<std::string_view, command_notice_max_args> slot{};
		for (std::size_t i = 0; i < slot.size() && i < values.size(); ++i)
		{
			slot[i] = values[i];
		}
		return lang::fill(pattern, slot);
	}

	std::string chat_overlay::format_command_notice(std::uint16_t code, const std::vector<std::string>& args) const
	{
		// HB-0477: a command_failed carrying a reason says it (a cache key resolves to its text)
		if (code == command_code_failed && !args.empty() && !args[0].empty())
		{
			// HB-0593: the reason's own arguments follow it and fill its {0}.., as an ok's do
			const std::string reason_pattern =
				args[0].starts_with(command_key_prefix) && m_resolve_text ? m_resolve_text(args[0]) : args[0];
			const std::string reason = fill_command_slots(reason_pattern, std::span<const std::string>(args).subspan(1));
			return fill_command_slots(lang::get(id_command_failed_reason), std::span<const std::string>(&reason, 1));
		}
		const std::string id = std::format("{}{}", id_command_notice_prefix, code);
		std::array<std::string, command_notice_max_args> slot{};
		for (std::size_t i = 0; i < slot.size() && i < args.size(); ++i)
		{
			slot[i] = args[i];
		}
		if (code == command_code_unknown && slot[0].empty())
		{
			slot[0] = m_last_command_invoker; // the server names nothing, so a gated command reads like a missing one
		}
		// these two name a parameter by its cache key; the player reads the localized word
		const bool names_param = code == command_code_missing || code == command_code_bad_value;
		if (names_param && m_resolve_text && !slot[0].empty())
		{
			slot[0] = m_resolve_text(slot[0]);
		}
		return fill_command_slots(lang::get(id), slot);
	}

	void chat_overlay::deliver_command_line(std::uint16_t code, std::string text)
	{
		if (code == command_code_ok && m_on_status)
		{
			m_on_status(std::move(text));
			return;
		}
		append_system_line(std::move(text));
	}

	void chat_overlay::append_system_line(std::string text)
	{
		chat_line line;
		line.channel = line_channel::system;
		line.notice = true;
		line.notice_repeats = 0; // not a chat_reject: fold_repeat_notice must not merge into it
		line.text = std::move(text);
		append_line(std::move(line));
	}

	command_palette::faces chat_overlay::palette_faces(const chat_faces& face_set)
	{
		return command_palette::faces{face_set.body, face_set.chip, face_set.emoji};
	}

	void chat_overlay::refresh_command_panel(const chat_faces& face_set)
	{
		refresh_palette(m_palette, palette_faces(face_set), m_list_popup_metrics, m_font_scale, m_layout.log.width);
	}

	bool chat_overlay::handle_command_key(key_code key)
	{
		std::optional<std::string> picked;
		if (!live_palette().handle_key(key, live_field().get_value(), picked))
		{
			return false;
		}
		if (picked.has_value())
		{
			apply_command_pick(std::move(*picked));
		}
		return true;
	}

	void chat_overlay::apply_command_pick(std::string line)
	{
		if (m_command_pending_id != 0)
		{
			return; // the line is frozen while its command waits
		}
		// a command word and a space resolves it, so the panel turns to its parameters and stays up; a value goes in place
		live_field().set_value(std::move(line));
		const input_surface& surface = using_attached() ? m_attached : m_own_surface;
		if (surface.remeasure)
		{
			surface.remeasure(); // the next key reads the new rows, not the ones built before the pick
		}
	}

	list_popup_anchor chat_overlay::own_list_popup_anchor() const
	{
		// it hangs from the input line with no gap, under the gold hairline, the log's width
		const int edge_y = m_layout.input.y + m_input_height + chat_input_underline_height;
		if (m_layout_ui_height <= 0)
		{
			return list_popup_anchor{m_layout.log.x, m_layout.log.width, edge_y, list_popup_direction::down, std::nullopt};
		}
		// the room runs to the window bottom, in the block's own units (it draws scaled about its anchor)
		const float scale = std::max(m_scale, chat_min_scale);
		const int bottom = chat_anchor_y + static_cast<int>(static_cast<float>(m_layout_ui_height - chat_anchor_y) / scale);
		return list_popup_anchor{m_layout.log.x, m_layout.log.width, edge_y, list_popup_direction::down,
		                       std::max(0, bottom - edge_y)};
	}

	std::string_view chat_overlay::command_strip_text() const
	{
		if (m_command_pending_id != 0)
		{
			return lang::get(id_command_sending);
		}
		if (!m_command_error.empty() && m_command_error_value == live_field().get_value())
		{
			return m_command_error;
		}
		return live_palette().live_error();
	}

	std::string_view chat_overlay::command_ghost() const
	{
		const text_box& field = live_field();
		if (!m_input_open || !m_command_mode || m_command_pending_id != 0)
		{
			return {};
		}
		return live_palette().ghost(field.get_value(), field.get_caret() == field.get_value().size());
	}

#ifdef DEF_CLAUDE_TESTING
	void chat_overlay::agent_widgets(std::vector<agent_widget>& out) const
	{
		if (!own_input_open())
		{
			return; // no input line drawn (the chat dialog reports its own): nothing to report
		}
		// the chat block draws scaled about its anchor, so its rects go forward to the logical space
		const std::function<rect(const rect&)> to_screen = [this](const rect& area)
		{
			const auto forward = [this](int value, int anchor)
			{ return anchor + static_cast<int>(std::lround(static_cast<double>(value - anchor) * m_scale)); };
			return rect{forward(area.x, chat_anchor_x), forward(area.y, chat_anchor_y),
			            static_cast<int>(std::lround(area.width * m_scale)),
			            static_cast<int>(std::lround(area.height * m_scale))};
		};
		const bool pending = m_command_pending_id != 0;
		add_widget_value(out, "chat.input", widget_kind::text_field, current_chip().word, to_screen(m_layout.field),
		                 m_field.get_value(), !pending);
		m_picker.agent_widgets(out, "chat.emoji.", to_screen);
		if (!m_command_mode)
		{
			return;
		}
		m_palette.agent_widgets(out, "chat.command.", to_screen, command_strip_text(), command_ghost(), m_layout.field,
		                        pending);
	}
#endif

	void chat_overlay::draw_command_panel(renderer& target, const chat_faces& face_set)
	{
		// the emoji list owns the list popup while it is up
		if (!own_input_open() || !m_command_mode || m_picker.is_open())
		{
			m_palette.hide();
			return;
		}
		m_palette.render(target, palette_faces(face_set), own_list_popup_anchor(), m_list_popup_metrics, command_strip_text(),
		                 m_command_pending_id != 0);
	}

	void chat_overlay::return_to_current()
	{
		m_scroll = 0;
		m_unseen = 0;
		m_pill_unseen = pill_unmeasured;
		m_pill.hide(); // the pill goes with the count, so neither its hover nor its press may outlive it
	}

	bool chat_overlay::pill_shown() const
	{
		// the width says whether place_pill has seated it yet, so a click cannot beat the first frame
		return m_unseen > 0 && m_pill.shown();
	}

	void chat_overlay::set_hidden_by_dialog(bool hidden)
	{
		if (hidden == m_hidden_by_dialog)
		{
			return;
		}
		// whichever input is live is put away BEFORE the flip, while it is still the live one
		if (m_input_open)
		{
			close_input();
		}
		m_hidden_by_dialog = hidden;
		if (hidden)
		{
			// no hover or drag survives the hide: the dialog owns the pointer now
			m_hovered = false;
			m_dragging_scrubber = false;
			m_resize.end();
			m_pill.clear_pointer();
		}
	}

	bool chat_overlay::handle_event(const event& incoming)
	{
		const bool keyboard = incoming.type == event_type::key_down || incoming.type == event_type::text_input;
		if (m_hidden_by_dialog)
		{
			// hidden or fading out: clicks go through to the world and the dialog. HB-0612: the dialog's input takes
			// the keys the input line would (Enter focuses it) when no window above took them first
			return keyboard && handle_attached_event(incoming);
		}
		if (yielding() && !keyboard)
		{
			// fading back in: the pointer waits for the block to settle, but keys reach the input line at once, so an
			// Enter right after the chat dialog closes still opens it
			return false;
		}
		sync_scale();
		// the block draws inside its own scale scope, so the pointer comes back through it first
		const int pointer_x = to_chat(incoming.x, chat_anchor_x);
		const int pointer_y = to_chat(incoming.y, chat_anchor_y);

		if (m_input_open)
		{
			if (handle_input_event(incoming, pointer_x, pointer_y))
			{
				return true;
			}
		}
		else if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
		{
			open_input();
			return true;
		}
		return handle_log_pointer(incoming, pointer_x, pointer_y);
	}

	bool chat_overlay::handle_input_event(const event& incoming, int pointer_x, int pointer_y)
	{
		// re-seated per event: a lazily baked face can be re-baked or evicted between frames (font_cache.h)
		const chat_faces face_set = faces();
		m_field.set_font(face_set.body);
		m_field.set_emoji_face(&face_set.emoji);

		if (incoming.type == event_type::key_down || incoming.type == event_type::text_input)
		{
			return handle_input_keyboard(incoming);
		}
		if (handle_list_popup_pointer(incoming, pointer_x, pointer_y))
		{
			return true;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left
		    && handle_input_press(pointer_x, pointer_y))
		{
			return true;
		}
		if (incoming.type == event_type::mouse_move || incoming.type == event_type::mouse_button_up)
		{
			// the field hit-tests in its own unscaled space; finishing a drag-selection is never consumed
			event local = incoming;
			local.x = pointer_x;
			local.y = pointer_y;
			m_field.handle_event(local);
		}
		return false;
	}

	bool chat_overlay::handle_list_popup_pointer(const event& incoming, int pointer_x, int pointer_y)
	{
		command_palette& palette = live_palette();
		emoji_picker& picker = live_picker();
		// HB-0494: a click on a listed command inserts it, as Tab does; hovering one highlights it
		const int hovered_row = palette.row_at(pointer_x, pointer_y);
		const bool left_press = incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left;
		if (left_press && hovered_row >= 0)
		{
			apply_command_pick(palette.picked_line(hovered_row, live_field().get_value()));
			return true;
		}
		if (incoming.type == event_type::mouse_move && hovered_row >= 0)
		{
			palette.hover(hovered_row);
		}
		if (left_press)
		{
			bool inserted = false;
			if (picker.press(pointer_x, pointer_y, live_field(), inserted))
			{
				picked_emoji(inserted);
				return true;
			}
			if (palette.contains(pointer_x, pointer_y))
			{
				return true; // its padding, scrollbar, a header or the strip: the palette's, never a click through it
			}
		}
		if (incoming.type == event_type::mouse_wheel)
		{
			// a notch moves the same number of emoji rows on either input
			return picker.wheel(incoming.wheel, pointer_x, pointer_y, m_list_popup_metrics) ||
			       palette.wheel(incoming.wheel, pointer_x, pointer_y);
		}
		return false;
	}

	bool chat_overlay::handle_input_keyboard(const event& incoming)
	{
		if (incoming.type == event_type::key_down)
		{
			return handle_input_key(incoming);
		}
		return handle_input_text(incoming);
	}

	bool chat_overlay::handle_input_key(const event& incoming)
	{
		// HB-0529: while a command waits for its reply the line is frozen; Escape alone leaves
		if (m_command_pending_id != 0)
		{
			if (incoming.key == key_code::escape)
			{
				close_input();
			}
			return true;
		}
		// any key ends a pending escape, leaving the backslash in the field as ordinary text
		m_escape_pending = false;
		text_box& field = live_field();
		// the picker takes its keys first: while it is up, Enter inserts and Escape only closes the list
		bool inserted = false;
		if (live_picker().handle_key(incoming.key, field, inserted))
		{
			picked_emoji(inserted);
			return true;
		}
		// HB-0495: Up/Down recall sent lines unless the command list is listing matches; once cycling has begun the
		// arrows stay with it (a recalled command re-opens its hint) until a character is typed
		const bool arrow = incoming.key == key_code::up || incoming.key == key_code::down;
		if (arrow && (m_history_cursor >= 0 || !command_list_open()))
		{
			recall_history(incoming.key == key_code::up ? -1 : 1);
			return true;
		}
		if (incoming.key == key_code::backspace || incoming.key == key_code::del)
		{
			m_history_cursor = -1; // editing the recalled line makes it the draft
		}
		// HB-0479: the command panel's selection keys, while it lists matches
		if (m_command_mode && handle_command_key(incoming.key))
		{
			return true;
		}
		// HB-0529: Tab takes the grey completion of the word under the caret
		if (m_command_mode && incoming.key == key_code::tab)
		{
			if (const std::string ghost(command_ghost()); !ghost.empty())
			{
				field.replace_range(field.get_value().size(), field.get_value().size(), ghost);
				return true;
			}
		}
		if (incoming.key == key_code::escape)
		{
			close_input();
			return true;
		}
		if (incoming.key == key_code::enter)
		{
			submit();
			return true;
		}
		if (incoming.key == key_code::backspace && field.get_value().empty())
		{
			press_empty_backspace(incoming.repeat);
			return true;
		}
		// anything else ends an armed clear: the two presses have to be CONSECUTIVE
		m_channel_clear_presses = 0;
		if (incoming.ctrl && incoming.key == key_code::v)
		{
			// HB-0601: a paste is typed text, so it takes the invoker path (a pasted '/line' enters command mode)
			event pasted;
			pasted.type = event_type::text_input;
			pasted.text = clipboard::get_text();
			return handle_input_text(pasted);
		}
		field.handle_event(incoming);
		update_picker();
		return true; // every other key too, so the world's letter hotkeys cannot fire mid-sentence
	}

	void chat_overlay::press_empty_backspace(bool repeat)
	{
		if (m_command_mode)
		{
			if (!repeat)
			{
				m_command_mode = false; // backspace over the consumed '/'
				note_channel("command_cleared");
			}
			return;
		}
		// with no text left, what backspace clears is a STICKY channel (faction, a whisper), and only on discrete presses
		if (!channel_is_sticky(m_channel))
		{
			return;
		}
		if (repeat)
		{
			// a held key is not a decision; journalled so a test can prove the refusal happened
			note_channel("repeat_ignored");
			return;
		}
		++m_channel_clear_presses;
		if (m_channel_clear_presses >= chat_channel_clear_presses)
		{
			set_channel(chat_channel::say, "backspace");
		}
		else
		{
			note_channel("armed"); // the first press: the hint says what the second does
		}
	}

	bool chat_overlay::handle_input_text(const event& incoming)
	{
		if (m_command_pending_id != 0)
		{
			return true; // the line is frozen while its command waits for the reply (HB-0529)
		}
		m_history_cursor = -1; // typing a character ends a history cycle (HB-0495)
		// an invoker at position zero is consumed on the keystroke; a leading backslash escapes it
		// a paste is the same keystrokes at once: leading invokers are consumed one by one (HB-0601);
		// text before the caret or mid-line never reaches here as an invoker, exactly as when typed
		std::size_t consumed = 0;
		while (consumed < incoming.text.size() && handle_invoker_text(incoming.text[consumed]))
		{
			++consumed;
		}
		if (consumed > 0 && consumed == incoming.text.size())
		{
			return true;
		}
		// whatever fell through ends a pending escape, and re-fills the line past an armed clear
		m_escape_pending = false;
		m_channel_clear_presses = 0;
		if (consumed == 0)
		{
			live_field().handle_event(incoming);
		}
		else
		{
			event remainder = incoming;
			remainder.text.erase(0, consumed);
			live_field().handle_event(remainder);
		}
		update_picker(); // a ':' opens the list, a shortcode character filters it, a closing ':' converts
		return true;
	}

	bool chat_overlay::handle_input_press(int pointer_x, int pointer_y)
	{
		if (m_field.contains(pointer_x, pointer_y))
		{
			m_channel_clear_presses = 0; // reaching for the mouse is not the second backspace
			m_escape_pending = false;    // ...nor the character a leading backslash was guarding
			m_field.begin_mouse_selection(pointer_x);
			update_picker();
			return true;
		}
		return false;
	}

	bool chat_overlay::handle_log_pointer(const event& incoming, int pointer_x, int pointer_y)
	{
		switch (incoming.type)
		{
		case event_type::mouse_button_down:
			return incoming.button == mouse_button::left && press_log(pointer_x, pointer_y);
		case event_type::mouse_button_up:
			return release_log(pointer_x, pointer_y);
		case event_type::mouse_wheel:
			return wheel_log(incoming.wheel, pointer_x, pointer_y);
		default:
			return false;
		}
	}

	bool chat_overlay::press_log(int pointer_x, int pointer_y)
	{
		// the grip is tested BEFORE the track, so the shared corner resizes rather than scrubs
		if (resize_allowed() && m_layout.grip.contains(pointer_x, pointer_y))
		{
			press_grip(pointer_x, pointer_y);
			return true;
		}
		if (pill_shown() && m_pill.press(pointer_x, pointer_y))
		{
			return true; // ARMED, not activated: the release returns to current, so the held look gets its frames
		}
		if (max_scroll() > 0 && m_layout.track.contains(pointer_x, pointer_y))
		{
			m_dragging_scrubber = true;
			return true;
		}
		return false;
	}

	void chat_overlay::press_grip(int pointer_x, int pointer_y)
	{
		const bool double_click = m_last_grip_click >= 0.0
		                          && m_clock_seconds - m_last_grip_click
		                                 <= chat_grip_double_click_seconds;
		m_last_grip_click = m_clock_seconds;
		if (double_click)
		{
			m_resize.end();
			apply_log_size(chat_log_default_width, chat_log_default_height, m_layout_ui_width);
			persist_log_size();
			note_resize("reset");
			return;
		}
		m_resize.begin(pointer_x, pointer_y, size_px{m_log_width, m_log_height});
	}

	bool chat_overlay::release_log(int pointer_x, int pointer_y)
	{
		if (m_resize.active())
		{
			end_resize();
			return true;
		}
		if (m_pill.armed())
		{
			release_pill(pointer_x, pointer_y);
			return true;
		}
		if (m_dragging_scrubber)
		{
			m_dragging_scrubber = false;
			return true;
		}
		return false;
	}

	void chat_overlay::cancel_press()
	{
		if (m_resize.active())
		{
			end_resize();
		}
		m_pill.cancel_press();
		m_dragging_scrubber = false;
		m_field.cancel_press();
	}

	void chat_overlay::end_resize()
	{
		m_resize.end();
		if (m_log_width != m_resize.start_size().width || m_log_height != m_resize.start_size().height)
		{
			// a press that MOVED the box is not half of a double-click that would reset it
			m_last_grip_click = no_grip_click;
			persist_log_size(); // the gesture is over - this is the one write it earns
		}
		note_resize("drag");
	}

	void chat_overlay::release_pill(int pointer_x, int pointer_y)
	{
		// a press dragged off the pill and released elsewhere cancels, the way a button does
		bool inside = false;
		m_pill.release(pointer_x, pointer_y, inside);
		if (inside)
		{
			// every widget activation plays this (sound_manager.cpp, play_ui_click)
			m_context.audio.play_ui_click();
			return_to_current();
		}
	}

	bool chat_overlay::wheel_log(int wheel, int pointer_x, int pointer_y)
	{
		if (!m_layout.log.contains(pointer_x, pointer_y) || max_scroll() <= 0)
		{
			return false;
		}
		m_scroll = std::clamp(m_scroll + wheel * chat_scroll_wheel_rows, 0, max_scroll());
		if (m_scroll == 0)
		{
			return_to_current();
		}
		return true;
	}

	//============================================================================
	// update
	//============================================================================

	void chat_overlay::update(double step_seconds)
	{
		sync_scale();
		m_clock_seconds += step_seconds;
		m_links.update(step_seconds);
		if (m_links.revision() != m_links_revision)
		{
			m_links_revision = m_links.revision();
			relayout_linked_lines();
		}
		for (chat_line& line : m_lines)
		{
			line.age_seconds += step_seconds;
		}
		m_cooldown_seconds = std::max(0.0, m_cooldown_seconds - step_seconds);
		m_refusal_quiet_seconds = std::max(0.0, m_refusal_quiet_seconds - step_seconds);
		if (history_has_unwritten())
		{
			m_history_save_countdown -= step_seconds;
			if (m_history_save_countdown <= 0.0)
			{
				flush_history();
			}
		}
		m_field.update(step_seconds);
		settle_font_scale(step_seconds);

		const double fade_step = step_seconds / chat_dialog_fade_seconds;
		m_presence = m_hidden_by_dialog ? std::max(0.0, m_presence - fade_step) : std::min(1.0, m_presence + fade_step);
		if (yielding())
		{
			return; // the store, the unseen count and the cooldown above keep running; the pointer does not
		}
		const int pointer_x = to_chat(m_context.mouse_x, chat_anchor_x);
		const int pointer_y = to_chat(m_context.mouse_y, chat_anchor_y);
		update_hover(pointer_x, pointer_y);
		update_resize_drag(pointer_x, pointer_y);

		const int scrollable = max_scroll();
		update_scrubber_drag(pointer_y, scrollable);
		m_scroll = std::clamp(m_scroll, 0, scrollable);
		const bool in_use = m_hovered || own_input_open() || m_scroll > 0;
		m_since_interaction = in_use ? 0.0 : m_since_interaction + step_seconds;
		update_fades(step_seconds, scrollable);
	}

	void chat_overlay::update_hover(int pointer_x, int pointer_y)
	{
		m_hovered = m_layout.log.contains(pointer_x, pointer_y);
		update_link_hover(pointer_x, pointer_y);
		// tested per frame, not off mouse_move, so a pill appearing under a still pointer is hovered too
		if (m_unseen > 0)
		{
			m_pill.update_hover(pointer_x, pointer_y);
		}
		else
		{
			m_pill.hide(); // the pill went away mid-press: there is nothing left to release onto
		}
	}

	void chat_overlay::update_link_hover(int pointer_x, int pointer_y)
	{
		if (!m_hovered || m_rows.empty())
		{
			return;
		}
		// the inverse of draw_log_rows: rows sit bottom-up from the log's bottom edge, one pitch each
		const int total = static_cast<int>(m_rows.size());
		const int last = total - m_scroll;
		const int first = std::max(0, last - m_layout.visible_rows);
		const int from_bottom = m_layout.log.y + m_layout.log.height - pointer_y;
		if (from_bottom <= 0 || m_line_pitch <= 0)
		{
			return;
		}
		const int index = last - (from_bottom + m_line_pitch - 1) / m_line_pitch;
		if (index < first || index >= last)
		{
			return;
		}
		const row_ref& row = m_rows[static_cast<std::size_t>(index)];
		const chat_line& line = m_lines[row.message];
		if (row_alpha(line) * m_presence <= 0.0)
		{
			return; // faded out: nothing there to point at
		}
		int row_x = m_layout.text.x + (row.row == 0 ? 0 : chat_hanging_indent);
		if (row.row == 0)
		{
			row_x += line.gm_tag_width;
		}
		if (const std::uint32_t uiid = chat_link_book::link_at(line.text, line.laid, row.row, pointer_x - row_x);
		    uiid != 0)
		{
			m_links.hover(uiid);
		}
	}

	void chat_overlay::relayout_linked_lines()
	{
		const chat_faces face_set = faces();
		bool changed = false;
		for (chat_line& line : m_lines)
		{
			if (line.notice || !chat_link_book::has_link(line.text))
			{
				continue;
			}
			rewrap(line, face_set);
			line.serial = m_next_serial++; // the name changed: cached layouts are stale
			changed = true;
		}
		if (changed)
		{
			rebuild_rows();
			m_layout_dirty = true;
			++m_history_revision;
		}
	}

	bool chat_overlay::insert_item_link(std::uint32_t uiid)
	{
		if (!m_input_open || uiid == 0)
		{
			return false;
		}
		text_box& field = live_field();
		if (!chat_link_book::has_room_for(field.get_value(), uiid))
		{
			return false;
		}
		const std::size_t caret = field.get_caret();
		return field.replace_range(caret, caret, hb::shared::game::chat_item_link_token(uiid));
	}

	void chat_overlay::update_resize_drag(int pointer_x, int pointer_y)
	{
		if (!m_resize.active())
		{
			return;
		}
		if (!resize_allowed())
		{
			m_resize.end(); // the setting went off mid-drag: the size stays where it is
			return;
		}
		// the grip follows the cursor, clamped on the stored logical size
		const size_px wanted = m_resize.size_at(pointer_x, pointer_y);
		apply_log_size(wanted.width, wanted.height, m_layout_ui_width);
	}

	void chat_overlay::update_scrubber_drag(int pointer_y, int scrollable)
	{
		if (!m_dragging_scrubber || scrollable <= 0)
		{
			return;
		}
		// the cursor's position in the track maps straight onto the scroll range
		const int travel = std::max(1, m_layout.track.height - chat_scroll_min_scrubber);
		const double from_top = std::clamp(
			static_cast<double>(pointer_y - m_layout.track.y - chat_scroll_min_scrubber / 2)
				/ static_cast<double>(travel),
			0.0, 1.0);
		m_scroll = scrollable - static_cast<int>(std::lround(from_top * scrollable));
		if (m_scroll == 0)
		{
			m_unseen = 0;
		}
	}

	void chat_overlay::update_fades(double step_seconds, int scrollable)
	{
		// the scrollbar and grip share the scrollbar's ~140ms cadence
		const double step = step_seconds / chat_scrollbar_fade_seconds;
		// invisible at rest, in on hover, held up the whole time the log is scrolled off the bottom
		const double target_alpha = (scrollable > 0 && (m_hovered || m_scroll > 0)) ? 1.0 : 0.0;
		m_scrollbar_alpha = ease_toward(m_scrollbar_alpha, target_alpha, step);
		// the grip is hover-only for the same reason, so the window is still fully transparent at rest
		const double grip_target = (resize_allowed() && (m_hovered || m_resize.active())) ? 1.0 : 0.0;
		m_grip_alpha = ease_toward(m_grip_alpha, grip_target, step);
		// HB-0494: the scrim backs only lines that are showing (or an open line), and stands
		// down while a spell winds up; it eases in and out on the lines' own fade, never popping
		const bool backs_text = own_input_open() || (has_live_text() && !m_casting);
		m_scrim_alpha = ease_toward(m_scrim_alpha, backs_text ? 1.0 : 0.0, step_seconds / chat_line_fade_seconds);
	}

	double chat_overlay::ease_toward(double current, double target, double step)
	{
		return (target > current) ? std::min(target, current + step) : std::max(target, current - step);
	}

	//============================================================================
	// drawing
	//============================================================================

	double chat_overlay::row_alpha(const chat_line& line) const
	{
		if (m_scroll > 0)
		{
			return 1.0; // reading history: the age fade is about the LIVE overlay, not the record
		}
		// a line ages from its arrival, but using the box brings it back and restarts the delay from then
		const double age = std::min(line.age_seconds, m_since_interaction);
		if (age <= chat_line_life_seconds)
		{
			return 1.0;
		}
		const double faded = (age - chat_line_life_seconds) / chat_line_fade_seconds;
		return std::clamp(1.0 - faded, 0.0, 1.0);
	}

	bool chat_overlay::has_live_text() const
	{
		const int total = static_cast<int>(m_rows.size());
		if (total == 0)
		{
			return false;
		}
		if (m_scroll > 0)
		{
			return true; // scrolled up into the history: what is on screen is exactly what is being read
		}
		// only the band the log shows counts; an aged-out line is retained but not chat to read
		const int first = std::max(0, total - m_layout.visible_rows);
		for (int index = first; index < total; ++index)
		{
			if (row_alpha(m_lines[m_rows[static_cast<std::size_t>(index)].message]) > 0.0)
			{
				return true;
			}
		}
		return false;
	}

	void chat_overlay::draw_scrim(renderer& target, const rect& area, double strength) const
	{
		if (area.width <= 0 || area.height <= 0 || strength <= 0.0)
		{
			return;
		}
		// solid across the left of the column, then ramped to nothing at the right edge
		const int hold = static_cast<int>(
			std::lround(static_cast<double>(area.width) * static_cast<double>(chat_scrim_hold_fraction)));
		const color ink = with_alpha(ui_colors::chat_scrim, strength);
		target.fill_rect(rect{area.x, area.y, hold, area.height}, ink);
		fill_fade(target, rect{area.x + hold, area.y, area.width - hold, area.height}, ui_colors::chat_scrim,
		          ui_colors::chat_scrim.a, strength, fade_toward::right, chat_scrim_steps, fade_sample::band_start);
	}

	void chat_overlay::draw_log_rows(renderer& target, const chat_faces& face_set) const
	{
		font& body = face_set.body;
		// the glyph box is centred in the tight pitch row; when taller, the clip bleeds by the overhang
		const int row_text_offset = chat_row_text_offset(body, m_line_pitch);
		const int clip_bleed = std::max(0, -row_text_offset);

		const int total = static_cast<int>(m_rows.size());
		const int last = total - m_scroll;
		const int first = std::max(0, last - m_layout.visible_rows);

		// one colour per channel over the three-offset shadow; emoji take neither (rich_text.h)
		target.push_clip(rect{m_layout.log.x, m_layout.log.y - clip_bleed, m_layout.log.width,
		                      m_layout.log.height + clip_bleed * 2});
		for (int index = first; index < last; ++index)
		{
			const row_ref& row = m_rows[static_cast<std::size_t>(index)];
			const chat_line& line = m_lines[row.message];
			const double alpha = row_alpha(line) * m_presence;
			if (alpha <= 0.0)
			{
				continue;
			}
			const auto ink_alpha = scaled_alpha(untinted_color.a, alpha);
			const color ink = with_alpha_value(
				ui_colors::chat_line_ink(line.notice, line.own, line.channel == line_channel::faction,
			                         line.channel == line_channel::whisper),
				ink_alpha);
			const color shade = with_alpha_value(ui_colors::text_shadow, ink_alpha);
			// only a message's FIRST row may touch the left edge (the hanging-indent security rule)
			int row_x = m_layout.text.x + (row.row == 0 ? 0 : chat_hanging_indent);
			const int row_y = m_layout.log.y + m_layout.log.height - (last - index) * m_line_pitch;
			if (gm_tag_art* const tag = tag_for(line); row.row == 0 && line.gm_tag_width > 0 && tag != nullptr)
			{
				// HB-0479: a share of the text height, centred on it, plain alpha (no blend), before the name
				const int tag_height = gm_tag_height(body.get_line_height());
				tag->draw_chat(target, row_x, row_y + row_text_offset + (body.get_line_height() - tag_height) / 2,
				                    tag_height, ink_alpha);
				row_x += line.gm_tag_width;
			}
			draw_chat_row(target, line.laid, row.row, rich_faces(face_set), body, m_line_pitch,
			              static_cast<float>(row_x), row_y, ink, shade, full_alpha);
		}
		target.pop_clip();
	}

	void chat_overlay::draw_scrollbar(renderer& target)
	{
		const int scrollable = max_scroll();
		const double bar_alpha = m_scrollbar_alpha * m_presence;
		if (scrollable <= 0 || bar_alpha <= 0.0)
		{
			return;
		}
		// A scrubber on nothing: a painted track put a permanent dark stripe down a window whose premise
		// is being transparent until you look for it.
		const int total = static_cast<int>(m_rows.size());
		const int from_top = scrollable - m_scroll; // 0 = the oldest row is at the top of the view
		const scrubber_geometry geometry{m_layout.scroll_clear, m_layout.scrubber_width, chat_scroll_min_scrubber};
		draw_scrubber(target, m_layout.track, geometry, m_layout.visible_rows, total, from_top,
		              with_alpha(ui_colors::chat_scroll_scrubber, bar_alpha));
	}

	void chat_overlay::draw_grip(renderer& target)
	{
		const double grip_alpha = m_grip_alpha * m_presence;
		if (!resize_allowed() || grip_alpha <= 0.0)
		{
			return;
		}
		// gold while held, the scrollbar's stone tone otherwise - no new shade and no baked art
		const color base = m_resize.active() ? ui_colors::resize_grip_held : ui_colors::resize_grip_ink;
		draw_resize_grip(target, m_layout.grip, with_alpha(base, grip_alpha),
		                 pixel_floor(resize_grip_notch_thickness));
	}

	void chat_overlay::place_pill(const chat_faces& face_set)
	{
		if (m_unseen <= 0)
		{
			m_pill.hide();
			m_pill_unseen = pill_unmeasured; // the next count measures afresh
			return;
		}
		if (m_pill_unseen != m_unseen) // the count is the only thing that moves: format + measure on change
		{
			m_pill_unseen = m_unseen;
			// one template, the count's slot wrapped gold here, so it reads gold whether or not the lang entry
			// carries its own markup (an inner run wins, and it is the same gold)
			std::string pattern(lang::get(id_return_pill));
			for (const std::string_view slot_text : return_pill_slots)
			{
				if (const std::size_t slot = pattern.find(slot_text); slot != std::string::npos)
				{
					pattern.replace(slot, slot_text.size(),
					                rich_text::ink_open(ui_colors::gold_title) + std::string(slot_text) +
					                    std::string(rich_text::ink_close));
					break;
				}
			}
			const std::array<std::string, 1> count{std::format("{}", m_unseen)};
			m_pill.set_text(pattern, count);
			m_pill.measure(face_set.body, nullptr);
		}
		m_pill.set_origin(m_layout.log.x, m_layout.log.y + m_layout.log.height + chat_block_gap);
	}

	void chat_overlay::draw_pill(renderer& target, const chat_faces& face_set)
	{
		if (m_unseen > 0)
		{
			m_pill.render(target, face_set.body, nullptr, m_presence);
		}
	}

	chat_overlay::channel_chip chat_overlay::current_chip() const
	{
		// the dead and the side-less traveler share one muted "you may not send this" look
		if (m_command_mode)
		{
			return command_chip();
		}
		if (m_channel == chat_channel::whisper)
		{
			return channel_chip{m_whisper_chip, ui_colors::chat_whisper}; // the dead may whisper, so it is never blocked
		}
		if (viewer_is_dead())
		{
			return channel_chip{lang::get(id_chip_dead), ui_colors::chat_chip_blocked};
		}
		if (m_channel != chat_channel::faction)
		{
			return channel_chip{lang::get(id_chip_say), ui_colors::chat_say};
		}
		if (!viewer_may_speak_faction())
		{
			return channel_chip{lang::get(id_chip_blocked), ui_colors::chat_chip_blocked};
		}
		return channel_chip{lang::get(id_chip_faction), ui_colors::chat_faction};
	}

	chat_overlay::channel_chip chat_overlay::command_chip() const
	{
		return channel_chip{lang::get(id_chip_command), ui_colors::gold_label};
	}

	void chat_overlay::draw_channel_chip(renderer& target, font& chip_face, const channel_chip& chip)
	{
		// the outline in the channel's colour is what keeps the chip from reading as the message's first word
		m_layout.chip.y = m_layout.input.y + (m_input_height - chip_height) / 2;
		draw_chip(target, chip_face, rect{m_layout.chip.x, m_layout.chip.y, m_layout.chip_column, chip_height},
		          chip.word, chip.ink);
	}

	void chat_overlay::draw_input(renderer& target, const chat_faces& face_set)
	{
		if (!own_input_open())
		{
			return;
		}
		draw_channel_chip(target, face_set.chip, current_chip());
		// the field's ink follows the channel, so the line reads as where it will land before it is sent
		m_field.set_chromeless(true, input_ink());
		m_field.render(target);
		// the gold hairline under the whole block
		draw_input_marks(target, face_set.body, m_field,
		                 rect{m_layout.input.x, m_layout.input.y + m_input_height, m_layout.input.width,
		                      chat_input_underline_height});
	}

	color chat_overlay::input_ink() const
	{
		// the typed line is our own line on its channel, in the ink it will be logged in
		return ui_colors::chat_line_ink(false, true, m_channel == chat_channel::faction,
		                                m_channel == chat_channel::whisper);
	}

	void chat_overlay::draw_input_marks(renderer& target, font& body, const text_box& field, const rect& hairline,
	                                    float units) const
	{
		const rect& box = field.bounds();
		const int text_y = box.y + (box.height - body.get_line_height()) / 2;
		// an armed channel clear says so in the empty field, gone the moment anything is typed; it starts at the field's
		// text origin plus the caret's clearance, in the surface's units
		if (m_channel_clear_presses > 0 && field.get_value().empty())
		{
			const int clearance = static_cast<int>(std::lround(static_cast<float>(chat_input_hint_clearance) * units));
			body.draw_text_shadowed(target, lang::get(id_clear_hint), box.x + text_box::text_pad_x + clearance, text_y,
			                        ui_colors::chat_chip_blocked, ui_colors::text_shadow);
		}
		// HB-0529: the completion of the word being typed, grey right after the caret (it shows only with the caret at the
		// end), following the field's horizontal scroll and kept inside the field (Tab takes it)
		if (const std::string_view ghost = command_ghost(); !ghost.empty())
		{
			target.push_clip(box);
			command_palette::draw_ghost(target, body, ghost, field.caret_x(), text_y);
			target.pop_clip();
		}
		// the gold hairline, dimmed while the local send cooldown runs
		const std::uint8_t line_alpha = m_cooldown_seconds > 0.0 ? ui_colors::chat_input_cooling_alpha : ui_colors::gold_label.a;
		target.fill_rect(hairline, with_alpha_value(ui_colors::gold_label, line_alpha));
	}

	void chat_overlay::draw_picker(renderer& target, const chat_faces& face_set)
	{
		if (!own_input_open())
		{
			m_picker.close("input_closed");
			return;
		}
		m_picker.render(target, emoji_picker::faces{face_set.body, face_set.emoji}, own_list_popup_anchor(), m_list_popup_metrics);
	}

	void chat_overlay::measure_channel_chip(const chat_faces& face_set)
	{
		const channel_chip chip = current_chip();
		if (chip.word == m_chip_word)
		{
			return;
		}
		m_chip_word = std::string(chip.word);
		m_layout.chip_column = measure_chip(face_set.chip, chip.word);
		// the text origin lands chat_chip_text_gap past the chip; the field adds its own inset inside its box
		const int field_left = m_layout.chip_column + chat_chip_text_gap - text_box::text_pad_x;
		m_layout.chip = rect{m_layout.input.x, m_layout.chip.y, m_layout.chip_column, chip_height};
		m_layout.field = rect{m_layout.input.x + field_left, m_layout.field.y,
		                      m_layout.input.width - field_left, m_input_height};
	}

	void chat_overlay::place_input(const chat_faces& face_set)
	{
		if (!own_input_open())
		{
			return;
		}
		// directly under the log (and the pill when it shows), so typing grows the block DOWNWARD
		const int block_bottom = (m_unseen > 0 && m_pill.shown())
		                             ? m_pill.bounds().y + m_pill.bounds().height
		                             : m_layout.log.y + m_layout.log.height;
		m_layout.input.y = block_bottom + chat_block_gap;
		measure_channel_chip(face_set);
		refresh_command_panel(face_set); // HB-0479: a no-op unless the typed line moved
		m_layout.field.y = m_layout.input.y;
		// set_bounds resets the field's horizontal scroll, so it is re-seated only when the box moves
		if (m_layout.field.x != m_field_bounds.x || m_layout.field.y != m_field_bounds.y
		    || m_layout.field.width != m_field_bounds.width || m_layout.field.height != m_field_bounds.height)
		{
			m_field_bounds = m_layout.field;
			m_field.set_bounds(m_field_bounds);
		}
	}

	rect chat_overlay::scrim_area() const
	{
		rect area = m_layout.log;
		if (own_input_open())
		{
			// one surface down to the gold hairline, or the field reads as a separate window below the chat
			const int bottom =
				m_layout.input.y + m_input_height + chat_input_underline_height;
			area.height = std::max(area.height, bottom - area.y);
		}
		return area;
	}

	void chat_overlay::render(renderer& target)
	{
		if (m_presence <= 0.0)
		{
			return; // fully faded out behind the chat dialog
		}
		sync_scale();
		sync_face();
		const chat_faces face_set = faces();
		m_field.set_font(face_set.body);
		m_field.set_emoji_face(&face_set.emoji);
		ensure_layout(target, face_set);

		// scaled about the ANCHOR CORNER so (6, 6) never moves; skipped at 100%. Say bubbles stay outside.
		const bool scaled = std::abs(m_scale - 1.0f) > chat_scale_epsilon;
		if (scaled)
		{
			target.push_scale_about(m_scale, chat_anchor_x, chat_anchor_y);
		}

		place_pill(face_set);
		place_input(face_set);
		// the scrim IS the log box's background; only its strength moves (m_scrim_alpha)
		draw_scrim(target, scrim_area(), m_scrim_alpha * m_presence);
		draw_log_rows(target, face_set);
		draw_scrollbar(target);
		draw_grip(target);
		draw_pill(target, face_set);
		draw_input(target, face_set);
		draw_picker(target, face_set); // under the input line, and over everything else in the block
		draw_command_panel(target, face_set); // HB-0479: the same list popup, for commands

		if (scaled)
		{
			target.pop_scale();
		}
	}

} // namespace hb::client
