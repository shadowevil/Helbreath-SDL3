#include "chat_overlay.h"

#include "content_box.h" // fill_rounded_rect / stroke_rounded_rect - the pill and the picker panel
#include "emoji_store.h"
#include "emoji_text.h"
#include "font.h"
#include "font_cache.h"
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
#include <cmath>
#include <format>
#include <span>
#include <utility>

namespace hb::client
{
	namespace
	{

		using hb::shared::game::faction;
		using hb::shared::net::chat_channel;

		// lang.json ids. The bracket punctuation and the side words are CLIENT-authored UI strings; the
		// player name and the message text inside them are server-authored content and stay raw.
		constexpr std::string_view id_tag_side = "chat.tag.side";
		constexpr std::string_view id_tag_speaker = "chat.tag.speaker";
		// The side words are the EXISTING world.faction ids, the shared enum-code labels the hover nameplate's
		// faction line is built from (in_game_screen.cpp, faction_label). Chat mints no chat.side.* pair of its
		// own: they are the same two words, and two keys for one label is two places to translate and one more
		// thing that can drift - a "[Aresden]" tag disagreeing with the nameplate over the same character's side.
		constexpr std::string_view id_side_aresden = "world.faction.aresden";
		constexpr std::string_view id_side_elvine = "world.faction.elvine";
		constexpr std::string_view id_chip_say = "chat.chip.say";
		constexpr std::string_view id_chip_faction = "chat.chip.faction";
		constexpr std::string_view id_chip_blocked = "chat.chip.faction_blocked";
		constexpr std::string_view id_chip_dead = "chat.chip.dead";
		constexpr std::string_view id_clear_hint = "chat.input.clear_channel";
		constexpr std::string_view id_return_pill = "chat.log.return";

		// One line per chat_reject reason. EVERY reason gets one, including the ones the client already refuses
		// locally: those are precisely the arrivals that mean the two sides have drifted, and a reason with no
		// string would be the silent failure this notice exists to end. An unrecognised byte falls to
		// id_reject_unknown, which is what a reason added on the server before the client knows about it looks
		// like on screen.
		constexpr std::string_view id_reject_rate_limited = "chat.rejected.rate_limited";
		constexpr std::string_view id_reject_dead = "chat.rejected.dead";
		constexpr std::string_view id_reject_no_faction = "chat.rejected.no_faction";
		constexpr std::string_view id_reject_too_long = "chat.rejected.too_long";
		constexpr std::string_view id_reject_empty = "chat.rejected.empty";
		constexpr std::string_view id_reject_not_printable = "chat.rejected.not_printable";
		constexpr std::string_view id_reject_bad_channel = "chat.rejected.bad_channel";
		constexpr std::string_view id_reject_unknown = "chat.rejected.unknown";
		// Appended to a notice once a SECOND refusal with the same reason has folded into it, so a throttled
		// burst reads as one line that says how many were dropped rather than three identical ones.
		constexpr std::string_view id_reject_repeat = "chat.rejected.repeat";
		// ...and the count at which that suffix starts being drawn: one refusal is just the notice.
		constexpr int chat_notice_first_repeat = 2;

		// The placeholder a lang.json line substitutes a value into. The pill splits its pattern here so the
		// COUNT can be drawn in its own colour without the client deciding where in the sentence it goes.
		constexpr std::string_view lang_placeholder = "{}";

		// Below this the scale scope is not pushed at all, so the default 100% frame is exactly the frame
		// phases 3-5 produced - no pivot, no rounding, nothing to regress.
		constexpr float chat_scale_epsilon = 0.001f;
		// Guards the divisions that pull a pointer position back through the scale scope.
		constexpr float chat_min_scale = 0.01f;

		// The lang.json line for one refusal reason. The switch has NO default that swallows an unknown value:
		// every named reason is listed, so adding one to the protocol makes this fail to compile rather than
		// quietly render nothing, and a byte outside the enum still lands on the unknown line below.
		[[nodiscard]] std::string_view reject_word(hb::shared::net::chat_reject reason)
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

		// The bracket tag for a speaker's side. Empty for anything that is not one of the two towns - a
		// traveler cannot speak on a faction channel, so a line tagged with one is not a case that exists.
		[[nodiscard]] std::string_view side_word(faction side)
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

		// One lang.json format line with a single substitution. Kept in one place so every tag goes through
		// the same path, and guarded: a malformed pattern in a data file would otherwise throw out of the
		// packet handler. Falls back to the raw pattern, which is visible and harmless.
		[[nodiscard]] std::string format_one(std::string_view id, std::string_view value)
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
		[[nodiscard]] std::uint8_t scaled_alpha(std::uint8_t base, double strength)
		{
			return static_cast<std::uint8_t>(
				std::lround(std::clamp(strength, 0.0, 1.0) * static_cast<double>(base)));
		}

		[[nodiscard]] color with_alpha(const color& base, std::uint8_t alpha)
		{
			return color{base.r, base.g, base.b, alpha};
		}

		// ":shortcode:" - what the picker inserts and what travels on the wire. Built here rather than
		// concatenated at three call sites, so the delimiters come from one place.
		[[nodiscard]] std::string wrap_shortcode(std::string_view shortcode)
		{
			std::string token;
			token.reserve(shortcode.size() + 2);
			token += emoji_text::shortcode_delimiter;
			token += shortcode;
			token += emoji_text::shortcode_delimiter;
			return token;
		}

	} // namespace

