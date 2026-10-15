#include "chat_overlay.h"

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

	[[nodiscard]] std::string chat_overlay::format_one(std::string_view id, std::string_view value)
	{
		const std::string pattern(lang::get(id));
		try
		{
			const std::string_view argument = value;
			return std::vformat(pattern, std::make_format_args(argument));
		}
		catch (const std::format_error& failure)
		{
			hb::log::warning("chat: lang id '{}' is not a valid format string ({})", id, failure.what());
			return pattern;
		}
	}

	// alpha, scaled by a 0..1 strength
	[[nodiscard]] std::uint8_t chat_overlay::scaled_alpha(std::uint8_t base, double strength)
	{
		return static_cast<std::uint8_t>(
			std::lround(std::clamp(strength, 0.0, 1.0) * static_cast<double>(base)));
	}

	[[nodiscard]] color chat_overlay::with_alpha(const color& base, std::uint8_t alpha)
	{
		return color{base.r, base.g, base.b, alpha};
	}

	[[nodiscard]] std::string chat_overlay::wrap_shortcode(std::string_view shortcode)
	{
		std::string token;
		token.reserve(shortcode.size() + shortcode_delimiter_count);
		token += rich_text::emoji_delimiter;
		token += shortcode;
		token += rich_text::emoji_delimiter;
		return token;
	}

	std::string_view chat_overlay::channel_name(chat_channel channel)
	{
		return channel == chat_channel::faction ? "faction" : "say";
	}

	chat_overlay::chat_overlay(screen_context& context)
		: m_context(context)
		, m_field(rect{0, 0, chat_log_default_width, chat_input_stock_height}, context.font_label, false,
		          hb::shared::net::chat_wire_text_size)
	{
		// the input line is a chromeless field on a transparent overlay: a channel chip and a gold
		// hairline, no panel and no fill
		m_field.set_chromeless(true, ui_colors::chat_say);
		// a player may format chat: bold, italic and emoji, never a colour (HB-0481)
		m_field.set_syntax(rich_text::typed_syntax);
		// the visible cap (markers free) and the wire's byte cap: typing stops at whichever comes first
		m_field.set_visible_limit(hb::shared::net::chat_text_size);
		load_log_size();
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
		m_picker_row_height = std::max(chat_picker_stock_row_height, m_line_pitch + chat_picker_pitch_extra);
		m_command_key.clear(); // the command rows are measured in the face, so they rebuild at the new size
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
			load_history();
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
		line.speaker_gm = incoming.speaker_gm != 0;
		append_line(std::move(line));
	}

	void chat_overlay::append_line(chat_line&& line)
	{
		rewrap(line, faces());
		if (line.arrived_at == 0)
		{
			line.arrived_at = chat_history_file::now_seconds();
		}
		line.clock = chat_history_file::clock_text(line.arrived_at);
		line.serial = m_next_serial++;

		const auto added_rows = static_cast<int>(line.laid.rows.size());
		m_lines.push_back(std::move(line));
		trim_to_limit();
		rebuild_rows();
		mark_history_changed();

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
			composed += format_one(id_reject_repeat, std::format("{}", repeats));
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
		mark_history_changed();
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
		append(rich_text::parse(line.text, {}, rich_text::typed_syntax));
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
		if (line.speaker_gm && !line.notice && m_gm_tag != nullptr)
		{
			m_gm_tag->load(m_context.target, m_context.archives, m_context.resampler);
			const int tag_width = m_gm_tag->width_at(gm_tag_height(face_set.body.get_line_height()));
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

	void chat_overlay::mark_history_changed()
	{
		++m_history_revision;
		if (!m_history_dirty)
		{
			m_history_dirty = true;
			m_history_save_countdown = chat_history_save_seconds;
		}
	}

	void chat_overlay::load_history()
	{
		// Lines that arrived before the character was known belong to it: they are merged in, not dropped. After a
		// character switch the store holds the previous character's lines (already flushed), which are discarded.
		std::deque<chat_line> early = m_history_owner.empty() ? std::move(m_lines) : std::deque<chat_line>{};
		m_history_owner = m_viewer_name;
		m_lines.clear();
		m_rows.clear();
		m_scroll = 0;
		m_unseen = 0;
		const std::int64_t now = chat_history_file::now_seconds();
		const std::vector<chat_history_file::entry> stored =
			chat_history_file::load(chat_history_file::path_for(m_context.asset_root, m_history_owner), now);
		const chat_faces face_set = faces();
		for (const chat_history_file::entry& saved : stored)
		{
			chat_line line;
			line.channel = saved.channel;
			line.arrived_at = saved.arrived_at;
			line.clock = chat_history_file::clock_text(saved.arrived_at);
			line.speaker_name = saved.speaker_name;
			line.speaker_side = static_cast<faction>(saved.side);
			line.text = saved.text;
			line.own = saved.own;
			line.speaker_gm = saved.gm;
			line.notice = saved.channel == line_channel::system;
			line.notice_repeats = 0; // a restored notice never folds into a new one
			line.age_seconds = chat_restored_age_seconds;
			rewrap(line, face_set);
			line.serial = m_next_serial++;
			m_lines.push_back(std::move(line));
		}
		const bool merged = !early.empty();
		for (chat_line& line : early)
		{
			m_lines.push_back(std::move(line));
		}
		if (merged)
		{
			std::stable_sort(m_lines.begin(), m_lines.end(),
			                 [](const chat_line& a, const chat_line& b) { return a.arrived_at < b.arrived_at; });
		}
		trim_to_limit();
		rebuild_rows();
		m_layout_dirty = true;
		++m_history_revision;
		m_history_dirty = false;
		if (merged)
		{
			mark_history_changed(); // the merged lines are not on disk yet
		}
	}

	void chat_overlay::flush_history()
	{
		if (!m_history_dirty || m_history_owner.empty())
		{
			return;
		}
		m_history_dirty = false;
		std::vector<chat_history_file::entry> entries;
		entries.reserve(m_lines.size());
		for (const chat_line& line : m_lines)
		{
			chat_history_file::entry saved;
			saved.arrived_at = line.arrived_at;
			saved.channel = line.channel;
			saved.speaker_name = line.speaker_name;
			saved.side = static_cast<std::uint8_t>(line.speaker_side);
			saved.text = line.text;
			saved.own = line.own;
			saved.gm = line.speaker_gm;
			entries.push_back(std::move(saved));
		}
		const std::filesystem::path file = chat_history_file::path_for(m_context.asset_root, m_history_owner);
		if (chat_history_file::save(file, entries, chat_history_file::now_seconds()))
		{
			m_history_write_failed = false;
			return;
		}
		if (!m_history_write_failed)
		{
			m_history_write_failed = true; // one warning per outage; the retries stay quiet
			hb::log::warning("chat history: could not write {}", file.string());
		}
		m_history_dirty = true; // try again at the next throttle
		m_history_save_countdown = chat_history_save_seconds;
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

	void chat_overlay::load_log_size()
	{
		// Zero is "never set". The ceiling here is the ABSOLUTE one; ensure_layout narrows it per window
		// without writing back, so a stored 512 survives a spell in a 4:3 window.
		const game_settings& saved = m_context.game;
		if (saved.chat_log_width > 0)
		{
			m_log_width = std::clamp(saved.chat_log_width, chat_log_min_width, chat_log_max_width);
		}
		if (saved.chat_log_height > 0)
		{
			m_log_height = std::clamp(saved.chat_log_height, chat_log_min_height, chat_log_max_height);
		}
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
		// never from apply_log_size, which runs every frame of a drag and would rewrite client.json throughout
		m_context.game.chat_log_width = m_log_width;
		m_context.game.chat_log_height = m_log_height;
		if (m_context.persist_game_settings)
		{
			m_context.persist_game_settings();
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

	int chat_overlay::picker_rows() const
	{
		return std::min(static_cast<int>(m_picker_matches.size()), chat_picker_visible_rows);
	}

	void chat_overlay::close_picker(std::string_view reason)
	{
		if (!m_picker_open)
		{
			return;
		}
		m_picker_open = false;
		m_picker_matches.clear();
		m_picker_query.clear();
		m_picker_selected = 0;
		m_picker_scroll = 0;
		m_picker_panel = rect{};
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "picker_close", [&](journal_fields& fields)
		{
			fields.add("reason", reason);
		});
#else
		static_cast<void>(reason);
#endif
	}

	std::size_t chat_overlay::find_picker_anchor(const std::string& value, std::size_t caret)
	{
		// only shortcode characters may lie between the ':' and the caret, so an earlier colon cannot claim it
		for (std::size_t back = caret; back > 0; --back)
		{
			const char character = value[back - 1];
			if (character == rich_text::emoji_delimiter)
			{
				return back - 1;
			}
			if (!rich_text::is_shortcode_char(character))
			{
				break;
			}
		}
		return std::string::npos;
	}

	bool chat_overlay::closes_shortcode_run(const std::string& value, std::size_t anchor)
	{
		if (anchor == 0)
		{
			return false;
		}
		std::size_t scan = anchor;
		while (scan > 0 && rich_text::is_shortcode_char(value[scan - 1]))
		{
			--scan;
		}
		return scan < anchor && scan > 0 && value[scan - 1] == rich_text::emoji_delimiter;
	}

	std::vector<std::size_t> chat_overlay::match_shortcodes(const std::string& query)
	{
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		std::vector<std::size_t> matches;
		for (std::size_t index = 0; index < entries.size(); ++index)
		{
			if (entries[index].shortcode.compare(0, query.size(), query) == 0)
			{
				matches.push_back(index);
			}
		}
		return matches;
	}

	void chat_overlay::update_picker()
	{
		if (!m_input_open)
		{
			close_picker("input_closed");
			return;
		}
		const std::string& value = m_field.get_value();
		const std::size_t caret = m_field.get_caret();

		// the closing colon just landed: the token is one glyph now, and its colon opens nothing
		if (rich_text::emoji_ends_at(value, caret))
		{
			close_picker("converted");
			return;
		}
		const std::size_t anchor = find_picker_anchor(value, caret);
		if (anchor == std::string::npos)
		{
			close_picker("no_colon");
			return;
		}

		const std::string query = value.substr(anchor + 1, caret - anchor - 1);
		// the colon closing an UNAUTHORED ":word:" must not leave the list up for Enter to insert from
		if (query.empty() && closes_shortcode_run(value, anchor))
		{
			close_picker("closing_colon");
			return;
		}
		std::vector<std::size_t> matches = match_shortcodes(query);
		if (matches.empty())
		{
			close_picker("no_match"); // nothing matches: the colon is simply ordinary text
			return;
		}
		show_picker(anchor, query, std::move(matches));
	}

	void chat_overlay::show_picker(std::size_t anchor, const std::string& query,
	                               std::vector<std::size_t>&& matches)
	{
		const bool opening = !m_picker_open;
		const bool query_moved = opening || query != m_picker_query;
		m_picker_open = true;
		m_picker_anchor = anchor;
		m_picker_query = query;
		m_picker_matches = std::move(matches);
		if (query_moved)
		{
			// every keystroke re-filters, so the top match is what Tab/Enter would take
			m_picker_selected = 0;
			m_picker_scroll = 0;
		}
		m_picker_selected =
			std::clamp(m_picker_selected, 0, static_cast<int>(m_picker_matches.size()) - 1);
		const int rows = picker_rows();
		m_picker_scroll = std::clamp(m_picker_scroll, 0,
		                             std::max(0, static_cast<int>(m_picker_matches.size()) - rows));

#ifdef DEF_CLAUDE_TESTING
		if (query_moved)
		{
			journal_record(journal_channel::chat_message, opening ? "picker_open" : "picker_filter",
			               [&](journal_fields& fields)
			{
				fields.add("query", m_picker_query)
					.add("matches", m_picker_matches.size())
					.add("rows", rows)
					.add("selected", m_picker_selected);
			});
		}
#endif
	}

	void chat_overlay::move_picker_selection(int delta)
	{
		if (m_picker_matches.empty())
		{
			return;
		}
		const int last = static_cast<int>(m_picker_matches.size()) - 1;
		m_picker_selected = std::clamp(m_picker_selected + delta, 0, last);
		const int rows = picker_rows();
		if (m_picker_selected < m_picker_scroll)
		{
			m_picker_scroll = m_picker_selected;
		}
		else if (m_picker_selected >= m_picker_scroll + rows)
		{
			m_picker_scroll = m_picker_selected - rows + 1;
		}
	}

	void chat_overlay::insert_picked()
	{
		if (!m_picker_open || m_picker_matches.empty())
		{
			return;
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		const std::size_t index = m_picker_matches[static_cast<std::size_t>(m_picker_selected)];
		if (index >= entries.size())
		{
			close_picker("stale_set");
			return;
		}
		const emoji_store::shortcode_entry& picked = entries[index];
		// the SHORTCODE goes in, not the glyph: it is what the field stores, the byte cap counts and the wire
		// carries. replace_range refuses when that would break the 192-byte budget.
		const bool accepted =
			m_field.replace_range(m_picker_anchor, m_field.get_caret(), wrap_shortcode(picked.shortcode));
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "picker_insert", [&](journal_fields& fields)
		{
			fields.add("shortcode", picked.shortcode)
				.add("codepoint", picked.codepoint)
				.add("accepted", accepted);
		});
#endif
		if (accepted)
		{
			// the COMMIT is a widget activation and clicks like one; opening, filtering and moving stay silent
			m_context.audio.play_ui_click();
		}
		else
		{
			hb::log::debug("chat: ':{}:' would not fit the {}-character line", picked.shortcode,
			               hb::shared::net::chat_text_size);
		}
		close_picker("inserted");
	}

	void chat_overlay::click_picker(int pointer_x, int pointer_y)
	{
		// only the rows band picks: not the panel's scroll track, nor the padding above row zero
		const int offset = pointer_y - m_picker_track.y;
		const int row = m_picker_scroll + offset / m_picker_row_height;
		if (offset >= 0 && offset < m_picker_track.height && pointer_x < m_picker_track.x
		    && row < static_cast<int>(m_picker_matches.size()))
		{
			m_picker_selected = row;
			insert_picked();
		}
	}

	void chat_overlay::scroll_picker(int wheel)
	{
		const int last_row = std::max(0, static_cast<int>(m_picker_matches.size()) - picker_rows());
		m_picker_scroll = std::clamp(m_picker_scroll - wheel * chat_picker_wheel_rows, 0, last_row);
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
		if (m_field.get_caret() != 0)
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
		const std::string& value = m_field.get_value();
		// the backslash is still exactly where it was left, and nothing has moved the caret off it
		const bool armed =
			m_field.get_caret() == 1 && !value.empty() && value.front() == chat_invoker_escape;
		m_escape_pending = false;
		if (armed && is_escapable(typed) && m_field.replace_range(0, 1, std::string_view(&typed, 1)))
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
		if (!m_field.replace_range(0, 0, std::string_view(&typed, 1)))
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
		if (channel_is_sticky(m_channel))
		{
			set_channel(m_channel, "open_sticky");
		}
		else
		{
			set_channel(chat_channel::say, "open");
		}
		m_escape_pending = false;
		close_picker("input_opened");
	}

	void chat_overlay::values_changed()
	{
		m_command_key.clear(); // the next refresh rebuilds the rows with the new values
	}

	void chat_overlay::close_input()
	{
		if (m_on_command_closed)
		{
			m_on_command_closed();
		}
		m_input_open = false;
		m_command_mode = false;
		m_command_from_dialog = false;
		m_command_pending_id = 0; // a closed input waits for nothing; a late reply is stale
		m_command_error.clear();
		m_command_error_value.clear();
		m_field.set_active(false);
		m_field.clear();
		m_channel_clear_presses = 0;
		m_escape_pending = false;
		close_picker("input_closed");
	}

	void chat_overlay::submit()
	{
		// the channel is the LATCH; the invoker was eaten, so the field holds exactly what goes on the wire
		const std::string payload = m_field.get_value();
		if (m_command_mode)
		{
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
			// a pasted leading '/' is still a command: no '/' line ever reaches chat_send
			submit_command(payload.substr(1));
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
		const chat_channel channel = m_channel;
		if (viewer_is_dead())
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
		if (m_cooldown_seconds > 0.0)
		{
			if (announce)
			{
				// the typed text is kept; the refusal is said once per attempt, never a silent drop
				announce_refusal(hb::shared::net::chat_reject::rate_limited);
			}
			return false; // the local rate limit
		}

#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_send", [&](journal_fields& fields)
		{
			fields.add("channel", channel_name(channel)).add("text", payload);
		});
#endif
		if (m_on_send)
		{
			m_on_send(channel, payload);
		}
		remember_sent(sent_line{channel, false, payload});
		m_cooldown_seconds = chat_send_cooldown_seconds;
		return true;
	}

	bool chat_overlay::take_invoker(char typed)
	{
		const channel_invoker* row = find_channel_invoker(typed);
		if (row == nullptr)
		{
			return false;
		}
		set_channel(row->channel, "invoker");
		return true;
	}

	bool chat_overlay::send_typed(const std::string& typed)
	{
		if (typed.empty() || m_command_pending_id != 0)
		{
			return false;
		}
		std::string_view payload = typed;
		if (payload.size() >= 2 && payload.front() == chat_invoker_escape && is_escapable(payload[1]))
		{
			payload.remove_prefix(1); // a leading backslash guards the invoker that follows
		}
		else if (payload.front() == hb::shared::game::chat_command_prefix)
		{
			return send_command_typed(std::string(payload.substr(1)));
		}
		else if (take_invoker(payload.front()))
		{
			payload.remove_prefix(1); // a pasted leading invoker acts like a typed one
			if (payload.empty())
			{
				return true;
			}
		}
		return transmit(std::string(payload), true);
	}

	bool chat_overlay::send_command_typed(const std::string& typed)
	{
		m_command_from_dialog = true;
		m_command_error.clear();
		submit_command(typed);
		if (!m_command_error.empty())
		{
			report_command_error(std::move(m_command_error));
			m_command_error.clear();
			m_command_from_dialog = false;
			return false; // the line stays so it can be corrected
		}
		if (m_command_pending_id == 0)
		{
			m_command_from_dialog = false; // nothing waits on a reply
		}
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
		if (entry == nullptr)
		{
			// unknown (or above this session's role: the server never lists those) is answered here, never sent
			m_command_error = format_command_notice(
				static_cast<std::uint16_t>(hb::shared::net::chat_command_notice::unknown_command), {word.invoker});
			m_command_error_value = m_field.get_value();
			return;
		}
		// the shared parser pre-checks the line; the server re-runs it on what arrives
		std::vector<parsed_argument> parsed;
		const chat_command_parse_result verdict =
			parse_chat_command(std::string(1, chat_command_prefix) + typed, *entry, player_role_level, parsed);
		if (verdict.code != hb::shared::net::chat_command_notice::ok)
		{
			m_command_error = format_command_notice(static_cast<std::uint16_t>(verdict.code), verdict.notice_arguments);
			m_command_error_value = m_field.get_value();
			return; // the typed line is kept so it can be corrected
		}
		std::vector<std::string> args;
		for (const parsed_argument& argument : parsed)
		{
			args.push_back(argument.text);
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
		remember_sent(sent_line{m_channel, true, typed});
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

	bool chat_overlay::command_dropdown_open() const
	{
		// a resolved panel still lists value candidates (HB-0570): the arrows move that selection too
		return m_command_mode && !m_command_rows.empty() && (!m_command_resolved || m_command_values);
	}

	void chat_overlay::apply_line(const sent_line& line)
	{
		close_picker("history");
		set_channel(line.channel, "history");
		m_command_mode = line.command;
		m_field.set_value(line.text); // the caret lands at the end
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
			m_history_draft = sent_line{m_channel, m_command_mode, m_field.get_value()};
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
	                                          const std::vector<std::string>& args)
	{
		const bool waited_on = m_command_pending_id != 0 && request_id == m_command_pending_id;
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_command_reply", [&](journal_fields& fields)
		{
			fields.add("request_id", static_cast<int>(request_id))
				.add("code", static_cast<int>(code))
				.add("matched", waited_on);
		});
#endif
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
		const bool from_dialog = m_command_from_dialog;
		m_command_from_dialog = false;
		if (code == command_code_ok)
		{
			deliver_command_line(code, command_ok_text(args));
			close_input();
			return;
		}
		if (from_dialog)
		{
			report_command_error(format_command_notice(code, args)); // no input line here to hold the reason
			return;
		}
		m_command_error = format_command_notice(code, args);
		m_command_error_value = m_field.get_value(); // the line stays, and so does the reason, until it is edited
	}

	std::string chat_overlay::command_ok_text(const std::vector<std::string>& args) const
	{
		// HB-0479: an ok naming its own loc key (chatcmd.gm.ok.on) reads that text from the cache
		if (!args.empty() && args[0].starts_with(command_key_prefix) && m_resolve_text)
		{
			// HB-0477: the rest of the arguments fill {0}.. of that text (counts, refused group names)
			return fill_command_slots(m_resolve_text(args[0]), std::vector<std::string>(args.begin() + 1, args.end()));
		}
		return format_command_notice(command_code_ok, args);
	}

	std::string chat_overlay::fill_command_slots(const std::string& pattern, const std::vector<std::string>& values)
	{
		std::array<std::string, command_notice_max_args> slot{};
		for (std::size_t i = 0; i < slot.size() && i < values.size(); ++i)
		{
			slot[i] = values[i];
		}
		try
		{
			return std::vformat(pattern, std::make_format_args(slot[0], slot[1], slot[2], slot[3]));
		}
		catch (const std::format_error& failure)
		{
			hb::log::warning("chat: command text '{}' is not a valid format string ({})", pattern, failure.what());
			return pattern;
		}
	}

	std::string chat_overlay::format_command_notice(std::uint16_t code, const std::vector<std::string>& args) const
	{
		// HB-0477: a command_failed carrying a reason says it (a cache key resolves to its text)
		if (code == command_code_failed && !args.empty() && !args[0].empty())
		{
			// HB-0593: the reason's own arguments follow it and fill its {0}.., as an ok's do
			const std::string reason_pattern =
				args[0].starts_with(command_key_prefix) && m_resolve_text ? m_resolve_text(args[0]) : args[0];
			const std::string reason =
				fill_command_slots(reason_pattern, std::vector<std::string>(args.begin() + 1, args.end()));
			return fill_command_slots(std::string(lang::get(id_command_failed_reason)), {reason});
		}
		const std::string id = std::format("{}{}", id_command_notice_prefix, code);
		const std::string pattern(lang::get(id));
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
		try
		{
			return std::vformat(pattern, std::make_format_args(slot[0], slot[1], slot[2], slot[3]));
		}
		catch (const std::format_error& failure)
		{
			hb::log::warning("chat: lang id '{}' is not a valid format string ({})", id, failure.what());
			return pattern;
		}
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

	std::string chat_overlay::resolve_key(const std::string& key) const
	{
		return m_resolve_text ? m_resolve_text(key) : key;
	}

	std::string chat_overlay::command_syntax(const hb::shared::game::chat_command_def& entry) const
	{
		std::string syntax(1, hb::shared::game::chat_command_prefix);
		syntax += entry.invoker;
		for (const auto& param : entry.parameters)
		{
			syntax += param.is_optional ? " [" : " <";
			syntax += resolve_key(param.name_key);
			syntax += param.is_optional ? "]" : ">";
		}
		return syntax;
	}

	void chat_overlay::refresh_command_panel(const chat_faces& face_set)
	{
		const chat_command_defs* held = m_commands ? m_commands() : nullptr;
		const std::size_t held_count = held != nullptr ? held->size() : 0;
		std::string recent_key;
		for (const std::uint16_t id : m_command_recent)
		{
			recent_key += std::format("{},", id);
		}
		const std::string key =
			m_command_mode ? std::format("{}|{}|{}|{}|{}", held_count, m_font_scale, m_layout.log.width, recent_key,
			                             m_field.get_value())
			               : std::string{};
		if (key == m_command_key)
		{
			return;
		}
		m_command_key = key;
		m_command_rows.clear();
		m_command_resolved = false;
		m_command_values = false;
		m_command_optional_fresh = false;
		m_command_selected = 0;
		m_command_scroll = 0;
		m_command_content_height = 0;
		m_command_empty_query.clear();
		m_command_live_error.clear();
		m_command_ghost.clear();
		m_command_none_available = m_command_mode && (held == nullptr || held->empty());
		if (!m_command_mode || held == nullptr || held->empty())
		{
			return;
		}
		const chat_command_word word = chat_command_input::first_word(m_field.get_value());
		// HB-0570: the completion is worked out once per key change, never per frame
		m_command_ghost = chat_command_input::ghost_suffix(*held, m_field.get_value(), &m_value_candidates);
		const hb::shared::game::chat_command_def* entry =
			word.has_argument_space ? chat_command_input::find(*held, word.invoker) : nullptr;
		std::vector<std::pair<command_row, std::string>> built; // a row and its unwrapped description
		if (entry != nullptr)
		{
			// resolved: the command itself (its current argument underlined), then one row per parameter
			m_command_resolved = true;
			command_row head{command_syntax(*entry)};
			const std::size_t current = chat_command_input::argument_index(m_field.get_value(), *entry);
			head.pieces.push_back(
				syntax_piece{std::string(1, hb::shared::game::chat_command_prefix) + entry->invoker, false});
			for (std::size_t i = 0; i < entry->parameters.size(); ++i)
			{
				const auto& param = entry->parameters[i];
				head.pieces.push_back(syntax_piece{
					std::string(param.is_optional ? " [" : " <") + resolve_key(param.name_key) +
						(param.is_optional ? "]" : ">"),
					i == current});
			}
			built.emplace_back(std::move(head), resolve_key(entry->description_key));
			// HB-0570: the values the current parameter offers (choices, items, creatures) for the word typed
			std::vector<chat_value_candidate> values;
			if (const auto query = chat_command_input::value_query(m_field.get_value(), *entry); query.has_value())
			{
				m_command_optional_fresh = query->empty() && entry->parameters[current].is_optional;
				const std::vector<std::string> earlier = chat_command_input::finished_arguments(m_field.get_value());
				values = chat_command_input::value_candidates(entry->parameters[current], &m_value_candidates, *query,
				                                              entry->id, earlier);
			}
			m_command_values = !values.empty();
			for (std::size_t param_index = 0; param_index < entry->parameters.size(); ++param_index)
			{
				const auto& param = entry->parameters[param_index];
				if (m_command_values && param_index != current)
				{
					continue; // the value list takes the room the other parameters' rows would
				}
				std::string syntax = param.is_optional ? "[" : "<";
				syntax += resolve_key(param.name_key);
				syntax += param.is_optional ? "]" : ">";
				built.emplace_back(command_row{std::move(syntax)}, resolve_key(param.description_key));
			}
			for (const chat_value_candidate& value : values)
			{
				command_row row{value.label};
				row.is_value = !value.placeholder; // HB-0593: a status line is shown, never picked
				row.invoker = value.value;
				built.emplace_back(std::move(row), std::string{});
			}
			// the shared parser, live: a bad value or surplus argument is named before Enter (a missing one is not
			// an error until the line is sent)
			std::vector<hb::shared::game::parsed_argument> parsed;
			const auto verdict = hb::shared::game::parse_chat_command(
				std::string(1, hb::shared::game::chat_command_prefix) + m_field.get_value(), *entry,
				hb::shared::game::player_role_level, parsed);
			// a word still being typed that a completion could finish is not wrong yet: the error waits for the
			// token to be finished (a space, or Enter)
			const bool completing = !m_command_ghost.empty();
			if (!completing && (verdict.code == hb::shared::net::chat_command_notice::bad_value ||
			                    verdict.code == hb::shared::net::chat_command_notice::too_many_arguments))
			{
				m_last_command_invoker = word.invoker;
				m_command_live_error = format_command_notice(static_cast<std::uint16_t>(verdict.code),
				                                             verdict.notice_arguments);
			}
		}
		else
		{
			// the palette: every command the session can use (fuzzy over the invoker AND its description). An empty
			// query lists recents first, then the categories; a query ranks by match instead of grouping.
			struct candidate
			{
				const hb::shared::game::chat_command_def* def = nullptr;
				std::string description;
				int score = 0;
			};
			std::vector<candidate> matches;
			for (const auto& def : *held)
			{
				std::string description = resolve_key(def.description_key);
				const int score = chat_command_input::match_score(word.invoker, def.invoker, description);
				if (score >= 0)
				{
					matches.push_back(candidate{&def, std::move(description), score});
				}
			}
			const auto add_command = [&](const candidate& match)
			{
				command_row row{command_syntax(*match.def)};
				row.invoker = match.def->invoker;
				built.emplace_back(std::move(row), match.description);
			};
			const auto add_header = [&](std::string_view lang_id)
			{
				command_row row{std::string(lang::get(lang_id))};
				row.header = true;
				built.emplace_back(std::move(row), std::string{});
			};
			if (word.invoker.empty())
			{
				std::vector<bool> used(matches.size(), false);
				bool recent_header = false;
				for (const std::uint16_t id : m_command_recent)
				{
					for (std::size_t i = 0; i < matches.size(); ++i)
					{
						if (!used[i] && matches[i].def->id == id)
						{
							if (!recent_header)
							{
								add_header(id_command_recent);
								recent_header = true;
							}
							add_command(matches[i]);
							used[i] = true;
						}
					}
				}
				for (std::size_t category = 0; category < command_category_keys.size(); ++category)
				{
					bool header_done = false;
					for (std::size_t i = 0; i < matches.size(); ++i)
					{
						if (!used[i] && static_cast<std::size_t>(matches[i].def->category) == category)
						{
							if (!header_done)
							{
								add_header(command_category_keys[category]);
								header_done = true;
							}
							add_command(matches[i]);
							used[i] = true;
						}
					}
				}
				for (std::size_t i = 0; i < matches.size(); ++i)
				{
					if (!used[i])
					{
						add_command(matches[i]); // a category this client does not know yet: listed, ungrouped
					}
				}
			}
			else
			{
				std::stable_sort(matches.begin(), matches.end(),
				                 [](const candidate& a, const candidate& b) { return a.score > b.score; });
				for (const candidate& match : matches)
				{
					add_command(match);
				}
				if (matches.empty())
				{
					m_command_empty_query = word.invoker;
				}
			}
		}
		// the description wraps under the syntax in the smaller chip face, clear of the scrollbar
		const int wrap_width = std::max(1, m_layout.log.width - chat_picker_pad_left - command_description_indent
		                                       - scroll_track_width() - chat_picker_bar_inset * 2);
		const int syntax_height = face_set.body.get_line_height();
		bool first_pickable = true;
		for (auto& [row, description] : built)
		{
			if (!description.empty())
			{
				// server content from the commands cache: never parsed, but a ":shortcode:" still draws its glyph
				row.description =
					rich_text::layout(rich_text::parse(description, {}, rich_text::emoji_only_syntax),
					                  rich_text::faces{face_set.chip, nullptr, nullptr, &face_set.emoji}, wrap_width);
			}
			row.top = m_command_content_height;
			row.height = command_row_pad_y * 2 + syntax_height
			             + row.description.height;
			if (!row.header && first_pickable && (!m_command_resolved || row.is_value))
			{
				m_command_selected = static_cast<int>(m_command_rows.size());
				first_pickable = false;
			}
			m_command_content_height += row.height;
			m_command_rows.push_back(std::move(row));
		}
	}

	int chat_overlay::command_view_height() const
	{
		// the emoji list's height is the ceiling; a shorter list shrinks the panel to fit
		return std::min(m_command_content_height, chat_picker_visible_rows * m_picker_row_height);
	}

	void chat_overlay::reveal_command_row(int index)
	{
		const command_row& row = m_command_rows[static_cast<std::size_t>(index)];
		const int view = command_view_height();
		if (row.top < m_command_scroll)
		{
			m_command_scroll = row.top;
		}
		else if (row.top + row.height > m_command_scroll + view)
		{
			m_command_scroll = row.top + row.height - view;
		}
		m_command_scroll = std::clamp(m_command_scroll, 0, std::max(0, m_command_content_height - view));
	}

	void chat_overlay::scroll_command_panel(int wheel)
	{
		const int last = std::max(0, m_command_content_height - command_view_height());
		m_command_scroll = std::clamp(m_command_scroll - wheel * command_wheel_pixels, 0, last);
	}

	bool chat_overlay::command_row_pickable(std::size_t index) const
	{
		const command_row& row = m_command_rows[index];
		return !row.header && (!m_command_resolved || row.is_value);
	}

	bool chat_overlay::handle_command_key(key_code key)
	{
		if ((m_command_resolved && !m_command_values) || m_command_rows.empty())
		{
			return false;
		}
		const int last = static_cast<int>(m_command_rows.size()) - 1;
		// a category header is never the pick: the arrows step over it
		const auto step = [&](int direction)
		{
			int next = m_command_selected + direction;
			while (next >= 0 && next <= last && !command_row_pickable(static_cast<std::size_t>(next)))
			{
				next += direction;
			}
			if (next >= 0 && next <= last)
			{
				m_command_selected = next;
			}
			reveal_command_row(m_command_selected);
		};
		switch (key)
		{
		case key_code::up:
			step(-1);
			return true;
		case key_code::down:
			step(1);
			return true;
		case key_code::tab:
		case key_code::enter:
		{
			// Enter on a listed match inserts it, never sends (HB-0494); a resolved panel lets Enter send, except
			// while it lists values for a word that is not yet one of them (HB-0570)
			if (!command_row_pickable(static_cast<std::size_t>(m_command_selected)))
			{
				return false; // HB-0593: only status rows listed - nothing to insert, so Enter sends the line
			}
			if (key == key_code::enter && m_command_optional_fresh)
			{
				return false; // HB-0593: no word typed for an optional parameter: Enter sends, Tab still inserts
			}
			const command_row& pick = m_command_rows[static_cast<std::size_t>(m_command_selected)];
			if (pick.is_value && key == key_code::enter)
			{
				const std::string& text = m_field.get_value();
				const std::string_view word = std::string_view(text).substr(text.rfind(' ') + 1);
				if (word.size() == pick.invoker.size() &&
				    word_prefixes_value(word, pick.invoker))
				{
					return false; // the value is already typed in full: Enter sends
				}
			}
			insert_command_row(m_command_selected);
			return true;
		}
		default:
			return false;
		}
	}

	void chat_overlay::insert_command_row(int index)
	{
		if (m_command_pending_id != 0)
		{
			return; // the line is frozen while its command waits
		}
		if (m_command_rows[static_cast<std::size_t>(index)].is_value)
		{
			insert_command_value(index);
			return;
		}
		// only the command word: the space resolves it, so the panel turns to its parameters and stays up
		m_field.set_value(m_command_rows[static_cast<std::size_t>(index)].invoker + " ");
		refresh_command_panel(faces());
	}

	void chat_overlay::insert_command_value(int index)
	{
		const std::string text = m_field.get_value();
		const std::string head = text.substr(0, text.rfind(' ') + 1);
		m_field.set_value(head + m_command_rows[static_cast<std::size_t>(index)].invoker + " ");
		refresh_command_panel(faces());
	}

	int chat_overlay::command_row_at(int pointer_x, int pointer_y) const
	{
		if ((m_command_resolved && !m_command_values) || m_command_panel.width <= 0 ||
		    !m_command_panel.contains(pointer_x, pointer_y))
		{
			return -1;
		}
		const int along = pointer_y - (m_command_panel.y + chat_picker_pad_y) + m_command_scroll;
		for (std::size_t index = 0; index < m_command_rows.size(); ++index)
		{
			const command_row& row = m_command_rows[index];
			if (along >= row.top && along < row.top + row.height)
			{
				return command_row_pickable(index) ? static_cast<int>(index) : -1;
			}
		}
		return -1;
	}

	rect chat_overlay::draw_dropdown_frame(renderer& target, int content_height, int top_offset) const
	{
		// the panel SHRINKS to fit its rows: two matches is a two-row panel, not six rows of empty. It hangs from
		// the input line with no gap - square where it meets the hairline, rounded below (HB-0494)
		const rect panel{m_layout.log.x, m_layout.input.y + m_input_height + chat_input_underline_height + top_offset,
		                 m_layout.log.width, content_height + chat_picker_pad_y * 2};
		fill_rounded_rect(target, panel, ui_corner_radius_tooltip, ui_colors::chat_picker_fill, rounded_corners::bottom);
		stroke_rounded_rect_crisp(target, panel, ui_corner_radius_tooltip, ui_colors::chat_picker_border, kit_border_px,
		                          rounded_corners::bottom);
		return panel;
	}

	void chat_overlay::draw_dropdown_selection(renderer& target, const rect& panel, int row_y, int row_height) const
	{
		target.fill_rect(rect{panel.x + chat_picker_row_inset, row_y, panel.width - chat_picker_row_inset * 2,
		                      row_height},
		                 ui_colors::chat_picker_selection);
	}

	std::string chat_overlay::command_strip_text() const
	{
		if (m_command_pending_id != 0)
		{
			return std::string(lang::get(id_command_sending));
		}
		if (!m_command_error.empty() && m_command_error_value == m_field.get_value())
		{
			return m_command_error;
		}
		return m_command_live_error;
	}

#ifdef DEF_CLAUDE_TESTING
	void chat_overlay::agent_widgets(std::vector<agent_widget>& out) const
	{
		if (!m_input_open)
		{
			return; // no input line drawn: nothing to report
		}
		// the chat block draws scaled about its anchor, so its rects go forward to the logical space
		const auto to_screen = [this](const rect& area)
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
		if (!m_command_mode)
		{
			return;
		}
		add_widget_value(out, "chat.command.hint", widget_kind::button, {}, to_screen(m_command_strip),
		                 command_strip_text(), false);
		add_widget_value(out, "chat.command.ghost", widget_kind::button, {}, to_screen(m_layout.field), command_ghost(),
		                 false);
		if (m_command_none_available)
		{
			add_widget(out, "chat.command.empty", widget_kind::button, lang::get(id_command_none_available),
			           to_screen(m_command_panel), false);
		}
		else if (!m_command_empty_query.empty())
		{
			add_widget_value(out, "chat.command.empty", widget_kind::button, lang::get(id_command_none_match),
			                 to_screen(m_command_panel), m_command_empty_query, false);
		}
		const int view = command_view_height();
		for (std::size_t index = 0; index < m_command_rows.size(); ++index)
		{
			const command_row& row = m_command_rows[index];
			const rect area{m_command_panel.x, m_command_panel.y + chat_picker_pad_y + row.top - m_command_scroll,
			                m_command_panel.width, row.height};
			const bool in_view = area.y + area.height > m_command_panel.y + chat_picker_pad_y &&
			                     area.y < m_command_panel.y + chat_picker_pad_y + view;
			const std::string id = std::format("chat.command.{}{}", row.header ? "header" : "row", index);
			add_widget_value(out, id, widget_kind::list_item, row.syntax, to_screen(area),
			                 (!m_command_resolved || m_command_values) && static_cast<int>(index) == m_command_selected
			                     ? "selected" : "",
			                 command_row_pickable(index) && !pending);
			out.back().visible = in_view;
		}
	}
#endif

	int chat_overlay::draw_command_strip(renderer& target, const chat_faces& face_set)
	{
		const std::string text = command_strip_text();
		m_command_strip = rect{};
		if (text.empty())
		{
			return 0;
		}
		const int line = face_set.body.get_line_height();
		const rect strip = draw_dropdown_frame(target, line);
		m_command_strip = strip;
		const color ink = m_command_pending_id != 0 ? ui_colors::gold_label : ui_colors::requirement_unmet;
		face_set.body.draw_text_shadowed(target, text, strip.x + chat_picker_pad_left, strip.y + chat_picker_pad_y, ink,
		                                 ui_colors::text_shadow);
		return strip.height;
	}

	bool chat_overlay::word_prefixes_value(std::string_view word, std::string_view value)
	{
		return word.size() <= value.size() &&
		       std::equal(word.begin(), word.end(), value.begin(), [](char a, char b)
		                  { return std::tolower(static_cast<unsigned char>(a)) ==
		                           std::tolower(static_cast<unsigned char>(b)); });
	}

	std::string chat_overlay::command_ghost() const
	{
		const chat_command_defs* held = m_commands ? m_commands() : nullptr;
		if (!m_command_mode || held == nullptr || m_command_pending_id != 0 ||
		    m_field.get_caret() != m_field.get_value().size())
		{
			return {};
		}
		if (m_command_values && m_command_selected >= 0 &&
		    m_command_selected < static_cast<int>(m_command_rows.size()) &&
		    m_command_rows[static_cast<std::size_t>(m_command_selected)].is_value)
		{
			// the ghost is the highlighted row's remainder, so Tab inserts what is shown; no ghost unless it extends the word
			const std::string& value = m_command_rows[static_cast<std::size_t>(m_command_selected)].invoker;
			const std::string& text = m_field.get_value();
			const std::string_view word = std::string_view(text).substr(text.rfind(' ') + 1);
			if (value.size() > word.size() &&
			    word_prefixes_value(word, value))
			{
				return value.substr(word.size());
			}
			return {};
		}
		return m_command_ghost;
	}

	void chat_overlay::draw_command_panel(renderer& target, const chat_faces& face_set)
	{
		// the emoji list owns the dropdown while it is up
		if (!m_input_open || !m_command_mode || m_picker_open)
		{
			m_command_panel = rect{};
			return;
		}
		const int strip_height = draw_command_strip(target, face_set);
		if (m_command_rows.empty())
		{
			m_command_panel = rect{};
			if (m_command_none_available)
			{
				// a session with no commands at all: say so rather than show nothing (Backspace / Esc behave as usual)
				const rect empty = draw_dropdown_frame(target, face_set.body.get_line_height(), strip_height);
				face_set.body.draw_text_shadowed(target, lang::get(id_command_none_available),
				                                 empty.x + chat_picker_pad_left, empty.y + chat_picker_pad_y,
				                                 ui_colors::panel_body, ui_colors::text_shadow);
				return;
			}
			if (!m_command_empty_query.empty())
			{
				// "No commands match" and what was searched for
				const int line = face_set.body.get_line_height();
				const rect empty = draw_dropdown_frame(target, line, strip_height);
				const std::string label(lang::get(id_command_none_match));
				const int text_x = empty.x + chat_picker_pad_left;
				const int text_y = empty.y + chat_picker_pad_y;
				face_set.body.draw_text_shadowed(target, label, text_x, text_y, ui_colors::panel_body,
				                                 ui_colors::text_shadow);
				face_set.body.draw_text_shadowed(target, m_command_empty_query,
				                                 text_x + face_set.body.measure_text(label) + chat_picker_pad_left, text_y,
				                                 ui_colors::gold_title, ui_colors::text_shadow);
			}
			return;
		}
		const int view = command_view_height();
		m_command_panel = draw_dropdown_frame(target, view, strip_height);
		const rect track = dropdown_track(m_command_panel, view);
		const rect content{m_command_panel.x, m_command_panel.y + chat_picker_pad_y, m_command_panel.width, view};
		const int syntax_x = m_command_panel.x + chat_picker_pad_left;
		const int body_line = face_set.body.get_line_height();
		target.push_clip(content);
		for (std::size_t index = 0; index < m_command_rows.size(); ++index)
		{
			const command_row& row = m_command_rows[index];
			const int row_y = content.y + row.top - m_command_scroll;
			if (row_y + row.height <= content.y || row_y >= content.y + content.height)
			{
				continue; // scrolled out of the view
			}
			const int text_y = row_y + command_row_pad_y;
			if (row.header)
			{
				// a category header: gold, in the smaller face, never highlighted
				face_set.chip.draw_text_shadowed(target, row.syntax, syntax_x, text_y, ui_colors::gold_label,
				                                 ui_colors::text_shadow);
				continue;
			}
			// a match list highlights the pick; a resolved list, the command over its parameters
			const bool highlighted = m_command_values ? static_cast<int>(index) == m_command_selected
			                         : m_command_resolved ? index == 0
			                                              : static_cast<int>(index) == m_command_selected;
			if (highlighted)
			{
				draw_dropdown_selection(target, m_command_panel, row_y, row.height);
			}
			const color syntax_ink = highlighted ? ui_colors::gold_title : ui_colors::panel_body;
			if (row.pieces.empty())
			{
				face_set.body.draw_text_shadowed(target, row.syntax, syntax_x, text_y, syntax_ink, ui_colors::text_shadow);
				if (row.is_value && row.invoker != row.syntax)
				{
					// the inserted internal name, beside the localized one
					face_set.chip.draw_text_shadowed(target, row.invoker,
					                                 syntax_x + face_set.body.measure_text(row.syntax) +
					                                     command_description_indent,
					                                 text_y, ui_colors::chat_notice, ui_colors::text_shadow);
				}
			}
			else
			{
				// the resolved command's syntax: the argument under the caret is underlined
				int piece_x = syntax_x;
				for (const syntax_piece& piece : row.pieces)
				{
					face_set.body.draw_text_shadowed(target, piece.text, piece_x, text_y, syntax_ink,
					                                 ui_colors::text_shadow);
					const int piece_w = face_set.body.measure_text(piece.text);
					if (piece.current)
					{
						// the leading space of " <name>" is not underlined
						const int lead = piece.text.starts_with(' ') ? face_set.body.measure_text(" ") : 0;
						target.fill_rect(rect{piece_x + lead, text_y + body_line - command_underline_px,
						                      piece_w - lead, command_underline_px},
						                 ui_colors::gold_title);
					}
					piece_x += piece_w;
				}
			}
			rich_text::draw(target, row.description, rich_text::faces{face_set.chip, nullptr, nullptr, &face_set.emoji},
			                syntax_x + command_description_indent, row.description.wrap_width,
			                static_cast<float>(text_y + body_line), rich_text::align::left, ui_colors::chat_notice,
			                ui_colors::text_shadow, 1.0);
		}
		target.pop_clip();
		draw_dropdown_scrollbar(target, track, view, m_command_content_height, m_command_scroll);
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
		m_hidden_by_dialog = hidden;
		if (hidden)
		{
			// no input, hover or drag survives the hide: the dialog owns the pointer now
			if (m_input_open)
			{
				close_input();
			}
			m_hovered = false;
			m_dragging_scrubber = false;
			m_resize.end();
			m_pill.clear_pointer();
		}
	}

	bool chat_overlay::handle_event(const event& incoming)
	{
		if (yielding())
		{
			return false; // hidden, fading out or fading in: clicks go through to the world and the dialog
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

		if (incoming.type == event_type::key_down)
		{
			return handle_input_key(incoming);
		}
		if (incoming.type == event_type::text_input)
		{
			return handle_input_text(incoming);
		}
		// HB-0494: a click on a listed command inserts it, as Tab does; hovering one highlights it
		const int hovered_row = command_row_at(pointer_x, pointer_y);
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left && hovered_row >= 0)
		{
			insert_command_row(hovered_row);
			return true;
		}
		if (incoming.type == event_type::mouse_move && hovered_row >= 0)
		{
			m_command_selected = hovered_row;
		}
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left
		    && handle_input_press(pointer_x, pointer_y))
		{
			return true;
		}
		if (m_picker_open && incoming.type == event_type::mouse_wheel && m_picker_panel.width > 0
		    && m_picker_panel.contains(pointer_x, pointer_y))
		{
			scroll_picker(incoming.wheel);
			return true;
		}
		if (incoming.type == event_type::mouse_wheel && m_command_panel.width > 0
		    && m_command_panel.contains(pointer_x, pointer_y))
		{
			scroll_command_panel(incoming.wheel);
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
		// the picker takes its keys first: while it is up, Enter inserts and Escape only closes the list
		if (m_picker_open && handle_picker_key(incoming.key))
		{
			return true;
		}
		// HB-0495: Up/Down recall sent lines unless the dropdown is listing matches; once cycling has begun the
		// arrows stay with it (a recalled command re-opens its hint) until a character is typed
		const bool arrow = incoming.key == key_code::up || incoming.key == key_code::down;
		if (arrow && (m_history_cursor >= 0 || !command_dropdown_open()))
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
			if (const std::string ghost = command_ghost(); !ghost.empty())
			{
				m_field.replace_range(m_field.get_value().size(), m_field.get_value().size(), ghost);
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
		if (incoming.key == key_code::backspace && m_field.get_value().empty())
		{
			press_empty_backspace(incoming.repeat);
			return true;
		}
		// anything else ends an armed clear: the two presses have to be CONSECUTIVE
		m_channel_clear_presses = 0;
		m_field.handle_event(incoming);
		update_picker();
		return true; // every other key too, so the world's letter hotkeys cannot fire mid-sentence
	}

	bool chat_overlay::handle_picker_key(key_code key)
	{
		switch (key)
		{
		case key_code::escape:
			close_picker("escape");
			return true;
		case key_code::up:
			move_picker_selection(-1);
			return true;
		case key_code::down:
			move_picker_selection(1);
			return true;
		case key_code::tab:
		case key_code::enter:
			insert_picked();
			return true;
		default:
			return false;
		}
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
		// with no text left, what backspace clears is the CHANNEL, and only on discrete presses
		if (m_channel != chat_channel::faction)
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
		if (incoming.text.size() == 1 && handle_invoker_text(incoming.text.front()))
		{
			return true;
		}
		// whatever fell through ends a pending escape, and re-fills the line past an armed clear
		m_escape_pending = false;
		m_channel_clear_presses = 0;
		m_field.handle_event(incoming);
		update_picker(); // a ':' opens the list, a shortcode character filters it, a closing ':' converts
		return true;
	}

	bool chat_overlay::handle_input_press(int pointer_x, int pointer_y)
	{
		if (m_picker_open && m_picker_panel.width > 0 && m_picker_panel.contains(pointer_x, pointer_y))
		{
			click_picker(pointer_x, pointer_y);
			return true;
		}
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
		for (chat_line& line : m_lines)
		{
			line.age_seconds += step_seconds;
		}
		m_cooldown_seconds = std::max(0.0, m_cooldown_seconds - step_seconds);
		m_refusal_quiet_seconds = std::max(0.0, m_refusal_quiet_seconds - step_seconds);
		if (m_history_dirty)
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
		const bool in_use = m_hovered || m_input_open || m_scroll > 0;
		m_since_interaction = in_use ? 0.0 : m_since_interaction + step_seconds;
		update_fades(step_seconds, scrollable);
	}

	void chat_overlay::update_hover(int pointer_x, int pointer_y)
	{
		m_hovered = m_layout.log.contains(pointer_x, pointer_y);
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
		const bool backs_text = m_input_open || (has_live_text() && !m_casting);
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

	int chat_overlay::scrubber_height(int track_height, int visible_rows, int total_rows)
	{
		return std::max(chat_scroll_min_scrubber,
		                static_cast<int>(std::lround(static_cast<double>(track_height)
		                                             * static_cast<double>(visible_rows)
		                                             / static_cast<double>(std::max(1, total_rows)))));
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
		target.fill_rect(rect{area.x, area.y, hold, area.height},
		                 with_alpha(ui_colors::chat_scrim, scaled_alpha(ui_colors::chat_scrim.a, strength)));

		const int ramp = area.width - hold;
		if (ramp <= 0)
		{
			return;
		}
		for (int step = 0; step < chat_scrim_steps; ++step)
		{
			const int left = area.x + hold + ramp * step / chat_scrim_steps;
			const int right = area.x + hold + ramp * (step + 1) / chat_scrim_steps;
			if (right <= left)
			{
				continue;
			}
			const double falloff = 1.0 - static_cast<double>(step) / static_cast<double>(chat_scrim_steps);
			target.fill_rect(rect{left, area.y, right - left, area.height},
			                 with_alpha(ui_colors::chat_scrim,
			                            scaled_alpha(ui_colors::chat_scrim.a, strength * falloff)));
		}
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
			const color ink = with_alpha(
				ui_colors::chat_line_ink(line.notice, line.own, line.channel == line_channel::faction), ink_alpha);
			const color shade = with_alpha(ui_colors::text_shadow, ink_alpha);
			// only a message's FIRST row may touch the left edge (the hanging-indent security rule)
			int row_x = m_layout.text.x + (row.row == 0 ? 0 : chat_hanging_indent);
			const int row_y = m_layout.log.y + m_layout.log.height - (last - index) * m_line_pitch;
			if (row.row == 0 && line.gm_tag_width > 0 && m_gm_tag != nullptr)
			{
				// HB-0479: a share of the text height, centred on it, plain alpha (no blend), before the name
				const int tag_height = gm_tag_height(body.get_line_height());
				m_gm_tag->draw_chat(target, row_x, row_y + row_text_offset + (body.get_line_height() - tag_height) / 2,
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
		const int scrubber_h = scrubber_height(m_layout.track.height, m_layout.visible_rows, total);
		const int travel = std::max(0, m_layout.track.height - scrubber_h);
		const int from_top = scrollable - m_scroll; // 0 = the oldest row is at the top of the view
		const int scrubber_y = m_layout.track.y
		                       + static_cast<int>(std::lround(static_cast<double>(travel)
		                                                      * static_cast<double>(from_top)
		                                                      / static_cast<double>(scrollable)));
		target.fill_rect(rect{m_layout.track.x + m_layout.scroll_clear, scrubber_y,
		                      m_layout.scrubber_width, scrubber_h},
		                 with_alpha(ui_colors::chat_scroll_scrubber,
		                            scaled_alpha(ui_colors::chat_scroll_scrubber.a, bar_alpha)));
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
		draw_resize_grip(target, m_layout.grip, with_alpha(base, scaled_alpha(base.a, grip_alpha)),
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
			// split the PATTERN at its placeholder, so where the gold count sits is the translator's call
			const std::string pattern(lang::get(id_return_pill));
			const std::size_t slot = pattern.find(lang_placeholder);
			if (slot == std::string::npos)
			{
				m_pill.set_text(pattern, {}, {});
			}
			else
			{
				m_pill.set_text(pattern.substr(0, slot), std::format("{}", m_unseen),
				                pattern.substr(slot + lang_placeholder.size()));
			}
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
		if (!m_input_open)
		{
			return;
		}
		font& body = face_set.body;
		draw_channel_chip(target, face_set.chip, current_chip());

		const int text_y = m_layout.input.y + (m_input_height - body.get_line_height()) / 2;

		// an armed channel clear says so in the empty field, gone the moment anything is typed
		if (m_channel_clear_presses > 0 && m_field.get_value().empty())
		{
			body.draw_text_shadowed(target, lang::get(id_clear_hint),
			                        m_layout.field.x + chat_input_hint_inset, text_y,
			                        ui_colors::chat_chip_blocked, ui_colors::text_shadow);
		}

		// the field's ink follows the channel, so the line reads as where it will land before it is sent
		m_field.set_chromeless(true, m_channel == chat_channel::faction ? ui_colors::chat_faction_own
		                                                                : ui_colors::chat_say);
		m_field.render(target);
		// HB-0529: the completion of the word being typed, grey after the caret (Tab takes it)
		if (const std::string ghost = command_ghost(); !ghost.empty())
		{
			body.draw_text_shadowed(target, ghost,
			                        m_layout.field.x + text_box::text_pad_x + body.measure_text(m_field.get_value()),
			                        text_y, with_alpha(ui_colors::chat_say, ghost_alpha), ui_colors::text_shadow);
		}

		// the gold hairline under the whole block, dimmed while the local send cooldown runs
		const std::uint8_t line_alpha = m_cooldown_seconds > 0.0 ? chat_input_cooling_alpha
		                                                         : ui_colors::gold_label.a;
		target.fill_rect(rect{m_layout.input.x, m_layout.input.y + m_input_height, m_layout.input.width,
		                      chat_input_underline_height},
		                 with_alpha(ui_colors::gold_label, line_alpha));
	}

	void chat_overlay::draw_picker(renderer& target, const chat_faces& face_set)
	{
		const int rows = picker_rows();
		if (!m_picker_open || rows <= 0)
		{
			m_picker_panel = rect{};
			return;
		}
		m_picker_panel = draw_dropdown_frame(target, rows * m_picker_row_height);

		m_picker_track = dropdown_track(m_picker_panel, rows * m_picker_row_height);

		target.push_clip(m_picker_panel);
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		for (int row = 0; row < rows; ++row)
		{
			const int match = m_picker_scroll + row;
			if (match < 0 || match >= static_cast<int>(m_picker_matches.size()))
			{
				continue;
			}
			const std::size_t index = m_picker_matches[static_cast<std::size_t>(match)];
			if (index >= entries.size())
			{
				continue;
			}
			const emoji_store::shortcode_entry& listed = entries[index];
			draw_picker_row(target, face_set, listed.shortcode, listed.codepoint,
			                m_picker_track.y + row * m_picker_row_height, match == m_picker_selected);
		}
		target.pop_clip();
		draw_picker_scrollbar(target, rows);
	}

	void chat_overlay::draw_picker_row(renderer& target, const chat_faces& face_set, const std::string& shortcode,
	                                   int codepoint, int row_y, bool selected) const
	{
		if (selected)
		{
			draw_dropdown_selection(target, m_picker_panel, row_y, m_picker_row_height);
		}
		const int emoji_offset = (m_picker_row_height - face_set.emoji.get_line_height()) / 2;
		const int label_offset = (m_picker_row_height - face_set.body.get_line_height()) / 2;
		// the glyph is centred in a fixed column; emoji are variable-width, so measured x left labels ragged
		const int column_x = m_picker_panel.x + chat_picker_pad_left;
		const int glyph_x = column_x + (chat_picker_glyph_column - face_set.emoji.measure_emoji(codepoint)) / 2;
		face_set.emoji.draw_emoji(target, codepoint, glyph_x, row_y + emoji_offset);
		// the matched PREFIX is gold, so the eye tracks how far the typing has narrowed the list
		const std::string prefix = std::string(1, rich_text::emoji_delimiter)
		                           + shortcode.substr(0, m_picker_query.size());
		const std::string rest = shortcode.substr(m_picker_query.size()) + rich_text::emoji_delimiter;
		const int label_x = column_x + chat_picker_glyph_column + chat_picker_glyph_gap;
		face_set.body.draw_text_shadowed(target, prefix, label_x, row_y + label_offset, ui_colors::gold_title,
		                                 ui_colors::text_shadow);
		face_set.body.draw_text_shadowed(target, rest, label_x + face_set.body.measure_text(prefix),
		                                 row_y + label_offset, ui_colors::panel_body, ui_colors::text_shadow);
	}

	void chat_overlay::draw_picker_scrollbar(renderer& target, int rows) const
	{
		draw_dropdown_scrollbar(target, m_picker_track, rows, static_cast<int>(m_picker_matches.size()), m_picker_scroll);
	}

	rect chat_overlay::dropdown_track(const rect& panel, int height) const
	{
		const int track_width = scroll_track_width();
		return rect{panel.x + panel.width - track_width - chat_picker_bar_inset, panel.y + chat_picker_pad_y,
		            track_width, height};
	}

	void chat_overlay::draw_dropdown_scrollbar(renderer& target, const rect& track, int visible, int total,
	                                           int offset) const
	{
		// a faint track and a GOLD scrubber, always visible: the panel is transient, so "more below" must
		// read the moment it opens
		target.fill_rect(track, ui_colors::chat_picker_scroll_track);
		const int scrubber_h = scrubber_height(track.height, visible, total);
		const int travel = std::max(0, track.height - scrubber_h);
		const int scrollable = std::max(0, total - visible);
		const int scrubber_y =
			track.y + (scrollable > 0 ? static_cast<int>(std::lround(static_cast<double>(travel)
			                                                         * static_cast<double>(offset)
			                                                         / static_cast<double>(scrollable)))
			                          : 0);
		target.fill_rect(rect{track.x + m_layout.scroll_clear, scrubber_y, m_layout.scrubber_width,
		                      std::min(scrubber_h, track.height)},
		                 ui_colors::chat_picker_scroll_scrubber);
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
		if (!m_input_open)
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
		if (m_input_open)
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
		draw_command_panel(target, face_set); // HB-0479: the same dropdown, for commands

		if (scaled)
		{
			target.pop_scale();
		}
	}

} // namespace hb::client