	chat_overlay::chat_overlay(screen_context& context)
		: m_context(context)
		, m_field(rect{0, 0, chat_log_default_width, chat_input_height}, context.font_label, false,
		          hb::shared::net::chat_text_size)
	{
		// the input line is a chromeless field on a transparent overlay: a channel chip and a gold
		// hairline, no panel and no fill
		m_field.set_chromeless(true, ui_colors::chat_say);

		// THE STORED SIZE, CLAMPED ON LOAD. A zero is "never set" and keeps the default; anything else is
		// pulled back inside the bounds the grip itself works to, so a hand-edited or stale client.json can
		// never hand the player a box the grip could not have made. This runs whatever chat_resizable says:
		// turning resizing off locks the size, it does not throw away the size that was chosen.
		//
		// The width ceiling here is the ABSOLUTE one; ensure_layout narrows it further per frame to the
		// window's own fraction, without writing that narrowing back - so a stored 512 survives a spell in a
		// 4:3 window rather than being permanently cut down to it.
		const game_settings& saved = m_context.game;
		if (saved.chat_log_width > 0)
		{
			m_log_width = std::clamp(saved.chat_log_width, chat_log_min_width, chat_log_max_width);
		}
		if (saved.chat_log_height > 0)
		{
			m_log_height = std::clamp(saved.chat_log_height, chat_log_min_height, chat_log_max_height);
		}
		if (m_log_width != chat_log_default_width || m_log_height != chat_log_default_height)
		{
			hb::log::debug("chat: log restored at {}x{} logical", m_log_width, m_log_height);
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
		// ...but the ATLASES do not follow yet. A colour emoji atlas is expensive to bake, so the block
		// keeps drawing with the size it has until the scale has held still (chat_scale_settle_seconds).
		// Metrics are reported in LOGICAL units whichever atlas backs a face, so nothing moves meanwhile -
		// only sharpness.
		m_scale_settle_seconds = chat_scale_settle_seconds;
	}

	chat_overlay::chat_faces chat_overlay::faces()
	{
		// The lazy path, at the SETTLED scale. At scale 1 the body and emoji faces resolve to the pinned
		// screen-density entries (screen_context::font_label and font_emoji) rather than minting a second copy
		// of either; the chip's smaller size is lazy at every scale, and is a plain monochrome text atlas, so
		// it costs a fraction of what the colour emoji bake does.
		//
		// Warmed first, then bound, so a later lookup cannot re-bake and invalidate an earlier reference
		// (font_cache.h) - the same discipline tooltip_style::bind_fonts uses.
		const float body_height = m_context.font_label.get_pixel_height();
		static_cast<void>(m_context.fonts.at(font_face::body, body_height, m_font_scale));
		static_cast<void>(m_context.fonts.at(font_face::emoji, emoji_store::emoji_face_height, m_font_scale));
		static_cast<void>(m_context.fonts.at(font_face::body, chat_chip_face_height, m_font_scale));
		return chat_faces{m_context.fonts.at(font_face::body, body_height, m_font_scale),
		                  m_context.fonts.at(font_face::emoji, emoji_store::emoji_face_height, m_font_scale),
		                  m_context.fonts.at(font_face::body, chat_chip_face_height, m_font_scale)};
	}

	int chat_overlay::pixel_floor(int logical) const
	{
		// one logical px is m_scale device px, so at 50% a 1px border is half a pixel and simply is not
		// drawn. Widen the logical value until it covers at least one whole device pixel again.
		const float scale = std::max(m_scale, chat_min_scale);
		return std::max(logical, static_cast<int>(std::ceil(1.0f / scale)));
	}

	int chat_overlay::to_chat_x(int logical_x) const
	{
		const float scale = std::max(m_scale, chat_min_scale);
		return chat_anchor_x
		       + static_cast<int>(std::lround(static_cast<float>(logical_x - chat_anchor_x) / scale));
	}

	int chat_overlay::to_chat_y(int logical_y) const
	{
		const float scale = std::max(m_scale, chat_min_scale);
		return chat_anchor_y
		       + static_cast<int>(std::lround(static_cast<float>(logical_y - chat_anchor_y) / scale));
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
		if (side_changed)
		{
			// the traveler's "[Aresden]" / "[Elvine]" tag appears or disappears, so every retained line's
			// composed text changes and the whole column re-wraps
			const chat_faces face_set = faces();
			for (chat_line& line : m_lines)
			{
				rewrap(line, face_set);
			}
			rebuild_rows();
			m_layout_dirty = true;
		}
	}

	bool chat_overlay::viewer_has_side() const
	{
		return m_viewer_side == faction::aresden || m_viewer_side == faction::elvine;
	}

	bool chat_overlay::viewer_is_dead() const
	{
		return viewer_dead && viewer_dead();
	}

	void chat_overlay::receive(const hb::shared::net::chat_message& incoming)
	{
		const bool own = (incoming.speaker_id != 0 && incoming.speaker_id == m_viewer_id)
		                 || (!m_viewer_name.empty() && incoming.speaker_name == m_viewer_name);

#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_line", [&](journal_fields& fields)
		{
			fields.add("channel", incoming.channel == chat_channel::faction ? "faction" : "say")
				.add("speaker_id", incoming.speaker_id)
				.add("speaker", incoming.speaker_name)
				.add("side", static_cast<int>(incoming.speaker_side))
				.add("own", own)
				.add("text", incoming.text);
		});
#endif

		if (incoming.channel != chat_channel::faction)
		{
			// say never enters the log. It goes over the speaker's head instead (say_bubbles).
			if (on_say)
			{
				on_say(incoming);
			}
			return;
		}

		chat_line line;
		line.speaker_id = incoming.speaker_id;
		line.speaker_name = incoming.speaker_name;
		// ILLUSION DOES NOT REACH THE CHAT LOG, AND THAT IS A DECIDED BOUNDARY RATHER THAN AN OVERSIGHT
		// (spells.md 4.50 item 25). The nameplate lies to a victim carrying `disguises_factions`
		// (in_game_screen::viewed_identity_of); this line does not, because it reads the SIDE THE MESSAGE
		// ITSELF CARRIES rather than the entity's identity - and a deceived player who thinks to check the
		// faction log and catches the deception is counterplay worth having. Extending the lie here would
		// also mean lying about a speaker who may not even be on screen.
		line.speaker_side = static_cast<faction>(incoming.speaker_side);
		line.text = incoming.text;
		line.own = own;
		append_line(std::move(line));
	}

	void chat_overlay::append_line(chat_line&& line)
	{
		rewrap(line, faces());

		const auto added_rows = static_cast<int>(line.rows.size());
		m_lines.push_back(std::move(line));
		while (m_lines.size() > chat_history_limit)
		{
			m_lines.pop_front();
		}
		rebuild_rows();

		if (m_scroll > 0)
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
		// RENDERED WHATEVER THE REASON, including one the client mirrors locally and believes it already
		// prevented. Those are the arrivals worth seeing: a rule that exists on one side only fails silently,
		// which is how a dead player came to type a line, watch it vanish and start a cooldown for it.
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_rejected", [&](journal_fields& fields)
		{
			fields.add("reason", static_cast<int>(reason)).add("text", reject_word(reason));
		});
#endif
		hb::log::debug("chat: the server refused the line (reason {})", static_cast<int>(reason));

		// A BURST COLLAPSES. The server sends one chat_rejected per refused message, so three messages over
		// the rate limit arrive as three identical notices back to back; folding them into one line that
		// counts them says strictly more than the same sentence three times.
		//
		// The test is deliberately narrow: the line IMMEDIATELY BEFORE this one, already a notice, carrying
		// the SAME reason. Anything in between - a chat line, a different refusal - ends the run, so a
		// rate-limit notice can never absorb a "the dead cannot speak", and ordinary chat never dedupes at
		// all (two people saying "hi" is two lines, and one player repeating themselves is their business).
		if (!m_lines.empty() && m_lines.back().notice && m_lines.back().notice_reason == reason)
		{
			chat_line& last = m_lines.back();
			const auto before_rows = static_cast<int>(last.rows.size());
			++last.notice_repeats;
			last.text = notice_text(reason, last.notice_repeats);
			last.age_seconds = 0.0; // the refusal just happened again, so the line is current again
			rewrap(last, faces());
			const int row_delta = static_cast<int>(last.rows.size()) - before_rows;
			rebuild_rows();
			if (m_scroll > 0 && row_delta != 0)
			{
				// hold the reader's position if the count pushed the notice onto another row. No unseen bump:
				// this is the same line updated, not a new one arriving.
				m_scroll = std::clamp(m_scroll + row_delta, 0, max_scroll());
			}
			return;
		}

		chat_line line;
		line.notice = true;
		line.notice_reason = reason;
		line.notice_repeats = 1;
		line.text = notice_text(reason, line.notice_repeats);
		append_line(std::move(line));
	}

	//============================================================================
	// composition + wrapping (measured once, never per frame)
	//============================================================================

	std::string chat_overlay::compose(const chat_line& line) const
	{
		if (line.notice)
		{
			return line.text; // a notice has no speaker, so there is no tag to put in front of it
		}
		std::string composed;
		if (!viewer_has_side())
		{
			// a traveler receives BOTH faction channels and needs the side to tell them apart; a factioned
			// viewer only ever receives their own side's lines and gets no faction tag at all
			if (const std::string_view side = side_word(line.speaker_side); !side.empty())
			{
				composed += format_one(id_tag_side, side);
			}
		}
		composed += format_one(id_tag_speaker, line.speaker_name);
		composed += line.text;
		return composed;
	}

	void chat_overlay::rewrap(chat_line& line, const chat_faces& face_set)
	{
		const int column = m_layout.text.width > 0 ? m_layout.text.width
		                                           : chat_log_default_width - chat_scroll_gutter;
		// the EMOJI-AWARE wrap: an authored ":shortcode:" is measured as the glyph it draws as, not as the
		// seven-odd characters it is stored as, so a line carrying emoji fills its column properly
		line.rows = emoji_text::wrap_hanging(face_set.body, face_set.emoji, compose(line), column,
		                                     column - chat_hanging_indent);
	}

	void chat_overlay::rebuild_rows()
	{
		m_rows.clear();
		for (std::size_t message = 0; message < m_lines.size(); ++message)
		{
			const chat_line& line = m_lines[message];
			for (std::size_t row = 0; row < line.rows.size(); ++row)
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

	int chat_overlay::max_scroll() const
	{
		return std::max(0, static_cast<int>(m_rows.size()) - m_layout.visible_rows);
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
		// the visible-row count is height / chat_line_height now, so a resize re-measures the whole block
		m_layout_dirty = true;
	}

	void chat_overlay::persist_log_size()
	{
		// AT THE END OF A GESTURE, never during one: apply_log_size runs every frame of a drag, and writing
		// client.json from there would rewrite the file for as long as the mouse is down.
		m_context.game.chat_log_width = m_log_width;
		m_context.game.chat_log_height = m_log_height;
		if (m_context.persist_game_settings)
		{
			m_context.persist_game_settings();
		}
		hb::log::debug("chat: stored the log size {}x{} logical", m_log_width, m_log_height);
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
		const int track_width =
			std::max(chat_scroll_track_width, m_layout.scroll_clear * 2 + m_layout.scrubber_width);
		const int gutter = track_width + (chat_scroll_gutter - chat_scroll_track_width);

		m_layout.log = rect{chat_anchor_x, chat_anchor_y, width, height};
		m_layout.text = rect{m_layout.log.x, m_layout.log.y, width - gutter, height};
		m_layout.track = rect{m_layout.log.x + width - track_width, m_layout.log.y, track_width, height};
		// the grip sits in the corner and OVERLAPS the bottom of the track on purpose: it is tested first,
		// so the corner belongs to the resize rather than to a scrubber drag nobody aims there
		m_layout.grip = rect{m_layout.log.x + width - chat_grip_size,
		                     m_layout.log.y + height - chat_grip_size, chat_grip_size, chat_grip_size};
		m_layout.visible_rows = std::max(1, height / chat_line_height);

		// The chip column reserves the WIDEST channel word's whole BOX - outline and padding included - so
		// switching channels mid-line never shifts the field under the caret. All four words are measured
		// because any of them can be showing: say, faction, the traveler's blocked chip and the dead one.
		const int chip_box_pad = (chat_chip_pad_x + chat_chip_border) * 2;
		m_layout.chip_column = chip_box_pad
		                       + std::max({face_set.chip.measure_text(lang::get(id_chip_say)),
		                                   face_set.chip.measure_text(lang::get(id_chip_faction)),
		                                   face_set.chip.measure_text(lang::get(id_chip_blocked)),
		                                   face_set.chip.measure_text(lang::get(id_chip_dead))});

		const int input_x = m_layout.log.x;
		m_layout.input = rect{input_x, 0, width, chat_input_height}; // y is placed per frame (below the pill)
		// the chip's own box is centred in that row; only its y moves per frame, with the row
		m_layout.chip = rect{input_x, 0, m_layout.chip_column, chat_chip_height};
		m_layout.field = rect{input_x + m_layout.chip_column + chat_chip_gap, 0,
		                      width - m_layout.chip_column - chat_chip_gap, chat_input_height};

		if (m_layout.text.width != previous_column)
		{
			for (chat_line& line : m_lines)
			{
				rewrap(line, face_set);
			}
			rebuild_rows();
		}
		m_scroll = std::clamp(m_scroll, 0, max_scroll());
		m_pill_unseen = -1; // re-measure the pill against the new column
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

	void chat_overlay::update_picker()
	{
		if (!m_input_open)
		{
			close_picker("input_closed");
			return;
		}
		const std::string& value = m_field.get_value();
		const std::size_t caret = m_field.get_caret();

		// A completed token ending at the caret is the CONVERSION moment: the closing colon has landed, the
		// span is now one glyph and one edit unit, and its own colon must not be read as a fresh opening.
		if (emoji_text::token_ends_at(value, caret))
		{
			close_picker("converted");
			return;
		}

		// scan back for the ':' that opened the run the caret sits in - only shortcode characters may lie
		// between the two, which is what stops a colon anywhere earlier in the line from claiming the caret
		std::size_t anchor = std::string::npos;
		for (std::size_t back = caret; back > 0; --back)
		{
			const char character = value[back - 1];
			if (character == emoji_text::shortcode_delimiter)
			{
				anchor = back - 1;
				break;
			}
			if (!emoji_text::is_shortcode_char(character))
			{
				break;
			}
		}
		if (anchor == std::string::npos)
		{
			close_picker("no_colon");
			return;
		}

		const std::string query = value.substr(anchor + 1, caret - anchor - 1);
		if (query.empty() && anchor > 0)
		{
			// A colon that CLOSES a ":word:" run is not an opening one, whether or not that word turned out
			// to be authored. token_ends_at above already caught the authored case; without this, typing an
			// UNAUTHORED shortcode left the whole 60-entry list up behind the caret, and the next Enter
			// would have inserted an emoji instead of sending the line.
			std::size_t scan = anchor;
			while (scan > 0 && emoji_text::is_shortcode_char(value[scan - 1]))
			{
				--scan;
			}
			if (scan < anchor && scan > 0 && value[scan - 1] == emoji_text::shortcode_delimiter)
			{
				close_picker("closing_colon");
				return;
			}
		}
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		std::vector<std::size_t> matches;
		for (std::size_t index = 0; index < entries.size(); ++index)
		{
			if (entries[index].shortcode.compare(0, query.size(), query) == 0)
			{
				matches.push_back(index);
			}
		}
		if (matches.empty())
		{
			close_picker("no_match"); // nothing matches: the colon is simply ordinary text
			return;
		}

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
		// the SHORTCODE goes in, not the glyph: it is what the field stores, what the byte cap counts and
		// what the wire carries. replace_range refuses when that would break the 192-byte budget.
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
			// An insert is a WIDGET ACTIVATION - Tab, Enter or a click on a row - so it plays what every
			// widget activation plays. The convention is the point: a control that commits silently is
			// exactly what left the return-to-current pill reading as decoration. It stays bounded because
			// only the COMMIT makes it: opening the picker is silent, filtering as you type is silent, moving
			// the selection is silent, and a refused insert (one that would break the 192-byte line) makes no
			// sound because nothing was activated.
			m_context.audio.play_ui_click();
		}
		else
		{
			hb::log::debug("chat: ':{}:' would not fit the {}-byte line", picked.shortcode,
			               hb::shared::net::chat_text_size);
		}
		close_picker("inserted");
	}

	//============================================================================
	// input handling
	//============================================================================

	void chat_overlay::set_channel(chat_channel channel, std::string_view reason)
	{
		m_channel = channel;
		m_channel_clear_presses = 0; // whatever the channel just did, an armed clear is no longer armed
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_channel", [&](journal_fields& fields)
		{
			fields.add("channel", channel == chat_channel::faction ? "faction" : "say")
				.add("reason", reason)
				.add("presses", m_channel_clear_presses);
		});
#else
		static_cast<void>(reason);
#endif
	}

	void chat_overlay::note_channel(std::string_view reason) const
	{
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_channel", [&](journal_fields& fields)
		{
			fields.add("channel", m_channel == chat_channel::faction ? "faction" : "say")
				.add("reason", reason)
				.add("presses", m_channel_clear_presses);
		});
#else
		static_cast<void>(reason);
#endif
	}

	bool chat_overlay::handle_invoker_text(char typed)
	{
		// --- a backslash is already down: THIS keystroke decides what it meant ---
		if (m_escape_pending)
		{
			const std::string& value = m_field.get_value();
			// the backslash is still exactly where it was left, and nothing has moved the caret off it
			const bool armed =
				m_field.get_caret() == 1 && !value.empty() && value.front() == chat_invoker_escape;
			m_escape_pending = false;
			if (armed && is_escapable(typed))
			{
				// the backslash is CONSUMED and the character it guarded goes in literally, so the channel
				// stays where it is. On screen the backslash was a dead key: visible for the one keystroke it
				// took to decide, gone when the invoker landed.
				if (m_field.replace_range(0, 1, std::string_view(&typed, 1)))
				{
					note_channel("escaped");
					update_picker();
					return true;
				}
			}
			// nothing was being escaped, so BOTH characters stay exactly as typed - people type backslashes,
			// and a chat message is not a programming language
			note_channel("escape_literal");
			return false;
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
		if (typed == chat_invoker_escape)
		{
			// ARM the escape by letting the backslash through rather than swallowing it: it is on screen for
			// exactly one keystroke, so there is no invisible mode to remember. A refused insert (the line is
			// already full) arms nothing and is left to the field to reject for itself.
			if (m_field.replace_range(0, 0, std::string_view(&typed, 1)))
			{
				m_escape_pending = true;
				m_channel_clear_presses = 0;
				note_channel("escape_armed");
				update_picker();
				return true;
			}
		}
		return false;
	}

	void chat_overlay::open_input()
	{
		m_input_open = true;
		m_field.clear();
		m_field.set_active(true);
		// every line starts on say; an invoker is what leaves it (chat_channel_invokers)
		set_channel(chat_channel::say, "open");
		m_escape_pending = false;
		close_picker("input_opened");
	}

	void chat_overlay::close_input()
	{
		m_input_open = false;
		m_field.set_active(false);
		m_field.clear();
		m_channel_clear_presses = 0;
		m_escape_pending = false;
		close_picker("input_closed");
	}

	void chat_overlay::submit()
	{
		// The channel is the LATCH, not something re-read off the text: the invoker that selected it was
		// eaten on the keystroke, so the field holds exactly what goes on the wire.
		const std::string payload = m_field.get_value();
		const chat_channel channel = m_channel;
		if (payload.empty())
		{
			close_input(); // Enter on an empty line just puts the line away
			return;
		}
		if (viewer_is_dead())
		{
			// THE DEAD SPEAK ON NEITHER CHANNEL, and the server refuses it outright. Refused here for the same
			// reason the traveler's faction line is: without it the player types, presses Enter, watches the
			// line vanish and starts a 2s cooldown for a message nobody ever received. The typed text is kept
			// and the chip has already said why.
			note_channel("dead");
			return;
		}
		if (channel == chat_channel::faction && !viewer_has_side())
		{
			return; // a traveler reads both faction channels and may speak on neither; the chip says so
		}
		if (m_cooldown_seconds > 0.0)
		{
			return; // the local rate limit; the typed text is kept rather than thrown away
		}

#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "chat_send", [&](journal_fields& fields)
		{
			fields.add("channel", channel == chat_channel::faction ? "faction" : "say").add("text", payload);
		});
#endif
		if (on_send)
		{
			on_send(channel, payload);
		}
		hb::log::debug("chat: sent {} bytes on the {} channel", payload.size(),
		               channel == chat_channel::faction ? "faction" : "say");
		m_cooldown_seconds = chat_send_cooldown_seconds;
		close_input(); // the line renders when the server's broadcast arrives - never echoed locally
	}

	void chat_overlay::return_to_current()
	{
		m_scroll = 0;
		m_unseen = 0;
		m_pill_unseen = -1;
		// the pill goes with the count, so neither state may outlive it
		m_pill_hovered = false;
		m_pill_pressed = false;
	}

	bool chat_overlay::pill_shown() const
	{
		// m_pill is measured and seated in place_pill during render, so a click cannot beat the first frame
		// that drew it - the width is what says whether it has been placed yet.
		return m_unseen > 0 && m_pill.width > 0;
	}

	bool chat_overlay::handle_event(const event& incoming)
	{
		sync_scale();
		// the block is drawn inside its own scale scope, so a pointer position has to come back through it
		// before it means anything against the rects measured in ensure_layout
		const int pointer_x = to_chat_x(incoming.x);
		const int pointer_y = to_chat_y(incoming.y);

		// --- the input line owns the keyboard while it is open ---
		if (m_input_open)
		{
			// the field measures with these (caret placement, the horizontal scroll), so re-seat them here
			// rather than trusting whatever the last frame's render left behind: a lazily baked size can be
			// re-baked or evicted between frames (font_cache.h)
			const chat_faces face_set = faces();
			m_field.set_font(face_set.body);
			m_field.set_emoji_face(&face_set.emoji);

			if (incoming.type == event_type::key_down)
			{
				// a key is not the character a leading backslash was waiting for, so whatever it is, the
				// escape's one-keystroke life is over and the backslash stays in the field as ordinary text
				m_escape_pending = false;
				// THE PICKER TAKES THE KEYS IT NEEDS FIRST, and Enter is the collision that matters: while a
				// list is up, Enter inserts the selection rather than sending the line. Escape closes the
				// picker WITHOUT cancelling what has been typed, so the second Escape is the one that does.
				if (m_picker_open)
				{
					switch (incoming.key)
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
						break;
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
				// BACKSPACE ON AN EMPTY LINE has nothing left to erase, so what is left to clear is the
				// CHANNEL - and only chat_channel_clear_presses DISCRETE presses do it. A held key stops dead
				// here: an auto-repeat allowed to run past the end of the text would empty the field, drop the
				// line back to say without anyone noticing, and send the next thing typed to the whole street
				// instead of the faction.
				if (incoming.key == key_code::backspace && m_field.get_value().empty())
				{
					if (m_channel == chat_channel::faction)
					{
						if (incoming.repeat)
						{
							// a held key is not a decision. Recorded (the drain coalesces the run into one
							// counted row) so a test can prove the refusal happened rather than infer it.
							note_channel("repeat_ignored");
							return true;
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
					return true;
				}
				// anything else ends an armed clear - the two presses have to be CONSECUTIVE, so a keystroke
				// in between means starting over rather than a clear that fires much later out of nowhere
				m_channel_clear_presses = 0;
				m_field.handle_event(incoming);
				update_picker();
				return true; // every other key too, so the world's letter hotkeys cannot fire mid-sentence
			}
			if (incoming.type == event_type::text_input)
			{
				// A CHANNEL INVOKER IS CONSUMED THE INSTANT IT IS TYPED at position zero: the chip flips on
				// that keystroke and the character never enters the field, so no stray invoker is ever on
				// screen. That is a rule about the TABLE (chat_channel_invokers), not about the bang - and a
				// leading backslash escapes it, so a say line can still begin with one when that is what was
				// meant (.claude/design/plans/completed/chat_system.md, the input line).
				if (incoming.text.size() == 1 && handle_invoker_text(incoming.text.front()))
				{
					return true;
				}
				// whatever fell through - a multi-byte insert, or a character that escaped nothing - a pending
				// escape lives one keystroke and this was it
				m_escape_pending = false;
				m_channel_clear_presses = 0; // typing re-fills the line: the channel is no longer what is left
				m_field.handle_event(incoming);
				update_picker(); // a ':' opens the list, a shortcode character filters it, a closing ':' converts
				return true;
			}
			if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
			{
				if (m_picker_open && m_picker_panel.width > 0
				    && m_picker_panel.contains(pointer_x, pointer_y))
				{
					// the panel's own scroll track is not a row, and the padding above the first row is not
					// row zero - a click has to land inside the rows band to pick anything
					const int offset = pointer_y - m_picker_track.y;
					const int row = m_picker_scroll + offset / chat_picker_row_height;
					if (offset >= 0 && offset < m_picker_track.height && pointer_x < m_picker_track.x
					    && row < static_cast<int>(m_picker_matches.size()))
					{
						m_picker_selected = row;
						insert_picked();
					}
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
			}
			if (m_picker_open && incoming.type == event_type::mouse_wheel && m_picker_panel.width > 0
			    && m_picker_panel.contains(pointer_x, pointer_y))
			{
				const int last_row = std::max(0, static_cast<int>(m_picker_matches.size()) - picker_rows());
				m_picker_scroll =
					std::clamp(m_picker_scroll - incoming.wheel * chat_picker_wheel_rows, 0, last_row);
				return true;
			}
			if (incoming.type == event_type::mouse_move || incoming.type == event_type::mouse_button_up)
			{
				// the field hit-tests in its own (unscaled) space, so hand it the pulled-back position
				event local = incoming;
				local.x = pointer_x;
				local.y = pointer_y;
				m_field.handle_event(local); // finishes a drag-selection; never consumed
			}
		}
		else if (incoming.type == event_type::key_down && incoming.key == key_code::enter)
		{
			open_input();
			return true;
		}

		// --- the log's own pointer handling ---
		if (incoming.type == event_type::mouse_button_down && incoming.button == mouse_button::left)
		{
			// the grip is tested BEFORE the track, so the shared corner resizes rather than scrubs
			if (resize_allowed() && m_layout.grip.contains(pointer_x, pointer_y))
			{
				const bool double_click = m_last_grip_click >= 0.0
				                          && m_clock_seconds - m_last_grip_click
				                                 <= chat_grip_double_click_seconds;
				m_last_grip_click = m_clock_seconds;
				if (double_click)
				{
					m_resizing = false;
					apply_log_size(chat_log_default_width, chat_log_default_height, m_layout_ui_width);
					persist_log_size();
#ifdef DEF_CLAUDE_TESTING
					journal_record(journal_channel::chat_message, "chat_resize", [&](journal_fields& fields)
					{
						fields.add("width", m_log_width)
							.add("height", m_log_height)
							.add("rows", m_log_height / chat_line_height)
							.add("reason", "reset");
					});
#endif
					return true;
				}
				m_resizing = true;
				m_resize_grab_x = pointer_x;
				m_resize_grab_y = pointer_y;
				m_resize_start_width = m_log_width;
				m_resize_start_height = m_log_height;
				return true;
			}
			if (pill_shown() && m_pill.contains(pointer_x, pointer_y))
			{
				// ARMED, not activated. The release is what returns to current (below), so the held look is
				// actually on screen while the button is down - activating here would clear the unseen count
				// and take the pill away in the same frame, which is why it never had a pressed state.
				m_pill_pressed = true;
				return true;
			}
			if (max_scroll() > 0 && m_layout.track.contains(pointer_x, pointer_y))
			{
				m_dragging_scrubber = true;
				return true;
			}
		}
		if (incoming.type == event_type::mouse_button_up && m_resizing)
		{
			m_resizing = false;
			if (m_log_width != m_resize_start_width || m_log_height != m_resize_start_height)
			{
				// a press that actually MOVED the box is not half of a double-click: without this, resizing
				// and then clicking the grip again within the window would throw the new size away
				m_last_grip_click = -1.0;
				persist_log_size(); // the gesture is over - this is the one write it earns
			}
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::chat_message, "chat_resize", [&](journal_fields& fields)
			{
				fields.add("width", m_log_width)
					.add("height", m_log_height)
					.add("rows", m_log_height / chat_line_height)
					.add("reason", "drag");
			});
#endif
			return true;
		}
		if (incoming.type == event_type::mouse_button_up && m_pill_pressed)
		{
			const bool inside = pill_shown() && m_pill.contains(pointer_x, pointer_y);
			m_pill_pressed = false;
			if (inside)
			{
				// EVERY widget activation in the game plays this (sound_manager.cpp, play_ui_click); the pill
				// silently never joined the convention, which is half of why it did not read as a control.
				m_context.audio.play_ui_click();
				return_to_current();
			}
			// a press dragged off the pill and released elsewhere cancels, the way a button does
			return true;
		}
		if (incoming.type == event_type::mouse_button_up && m_dragging_scrubber)
		{
			m_dragging_scrubber = false;
			return true;
		}
		if (incoming.type == event_type::mouse_wheel && m_layout.log.contains(pointer_x, pointer_y)
		    && max_scroll() > 0)
		{
			m_scroll = std::clamp(m_scroll + incoming.wheel * chat_scroll_wheel_rows, 0, max_scroll());
			if (m_scroll == 0)
			{
				return_to_current();
			}
			return true;
		}
		return false;
	}

	void chat_overlay::update(double step_seconds)
	{
		sync_scale();
		m_clock_seconds += step_seconds;
		for (chat_line& line : m_lines)
		{
			line.age_seconds += step_seconds;
		}
		m_cooldown_seconds = std::max(0.0, m_cooldown_seconds - step_seconds);
		m_field.update(step_seconds);

		// the debounced atlas re-resolve: a colour emoji bake is expensive, so it waits for the scale to
		// hold still and then drops the size it is leaving rather than letting the cache accumulate them
		if (std::abs(m_font_scale - m_scale) > chat_scale_epsilon)
		{
			m_scale_settle_seconds -= step_seconds;
			if (m_scale_settle_seconds <= 0.0)
			{
				const float leaving = m_font_scale;
				m_font_scale = m_scale;
				static_cast<void>(m_context.fonts.drop(font_face::emoji, emoji_store::emoji_face_height,
				                                       leaving));
				hb::log::debug("chat: re-resolved the block's atlases at scale {:.2f}", m_scale);
			}
		}

		const int pointer_x = to_chat_x(m_context.mouse_x);
		const int pointer_y = to_chat_y(m_context.mouse_y);
		m_hovered = m_layout.log.contains(pointer_x, pointer_y);
		// The pill hangs BELOW the log box, so it is outside m_hovered and needs its own test. Tracked here
		// rather than off mouse_move so it is also correct when the pill appears (or moves, after a resize)
		// under a pointer that has not travelled.
		m_pill_hovered = pill_shown() && m_pill.contains(pointer_x, pointer_y);
		if (!pill_shown())
		{
			m_pill_pressed = false; // the pill went away mid-press: there is nothing left to release onto
		}

		// a live resize drag: the grip follows the cursor, and the CLAMP is applied to the stored logical
		// size, so ui_scale multiplies a value that is already inside the spec's bounds
		if (m_resizing)
		{
			if (!resize_allowed())
			{
				m_resizing = false; // the setting went off mid-drag: the size stays where it is
			}
			else
			{
				apply_log_size(m_resize_start_width + (pointer_x - m_resize_grab_x),
				               m_resize_start_height + (pointer_y - m_resize_grab_y), m_layout_ui_width);
			}
		}

		// a scrubber drag maps the cursor's position in the track straight onto the scroll range
		const int scrollable = max_scroll();
		if (m_dragging_scrubber && scrollable > 0)
		{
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
		m_scroll = std::clamp(m_scroll, 0, scrollable);

		// invisible at rest; in over ~140ms on hover; held up the whole time the log is scrolled off
		const double step = step_seconds / chat_scrollbar_fade_seconds;
		const double target_alpha = (scrollable > 0 && (m_hovered || m_scroll > 0)) ? 1.0 : 0.0;
		m_scrollbar_alpha = (target_alpha > m_scrollbar_alpha)
		                        ? std::min(target_alpha, m_scrollbar_alpha + step)
		                        : std::max(target_alpha, m_scrollbar_alpha - step);
		// the grip is hover-only for the same reason, so the window is still fully transparent at rest
		const double grip_target = (resize_allowed() && (m_hovered || m_resizing)) ? 1.0 : 0.0;
		m_grip_alpha = (grip_target > m_grip_alpha) ? std::min(grip_target, m_grip_alpha + step)
		                                            : std::max(grip_target, m_grip_alpha - step);

		// The scrim is the log box's BACKGROUND and is always the whole box, so only its strength moves:
		// full whenever the pointer is over the chat or there is live chat to read, and dimmed - not gone -
		// when neither is true, so the corner stays findable without competing with the world. Eased on the
		// same ~140ms cadence as the two above rather than a third timing of its own.
		//
		// AN OPEN INPUT LINE IS THE THIRD CONDITION, and it is not a special case: an open line means the
		// chat is active by definition, so the box is at full strength for the same reason hovering it is.
		// The line ALSO extends what the scrim covers (scrim_area) - typing is the one moment a player has to
		// read their own text exactly, and a bare shadow over pale cobblestone is the case that fails.
		const double scrim_target =
			(m_input_open || m_hovered || has_live_text()) ? 1.0 : chat_scrim_dim_fraction;
		m_scrim_alpha = (scrim_target > m_scrim_alpha) ? std::min(scrim_target, m_scrim_alpha + step)
		                                               : std::max(scrim_target, m_scrim_alpha - step);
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
		if (line.age_seconds <= chat_line_life_seconds)
		{
			return 1.0;
		}
		const double faded = (line.age_seconds - chat_line_life_seconds) / chat_line_fade_seconds;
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
		// only the band the log actually shows counts. A line that has aged out is not chat to read, even
		// though it is still retained and still reachable by scrolling.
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

	void chat_overlay::draw_scrollbar(renderer& target)
	{
		const int scrollable = max_scroll();
		if (scrollable <= 0 || m_scrollbar_alpha <= 0.0)
		{
			return;
		}
		// A SCRUBBER ON NOTHING. The track is geometry - the gutter it reserves and the rect a drag hit-tests
		// against - and nothing paints it: a filled track put a permanent dark stripe down the right edge of a
		// window whose whole premise is that it is transparent until you look for it, and read as the border of
		// a panel that is not there.
		const int total = static_cast<int>(m_rows.size());
		const int scrubber_h = std::max(
			chat_scroll_min_scrubber,
			static_cast<int>(std::lround(static_cast<double>(m_layout.track.height)
			                             * static_cast<double>(m_layout.visible_rows)
			                             / static_cast<double>(std::max(1, total)))));
		const int travel = std::max(0, m_layout.track.height - scrubber_h);
		const int from_top = scrollable - m_scroll; // 0 = the oldest row is at the top of the view
		const int scrubber_y = m_layout.track.y
		                       + static_cast<int>(std::lround(static_cast<double>(travel)
		                                                      * static_cast<double>(from_top)
		                                                      / static_cast<double>(scrollable)));
		target.fill_rect(rect{m_layout.track.x + m_layout.scroll_clear, scrubber_y,
		                      m_layout.scrubber_width, scrubber_h},
		                 with_alpha(ui_colors::chat_scroll_scrubber,
		                            scaled_alpha(ui_colors::chat_scroll_scrubber.a, m_scrollbar_alpha)));
	}

	void chat_overlay::draw_grip(renderer& target)
	{
		if (!resize_allowed() || m_grip_alpha <= 0.0)
		{
			return;
		}
		// gold while held, the scrollbar's own stone tone otherwise - no new shade and no baked art for
		// what is three short bars in a corner
		const color base = m_resizing ? ui_colors::gold_label : ui_colors::chat_scroll_scrubber;
		const std::uint8_t alpha = scaled_alpha(base.a, m_grip_alpha);
		const int thickness = pixel_floor(1);
		for (int notch = 0; notch < chat_grip_notches; ++notch)
		{
			// Each notch is an L in the corner, inset one pitch further in and shorter by the same, so the
			// three together read as the diagonal hatch the mockup draws. The length runs to the corner rather
			// than stopping a pitch short of it: at 9 logical px the short form left the innermost notch with
			// nothing to draw at all.
			const int inset = notch * chat_grip_notch_gap;
			const int length = chat_grip_size - inset;
			if (length <= 0)
			{
				continue;
			}
			const int right = m_layout.grip.x + chat_grip_size;
			const int bottom = m_layout.grip.y + chat_grip_size;
			target.fill_rect(rect{right - thickness - inset, bottom - length, thickness, length},
			                 with_alpha(base, alpha));
			target.fill_rect(rect{right - length, bottom - thickness - inset, length, thickness},
			                 with_alpha(base, alpha));
		}
	}

	void chat_overlay::place_pill(const chat_faces& face_set)
	{
		if (m_unseen <= 0)
		{
			m_pill = rect{};
			return;
		}
		font& body = face_set.body;
		if (m_pill_unseen != m_unseen) // the count is the only thing that moves: format + measure on change
		{
			m_pill_unseen = m_unseen;
			// Split the PATTERN at its placeholder rather than formatting the whole line and hunting for the
			// number in it: the count is the only part drawn in gold, and where it sits in the sentence is a
			// translator's business. A pattern with no placeholder simply has no gold part.
			const std::string pattern(lang::get(id_return_pill));
			const std::size_t slot = pattern.find(lang_placeholder);
			if (slot == std::string::npos)
			{
				m_pill_prefix = pattern;
				m_pill_count.clear();
				m_pill_suffix.clear();
			}
			else
			{
				m_pill_prefix = pattern.substr(0, slot);
				m_pill_count = std::format("{}", m_unseen);
				m_pill_suffix = pattern.substr(slot + lang_placeholder.size());
			}
			m_pill.width = body.measure_text(m_pill_prefix) + body.measure_text(m_pill_count)
			               + body.measure_text(m_pill_suffix) + chat_pill_pad_x * 2;
			m_pill.height = chat_pill_height;
		}
		m_pill.x = m_layout.log.x;
		m_pill.y = m_layout.log.y + m_layout.log.height + chat_block_gap;
	}

	void chat_overlay::draw_pill(renderer& target, const chat_faces& face_set)
	{
		if (m_unseen <= 0 || m_pill.width <= 0)
		{
			return;
		}
		font& body = face_set.body;
		// A BUTTON, not a chat line, so it carries the kit's three states in its own hand-drawn form: quiet
		// at rest over the world, an unmistakable step on hover (the only cue that it can be clicked at all),
		// and gold while held. Drawn in the faction red over a denser fill it read as one more faction line
		// sitting under the log; drawn at the mockup's .22 hairline with no hover it read as decoration.
		const bool pressed = m_pill_pressed && m_pill_hovered;
		const color fill = pressed      ? ui_colors::chat_pill_fill_pressed
		                   : m_pill_hovered ? ui_colors::chat_pill_fill_hover
		                                    : ui_colors::chat_pill_fill;
		const color border = pressed        ? ui_colors::chat_pill_border_pressed
		                     : m_pill_hovered ? ui_colors::chat_pill_border_hover
		                                      : ui_colors::chat_pill_border;
		// the label comes up off its muted rest value the moment the pointer is on it - a hover that moved
		// only the frame still left the thing reading as a caption
		const color label = m_pill_hovered ? ui_colors::chat_pill_text_hover : ui_colors::chat_pill_text;
		fill_rounded_rect(target, m_pill, chat_pill_radius, fill);
		stroke_rounded_rect(target, m_pill, chat_pill_radius, border);

		// ...and only the COUNT is gold in every state, because the count is the thing that changed.
		const int text_y = m_pill.y + (chat_pill_height - body.get_line_height()) / 2;
		int x = m_pill.x + chat_pill_pad_x;
		body.draw_text_shadowed(target, m_pill_prefix, x, text_y, label, ui_colors::text_shadow);
		x += body.measure_text(m_pill_prefix);
		body.draw_text_shadowed(target, m_pill_count, x, text_y, ui_colors::gold_title,
		                        ui_colors::text_shadow);
		x += body.measure_text(m_pill_count);
		body.draw_text_shadowed(target, m_pill_suffix, x, text_y, label, ui_colors::text_shadow);
	}

	void chat_overlay::draw_input(renderer& target, const chat_faces& face_set)
	{
		if (!m_input_open)
		{
			return;
		}
		font& body = face_set.body;
		font& chip_face = face_set.chip;
		const chat_channel channel = m_channel;
		const bool dead = viewer_is_dead();
		const bool blocked = channel == chat_channel::faction && !viewer_has_side();

		std::string_view chip = lang::get(id_chip_say);
		color chip_ink = ui_colors::chat_say;
		if (channel == chat_channel::faction)
		{
			chip = blocked ? lang::get(id_chip_blocked) : lang::get(id_chip_faction);
			chip_ink = blocked ? ui_colors::chat_chip_blocked : ui_colors::chat_faction;
		}
		if (dead)
		{
			// THE DEAD SPEAK ON NEITHER CHANNEL, so the chip stops naming one and says so instead - the same
			// muted refused state the traveler's faction chip already shows. Two "you may not send this" cases,
			// one look, rather than one explained and the other silent.
			chip = lang::get(id_chip_dead);
			chip_ink = ui_colors::chat_chip_blocked;
		}

		// THE CHIP IS A BOXED WORD: a 1px square outline in the channel's OWN colour with the word inset
		// inside it. The outline is what makes it a chip rather than a word sitting in front of the field -
		// without it the channel read as the first word of the message.
		m_layout.chip.y = m_layout.input.y + (chat_input_height - chat_chip_height) / 2;
		const int chip_width = chip_face.measure_text(chip) + (chat_chip_pad_x + chat_chip_border) * 2;
		const rect chip_box{m_layout.chip.x, m_layout.chip.y, chip_width, chat_chip_height};
		stroke_rounded_rect(target, chip_box, chat_chip_radius, chip_ink);
		chip_face.draw_text_shadowed(target, chip, chip_box.x + chat_chip_pad_x + chat_chip_border,
		                             chip_box.y + (chat_chip_height - chip_face.get_line_height()) / 2,
		                             chip_ink, ui_colors::text_shadow);

		const int text_y = m_layout.input.y + (chat_input_height - body.get_line_height()) / 2;

		// The first backspace on an empty faction line ARMS the channel clear, and the empty field is
		// exactly the room to say so: one muted line in the space the text would occupy, gone the moment
		// anything is typed. Deliberately not a panel and not a colour change on the chip - the state it
		// describes lasts one keystroke, and nothing else would tell a player that the channel is what is
		// left to clear.
		if (m_channel_clear_presses > 0 && m_field.get_value().empty())
		{
			body.draw_text_shadowed(target, lang::get(id_clear_hint),
			                        m_layout.field.x + chat_input_hint_inset, text_y,
			                        ui_colors::chat_chip_blocked, ui_colors::text_shadow);
		}

		// the field's own ink follows the channel, so the line you are typing reads as the channel it will
		// land on before you send it
		m_field.set_chromeless(true, channel == chat_channel::faction ? ui_colors::chat_faction_own
		                                                             : ui_colors::chat_say);
		m_field.render(target);

		// the gold hairline under the whole block; dimmed while the local send cooldown runs, so the wait
		// is visible rather than an Enter that silently does nothing
		const std::uint8_t line_alpha = m_cooldown_seconds > 0.0 ? chat_input_cooling_alpha
		                                                         : ui_colors::gold_label.a;
		target.fill_rect(rect{m_layout.input.x, m_layout.input.y + chat_input_height, m_layout.input.width,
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
		// the panel SHRINKS to fit its matches: two matches is a two-row panel, not six rows of empty
		const int panel_height = rows * chat_picker_row_height + chat_picker_pad_y * 2;
		m_picker_panel = rect{m_layout.log.x,
		                      m_layout.input.y + chat_input_height + chat_input_underline_height
		                          + chat_block_gap,
		                      m_layout.log.width, panel_height};
		fill_rounded_rect(target, m_picker_panel, chat_picker_radius, ui_colors::chat_picker_fill);
		stroke_rounded_rect(target, m_picker_panel, chat_picker_radius, ui_colors::chat_picker_border);

		const int track_width =
			std::max(chat_scroll_track_width, m_layout.scroll_clear * 2 + m_layout.scrubber_width);
		m_picker_track = rect{m_picker_panel.x + m_picker_panel.width - track_width - chat_picker_bar_inset,
		                      m_picker_panel.y + chat_picker_pad_y, track_width,
		                      rows * chat_picker_row_height};

		target.push_clip(m_picker_panel);
		const std::span<const emoji_store::shortcode_entry> entries = emoji_store::entries();
		const int emoji_offset = (chat_picker_row_height - face_set.emoji.get_line_height()) / 2;
		const int label_offset = (chat_picker_row_height - face_set.body.get_line_height()) / 2;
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
			const int row_y = m_picker_track.y + row * chat_picker_row_height;
			if (match == m_picker_selected)
			{
				target.fill_rect(rect{m_picker_panel.x + chat_picker_row_inset, row_y,
				                      m_picker_panel.width - chat_picker_row_inset * 2,
				                      chat_picker_row_height},
				                 ui_colors::chat_picker_selection);
			}
			// THE GLYPH IS CENTRED IN A FIXED COLUMN, so every ":shortcode:" beside it starts at the same x.
			// Laying each one out at its own measured width left the labels ragged, because emoji are
			// variable-width - and a list you are reading down while typing is exactly where that shows.
			const int column_x = m_picker_panel.x + chat_picker_pad_left;
			const int glyph_x =
				column_x
				+ (chat_picker_glyph_column - face_set.emoji.measure_emoji(listed.codepoint)) / 2;
			face_set.emoji.draw_emoji(target, listed.codepoint, glyph_x, row_y + emoji_offset);
			// the matched PREFIX is picked out in gold, so the eye tracks how far the typing has narrowed
			// the list rather than re-reading every row
			const std::string prefix = std::string(1, emoji_text::shortcode_delimiter)
			                           + listed.shortcode.substr(0, m_picker_query.size());
			const std::string rest = listed.shortcode.substr(m_picker_query.size())
			                         + emoji_text::shortcode_delimiter;
			const int label_x = column_x + chat_picker_glyph_column + chat_picker_glyph_gap;
			face_set.body.draw_text_shadowed(target, prefix, label_x, row_y + label_offset,
			                                 ui_colors::gold_title, ui_colors::text_shadow);
			face_set.body.draw_text_shadowed(target, rest, label_x + face_set.body.measure_text(prefix),
			                                 row_y + label_offset, ui_colors::panel_body,
			                                 ui_colors::text_shadow);
		}
		target.pop_clip();

		// The log's 4 / 2 / 1 geometry and nothing else in common: a faint track carrying a GOLD scrubber, and
		// unlike the log's it is ALWAYS visible - the panel is transient, so "there is more below" has to read
		// the moment it opens rather than waiting for a hover that would close it.
		const int total = static_cast<int>(m_picker_matches.size());
		target.fill_rect(m_picker_track, ui_colors::chat_picker_scroll_track);
		const int scrubber_h = std::max(
			chat_scroll_min_scrubber,
			static_cast<int>(std::lround(static_cast<double>(m_picker_track.height)
			                             * static_cast<double>(rows) / static_cast<double>(std::max(1, total)))));
		const int travel = std::max(0, m_picker_track.height - scrubber_h);
		const int scrollable_rows = std::max(0, total - rows);
		const int scrubber_y =
			m_picker_track.y
			+ (scrollable_rows > 0 ? static_cast<int>(std::lround(static_cast<double>(travel)
			                                                     * static_cast<double>(m_picker_scroll)
			                                                     / static_cast<double>(scrollable_rows)))
			                       : 0);
		target.fill_rect(rect{m_picker_track.x + m_layout.scroll_clear, scrubber_y, m_layout.scrubber_width,
		                      std::min(scrubber_h, m_picker_track.height)},
		                 ui_colors::chat_picker_scroll_scrubber);
	}

	void chat_overlay::place_input()
	{
		if (!m_input_open)
		{
			return;
		}
		// the input line sits directly under the log (and under the pill when one is showing), so typing
		// grows the block DOWNWARD and the history never moves
		const int block_bottom = (m_unseen > 0 && m_pill.width > 0)
		                             ? m_pill.y + m_pill.height
		                             : m_layout.log.y + m_layout.log.height;
		m_layout.input.y = block_bottom + chat_block_gap;
		m_layout.field.y = m_layout.input.y;
		// set_bounds resets the field's horizontal scroll, so it is called only when the box actually
		// moves - doing it per frame would snap the view back to the start of a long line every frame
		if (m_layout.field.x != m_field_bounds.x || m_layout.field.y != m_field_bounds.y
		    || m_layout.field.width != m_field_bounds.width)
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
			// ONE RECT down to the gold hairline, not a second band under the field: the log and the line the
			// player is typing into have to read as one surface, or the field looks like a separate window
			// that happened to open below the chat.
			const int bottom =
				m_layout.input.y + chat_input_height + chat_input_underline_height;
			area.height = std::max(area.height, bottom - area.y);
		}
		return area;
	}

	void chat_overlay::render(renderer& target)
	{
		sync_scale();
		const chat_faces face_set = faces();
		m_field.set_font(face_set.body);
		m_field.set_emoji_face(&face_set.emoji);
		ensure_layout(target, face_set);

		// The whole block scales about its ANCHOR CORNER, so it grows down and right and (6, 6) never
		// moves. Skipped entirely at 100%, so the default frame is exactly what it was before the slider
		// reached chat. The say bubbles are deliberately NOT in here - they belong to a character in the
		// world, like the HUD and the minimap.
		const bool scaled = std::abs(m_scale - 1.0f) > chat_scale_epsilon;
		if (scaled)
		{
			target.push_scale_about(m_scale, chat_anchor_x, chat_anchor_y);
		}

		font& body = face_set.body;
		// a 13px row on an 11px face is a deliberately tight line; centre the glyph box in it so the
		// tightness is shared between the ascender and the descender. When the glyph box is TALLER than the
		// row (the usual case) the top row would lose a pixel to the clip, so the clip bleeds by that much.
		const int row_text_offset = (chat_line_height - body.get_line_height()) / 2;
		const int clip_bleed = std::max(0, -row_text_offset);

		const int total = static_cast<int>(m_rows.size());
		const int last = total - m_scroll;
		const int first = std::max(0, last - m_layout.visible_rows);

		// The pill and the input row are MEASURED AND SEATED FIRST, because the scrim has to know where the
		// block ends before it can cover it - an open input line extends the same wash down to its hairline.
		place_pill(face_set);
		place_input();

		// THE WHOLE LOG BOX, always - the scrim is this window's background, so it follows the box through a
		// resize and through ui_scale because it IS the box. Only its strength moves (m_scrim_alpha, eased in
		// update); the text's own age fade below is independent of it. The right-edge ramp is inside
		// draw_scrim and is unchanged.
		draw_scrim(target, scrim_area(), m_scrim_alpha);

		// the text. Style D - one colour per channel over the original three-offset shadow, with
		// any authored ":shortcode:" drawn as its own colour glyph (which takes neither the tint nor the
		// shadow - see emoji_text.h).
		target.push_clip(rect{m_layout.log.x, m_layout.log.y - clip_bleed, m_layout.log.width,
		                      m_layout.log.height + clip_bleed * 2});
		for (int index = first; index < last; ++index)
		{
			const row_ref& row = m_rows[static_cast<std::size_t>(index)];
			const chat_line& line = m_lines[row.message];
			const double alpha = row_alpha(line);
			if (alpha <= 0.0)
			{
				continue;
			}
			const auto ink_alpha = scaled_alpha(255, alpha);
			// A NOTICE IS NOT CHAT: no channel colour, because a refusal drawn in the faction red would read
			// as something somebody said - and it carries no speaker to attribute it to.
			const color base = line.notice
			                       ? ui_colors::chat_notice
			                       : (line.own ? ui_colors::chat_faction_own : ui_colors::chat_faction);
			const color ink = with_alpha(base, ink_alpha);
			const color shade = with_alpha(ui_colors::text_shadow, ink_alpha);
			// only a message's FIRST row may touch the left edge (the hanging-indent security rule)
			const int row_x = m_layout.text.x + (row.row == 0 ? 0 : chat_hanging_indent);
			const int row_y = m_layout.log.y + m_layout.log.height - (last - index) * chat_line_height;
			emoji_text::draw_shadowed(target, body, face_set.emoji, line.rows[row.row], row_x,
			                          row_y + row_text_offset, ink, shade);
		}
		target.pop_clip();

		draw_scrollbar(target);
		draw_grip(target);
		draw_pill(target, face_set);
		draw_input(target, face_set);
		draw_picker(target, face_set); // under the input line, and over everything else in the block

		if (scaled)
		{
			target.pop_scale();
		}
	}

} // namespace hb::client
