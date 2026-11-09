#pragma once

#include "chat_command_input.h"
#include "chat_item_links.h"  // HB-0844: links in chat lines
#include "events.h"
#include "chat_history_file.h" // line_channel + the on-disk store
#include "chat_message_face.h"  // the one message face size
#include "gm_tag_art.h"
#include "screen.h" // screen_context (fonts, the live settings) + the event vocabulary
#include "text_box.h"
#include "ui_badges.h"      // chip_height and the channel chip
#include "ui_chat_log.h"    // the log's row draw, shared with the chat dialog
#include "ui_command_palette.h" // the '/' palette, hint strip and grey completion (HB-0612)
#include "ui_list_popup.h"        // the list popups' direction and measures
#include "ui_emoji_picker.h"    // the ':' shortcode list
#include "ui_resize_grip.h" // the log's grip and its drag
#include "ui_return_pill.h"  // the "N new messages" pill
#include "whisper_book.h"    // the session's whispers, for the Messages pane (HB-0562)

#ifdef DEF_CLAUDE_TESTING
#include "agent_widget.h"
#endif

#include "shared/game/chat_command_id.h" // the command ids the client acts on itself
#include "shared/game/loc_reference.h" // argument_kind: the typed reply arguments (HB-0902)
#include "shared/game/entity.h"  // game::faction - the speaker's side, for the traveler's tag
#include "shared/net/protocol.h" // chat_channel / chat_message / chat_text_size
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <optional>
#include <span>
#include <vector>

namespace hb::client
{
	// The log's row pitch in UI logical px; say_bubbles rides it too, so chat has one line density.
	// (chat_line_height_for lives in chat_message_face.h with the face it is derived from)

	// The top-left FACTION LOG plus the INPUT LINE beneath it (.claude/design/plans/completed/chat_system.md,
	// phases 3+4). Say lines are STORED (the dialog's Local filter) but never drawn in this log; they also go to `m_on_say`.
	class chat_overlay
	{
	public:
		explicit chat_overlay(screen_context& context);
		~chat_overlay(); // saves the history

		using line_channel = chat_history_file::line_channel;

		// One received line, retained exactly as the wire delivered it; name and text are raw server content.
		struct chat_line
		{
			std::uint32_t speaker_id = 0;
			std::string speaker_name;
			hb::shared::game::faction speaker_side = hb::shared::game::faction::traveler;
			std::string text;
			bool own = false; // spoken by the viewer: the saturation-lifted shade
			bool speaker_gm = false; // HB-0479: sent in GM mode - the gm_tag leads the first row
			bool speaker_bot = false; // HB-0723: an MCP-driven testing agent - the bot_tag leads instead (GM wins)
			int gm_tag_width = 0;   // its drawn width at the face measured in rewrap (0 = none); measured ONCE
			// A SERVER NOTICE (a chat_rejected reason): ages and scrolls like chat, but takes no tag,
			// speaker or channel colour.
			bool notice = false;
			// Which refusal, and how many consecutive same-reason refusals folded into it. Only notices
			// ever collapse; two people saying "hi" is two lines.
			hb::shared::net::chat_reject notice_reason = hb::shared::net::chat_reject::rate_limited;
			int notice_repeats = 1;
			double age_seconds = 0.0;      // since it arrived - drives the fade out of the overlay
			// which channel it belongs to (the dialog's filters); a say line is stored but never drawn in the overlay
			line_channel channel = line_channel::faction;
			std::int64_t arrived_at = 0; // wall clock, unix seconds, shown HH:MM and the age the saved file cuts on
			std::string clock;           // that HH:MM, formatted once at arrival or load
			std::uint64_t serial = 0;    // unique per line and per edit of it: the dialog caches layouts by it
			// the composed tag + text as rich text, wrapped to the column; measured ONCE (HB-0481)
			rich_text::block laid;
		};

		// --- the history seam (HB-0561): the chat dialog reads the ONE store and sends through the ONE path ---

		[[nodiscard]] const std::deque<chat_line>& history() const
		{
			return m_lines;
		}
		// moves whenever a line is added, changed or the store is replaced; the dialog re-lays out on a change
		[[nodiscard]] std::uint64_t history_revision() const
		{
			return m_history_revision;
		}
		// the tag + text of a line as rich text, exactly what the overlay would draw
		[[nodiscard]] std::vector<rich_text::span> compose(const chat_line& line) const;
		// which channels the dialog shows; session-lived, so reopening it keeps the viewer's picks
		using filter_set = std::array<bool, chat_history_file::line_channel_count>;
		[[nodiscard]] const filter_set& history_filters() const
		{
			return m_history_filter;
		}
		void set_history_filter(line_channel channel, bool shown)
		{
			m_history_filter[static_cast<std::size_t>(channel)] = shown;
		}
		// the channel chip for the latched channel and viewer state
		struct channel_chip
		{
			std::string_view word;
			color ink{};
		};
		[[nodiscard]] channel_chip current_chip() const;
		// the chip of a '/' line (the one owner of its word and colour)
		[[nodiscard]] channel_chip command_chip() const;
		// appends the queued lines to the session file (also on a timer and on destruction)
		void flush_history();

		// --- the attached input (HB-0612): the chat dialog's message input runs this input line's own behaviour ---

		// The pieces an attached input owns: its field and its own picker and palette (drawn by it, in its direction),
		// and how to re-measure that palette after a pick, before the next frame.
		struct input_surface
		{
			text_box* field = nullptr;
			emoji_picker* picker = nullptr;
			command_palette* palette = nullptr;
			std::function<void()> remeasure;
			std::function<bool()> showing; // the input is on screen (its page is the one shown); unset = always
		};
		// While the dialog hides this block, every input decision (invokers, '/', ':', history, Tab, Enter, Escape, the
		// cooldown and the command request) runs on the attached field instead of the input line's.
		void attach_input(input_surface surface);
		// The dialog owning `field` is going: a live attached line is put away first. A no-op when `field` is not the
		// attached one (an older dialog never detaches a newer one's input).
		void detach_input(const text_box* field);
		[[nodiscard]] bool attached_input_open() const;
		// an input is attached and on screen (its dialog shows the page it sits on)
		[[nodiscard]] bool attached_input_showing() const;
		// Focuses the attached input, as Enter opens the input line; text already in the field is kept.
		void open_attached_input();
		// The attached field lost focus: the line is put down with its text kept (the command mode too).
		void blur_attached_input();
		// A key, typed text, or a pointer event over the attached picker / palette (in the dialog's own space), through
		// the input line's behaviour. A closed attached input takes Enter alone, which focuses it. true = consumed.
		bool handle_attached_event(const event& incoming);
		// a press landed on the attached field (the dialog placed the caret): an armed clear or escape ends there
		void attached_field_pressed();
		// the dialog's send button: the same submit as Enter
		void submit_attached();
		// --- what the attached input draws ---
		[[nodiscard]] bool command_mode() const
		{
			return m_command_mode;
		}
		[[nodiscard]] bool command_waiting() const
		{
			return m_command_pending_id != 0;
		}
		// one Backspace on the empty faction line has armed the channel clear (the hint shows in place of a placeholder)
		[[nodiscard]] bool channel_clear_armed() const
		{
			return m_channel_clear_presses > 0;
		}
		// the typed text's colour: where the line will land (faction or say)
		[[nodiscard]] color input_ink() const;
		// the hairline under an input row: its thickness in chat units
		[[nodiscard]] static constexpr int input_hairline_height()
		{
			return chat_input_underline_height;
		}
		// What both inputs draw around their field: the armed-clear hint in the empty field, the grey completion after
		// the caret, and the gold hairline (dimmed while the send cooldown runs) at `hairline`. `units` is a chat length in
		// the surface's units (1 on the input line; the dialog draws at another density).
		void draw_input_marks(renderer& target, font& body, const text_box& field, const rect& hairline,
		                      float units = 1.0f) const;
		// the strip over / under the input: sending, the refusal, or the live parse error; empty = nothing to say
		[[nodiscard]] std::string_view command_strip_text() const;
		// the grey completion after the caret of the live input (empty when there is none)
		[[nodiscard]] std::string_view command_ghost() const;
		// the emoji row pitch in chat units for a chat font offset, so the dialog's picker rows match the input line's
		[[nodiscard]] static int picker_row_height_for(int face_offset)
		{
			return std::max(chat_picker_stock_row_height, chat_line_height_for(face_offset) + chat_picker_pitch_extra);
		}
		// Rebuilds `palette` for the live input's typed line when anything it depends on moved; a no-op otherwise.
		void refresh_palette(command_palette& palette, const command_palette::faces& face_set,
		                     const list_popup_metrics& metrics, float scale, int width);

		// --- item links (HB-0844) ---

		[[nodiscard]] chat_link_book& links()
		{
			return m_links;
		}
		[[nodiscard]] const chat_link_book& links() const
		{
			return m_links;
		}
		// Shift+click on an item with the input open: puts the copy's [item:<uiid>] token at the caret. false = the
		// input is closed, the line already has the most distinct links, or the field refused the room.
		bool insert_item_link(std::uint32_t uiid);

		// --- whispers (HB-0562) ---

		// the session's conversations; the Messages pane reads them and marks them read
		[[nodiscard]] whisper_book& whispers()
		{
			return m_whispers;
		}
		[[nodiscard]] const whisper_book& whispers() const
		{
			return m_whispers;
		}
		// the viewer's own character name (the sender shown on their own bubbles)
		[[nodiscard]] const std::string& viewer_name() const
		{
			return m_viewer_name;
		}
		// The Messages pane's send: the same gates as the input line (the cooldown, said on the status feed), then the
		// wire. true = it went out.
		bool send_whisper(const std::string& target, const std::string& text);
		// Asks the server which correspondents are online; a no-op inside min_presence_query_seconds of the last ask
		// (the server's bucket) or with no correspondents.
		void request_presence();

		// --- wire in ---

		// One broadcast line, the speaker's own copy included (the client never echoes locally). Faction
		// lines enter the retained log; say lines go to m_on_say.
		void receive(const hb::shared::net::chat_message& incoming);
		// The server refused the line we just sent (speaker only). EVERY reason renders as a muted notice,
		// even one the client already prevents: that arrival is client/server drift made visible.
		void reject(hb::shared::net::chat_reject reason);
		// HB-0562: a whisper to us, or the echo of one we sent: a whisper line in the log and a line in its conversation
		void receive_whisper(const hb::shared::net::whisper_message& incoming);
		// our whisper reached nobody: a system notice naming why
		void receive_undelivered(const hb::shared::net::whisper_undelivered& notice);
		// the online flag per asked correspondent
		void receive_presence(const hb::shared::net::whisper_presence& answer);
		// Who is reading: id and name mark the viewer's OWN lines; a factioned side hides the traveler's tag.
		void set_viewer(std::uint32_t entity_id, std::string name, hb::shared::game::faction side);
		// HB-0479: the viewer is in GM mode - the faction channel opens whatever the side (the server's rule too)
		void set_viewer_gm(bool gm_mode);

		// --- wire out ---

		// The input line's send. The invoker is already consumed - `text` is what goes on the wire.
		std::function<void(hb::shared::net::chat_channel channel, const std::string& text)> m_on_send;
		// HB-0562: a whisper line out (the whisper channel and the Messages pane), and a presence query out
		std::function<void(const std::string& target, const std::string& text)> m_on_whisper;
		std::function<void(const std::vector<std::string>& names)> m_on_presence_query;
		// HB-0478 command mode. The cached command list for this session (nullptr = none held), the localized
		// text for a cache key, and the request out. A '/' line never reaches m_on_send.
		std::function<const chat_command_defs*()> m_commands;
		std::function<std::string(const std::string& key)> m_resolve_text;
		// HB-0902: a typed reply argument (kind, internal value) -> its cached name, raw value when not localized
		std::function<std::string(hb::shared::game::loc_reference::argument_kind kind, const std::string& value)>
			m_resolve_argument;
		// HB-0570: the item / creature value lists for the palette (a parameter's own choices need no provider)
		chat_value_provider m_value_candidates;
		// HB-0593: the input closed; server-backed value lists are dropped so the next command asks afresh
		std::function<void()> m_on_command_closed;
		// HB-0593: a server-backed value list arrived; the panel rebuilds on its next refresh
		void values_changed();
		// HB-0529: sends the request under this request_id; false = nothing went out (no link), so nothing waits
		std::function<bool(std::uint16_t command_id, std::uint16_t request_id, const std::vector<std::string>& args)>
			m_on_command;
		// the unknown-invoker notice code, and the codes whose {0} is a name_key to localize


		// The server's answer to command request `request_id` (HB-0529): text from chatcmd.notice.<code>,
		// {0}..{3} = args. A reply to anything but the request the input waits on is stale: an ok still reaches
		// m_on_status, an error is dropped. The waiting request's ok closes the input and goes to m_on_status
		// (the status feed, HB-0480); its error keeps the line and shows under the input, never in the log.
		void receive_command_result(std::uint16_t request_id, std::uint16_t code, const std::vector<std::string>& args);
		// Where a command's ok reply goes; unset = into the log like an error.
		std::function<void(std::string text)> m_on_status;

		// A say line, which never reaches the log. Unset = say is dropped.
		std::function<void(const hb::shared::net::chat_message& line)> m_on_say;
		// HB-0479: the gm_tag art drawn before a GM-mode speaker's line (nullable: no tag drawn)
		gm_tag_art* m_gm_tag = nullptr;
		gm_tag_art* m_bot_tag = nullptr; // HB-0723: the same, for a bot speaker
#ifdef DEF_CLAUDE_TESTING
		bool m_staff_tags_hidden = false; // HB-0871: bridge set_staff_tags - no chat tag is drawn
#endif
		// The tag art leading `line` (nullptr: none).
		[[nodiscard]] gm_tag_art* tag_for(const chat_line& line) const
		{
#ifdef DEF_CLAUDE_TESTING
			if (m_staff_tags_hidden)
			{
				return nullptr;
			}
#endif
			if (line.speaker_gm)
			{
				return m_gm_tag;
			}
			return line.speaker_bot ? m_bot_tag : nullptr;
		}
		// Is the viewer DEAD? A predicate, because death and revive are set in several places in the world
		// screen and a pushed flag that missed one would be worse than none. Unset = alive.
		std::function<bool()> m_viewer_dead;

		[[nodiscard]] bool input_open() const
		{
			return m_input_open;
		}

		// Returns true when the event was CONSUMED. An open input line consumes every key and text event,
		// so the world's single-letter hotkeys cannot fire while someone is typing.
		bool handle_event(const event& incoming);
		// a modal took the pointer: a grip drag ends where it is, and the pill, scrubber and drag-select let go
		void cancel_press();
		void update(double step_seconds);
		void render(renderer& target);
		// The player is winding up a spell: the scrim stands down so the casting view stays clear (HB-0494).
		void set_casting(bool casting) { m_casting = casting; }
		// The chat dialog is open: the block fades out (and takes no input or hover) and fades back in when it
		// closes. An open input line is put away, since the dialog has its own. Cheap to call every frame.
		void set_hidden_by_dialog(bool hidden);
		// The log size is the character's profile's: restored at world entry (0 = never set, clamped to the grip's
		// range) and handed to the sink when a resize gesture ends.
		void restore_log_size(int width, int height);
		void set_log_size_sink(std::function<void(int, int)> sink) { m_log_size_sink = std::move(sink); }
		// hidden, fading out, or not yet faded back in: no input and no hover
		[[nodiscard]] bool yielding() const { return m_hidden_by_dialog || m_presence < chat_ready_presence; }

	private:
		//========================================================================
		// geometry, in UI logical space (ui_width() x 480, never device px or a hardcoded 640)
		//========================================================================

		static constexpr double full_alpha = 1.0; // a row's ink already carries its fade
		static constexpr int chat_anchor_x = 6;
		static constexpr int chat_anchor_y = 6;
		static constexpr int chat_log_default_width = 375;
		static constexpr int chat_log_default_rows = 8;
		static constexpr int chat_log_default_height = chat_line_height * chat_log_default_rows;
		// the resize floor, which also clamps the column on a narrow window
		static constexpr int chat_log_min_width = 200;
		// the row count the DEFAULT height gives; a resized log shows height / the live pitch (m_line_pitch)
		static constexpr int chat_visible_rows_default = chat_log_default_rows;

		// the height bounds in rows (three to twenty) at the stock pitch: px bounds, so a bigger chat font shows fewer rows
		static constexpr int chat_log_min_rows = 3;
		static constexpr int chat_log_max_rows = 20;
		static constexpr int chat_log_min_height = chat_line_height * chat_log_min_rows;
		static constexpr int chat_log_max_height = chat_line_height * chat_log_max_rows;
		// The live width ceiling is a FRACTION of the window (60% of the ~853-wide 16:9 view is the spec's
		// 512), which keeps the box clear of the minimap and the action bar at every size.
		static constexpr float chat_log_max_width_fraction = 0.60f;
		// the absolute ceiling on a STORED width, so a hand-edited client.json cannot exceed what the grip makes
		static constexpr int chat_log_max_width = 512;

		// A SECURITY control, not typography: only a message's first row may touch the left edge, so a
		// continuation row cannot be crafted to read as a fresh "[Name]:" line from another player.
		static constexpr int chat_hanging_indent = 10;

		// Retained lines; older ones fall off the front and are gone. Say lines are stored now too (the dialog's
		// Local filter) and share the cap.
		static constexpr std::size_t chat_history_limit = 500;
		// A full store drops its oldest line of this channel first (a say flood must not push out the faction and
		// system history), and only falls back to the oldest line when none is left.
		static constexpr line_channel chat_first_evicted = line_channel::say;
		// queued history lines are appended to disk this long after the first change (a throttle, never per frame)
		static constexpr double chat_history_save_seconds = 30.0;
		// the most unwritten lines kept (a long outage drops the oldest rather than growing without bound)
		static constexpr std::size_t max_pending_history = 3000;

		// a line fades out of the overlay after this long (over the tail below); it stays scrollable
		static constexpr double chat_line_life_seconds = 30.0;
		static constexpr double chat_line_fade_seconds = 1.0;
		static constexpr double chat_dialog_fade_seconds = 0.2; // the block's fade out / in around the chat dialog
		// the block takes the pointer and the keyboard again only once it has faded back in this far, so an input
		// line is never live while invisible; the 2% left is below what the eye separates
		static constexpr double chat_ready_presence = 0.98;

		// A 4-wide track, a 2-wide scrubber with 1 px clear each side, floored at 8 tall. The track is
		// geometry only in the log (gutter + drag hit-test) and is never painted; the picker paints its own.
		static constexpr int chat_scroll_track_width = 4;
		static constexpr int chat_scroll_scrubber_width = 2;
		static constexpr int chat_scroll_clear = 1;
		static constexpr int chat_scroll_min_scrubber = 8;
		static constexpr int chat_scroll_gutter = chat_scroll_track_width + 2; // track + the text's clearance
		static constexpr double chat_scrollbar_fade_seconds = 0.14;
		static constexpr int chat_scroll_wheel_rows = 3; // rows one wheel notch moves

		// the scrim: solid for the left part, then ramped to nothing in steps (fill_rect has no gradient)
		static constexpr int chat_scrim_steps = 24;
		static constexpr float chat_scrim_hold_fraction = 0.5f;

		// the pill and the input line stack UNDER the log, so typing grows the block downward
		static constexpr int chat_block_gap = 3;
		// the input row at the stock chat face; it never shrinks below this (the kit chip needs it), and grows with
		// the live pitch by the room it has past the stock pitch (m_input_height, HB-0610)
		static constexpr int chat_input_stock_height = 14;
		static constexpr int chat_input_pitch_extra = chat_input_stock_height - chat_line_height;
		// clear space between the chip's right edge and where the typed text and caret start
		static constexpr int chat_chip_text_gap = 4;
		static constexpr int chat_input_underline_height = 1;        // the gold hairline

		// The channel chip is the kit's (ui_badges.h): chip_height sits 1 px clear of the stock input row top and
		// bottom, which keeps it off the gold hairline; a taller row centres it.

		// keeps a legitimate client under the server's limit (1 per 2s, burst 3), which refuses silently
		static constexpr double chat_send_cooldown_seconds = 2.0;
		// the same refusal is not announced again inside this window (a held key or a quick retry)
		static constexpr double chat_refusal_quiet_seconds = 1.5;
		// sent lines kept for Up/Down recall this session (HB-0495); the oldest falls off past this
		static constexpr std::size_t chat_input_history_limit = 50;

		//========================================================================
		// channel invokers
		//========================================================================

		// The channel is the FIRST CHARACTER, consumed the instant it is typed. ONE TABLE, not a rule
		// about the bang: a new channel is a new row here, never a second special case.
		struct channel_invoker
		{
			char character = '\0';
			hb::shared::net::chat_channel channel = hb::shared::net::chat_channel::say;
			// HB-0508: the channel stays selected for later lines until another is invoked or the empty-line
			// clear drops it; sticky unless a row opts out (the whisper keeps its target the same way)
			bool sticky = true;
		};

		// a row with no character is entered another way (the whisper, by the /to command), never by typing
		static constexpr char no_invoker = '\0';

		static constexpr std::array<channel_invoker, 2> chat_channel_invokers{{
			{'!', hb::shared::net::chat_channel::faction},
			{no_invoker, hb::shared::net::chat_channel::whisper},
		}};

		// whether the invoked channel survives into the next line (HB-0508); the default channel has no row
		[[nodiscard]] static constexpr bool channel_is_sticky(hb::shared::net::chat_channel channel)
		{
			for (const channel_invoker& row : chat_channel_invokers)
			{
				if (row.channel == channel)
				{
					return row.sticky;
				}
			}
			return false;
		}

		// the row a character invokes, or nullptr; a linear scan, once per keystroke
		[[nodiscard]] static constexpr const channel_invoker* find_channel_invoker(char character)
		{
			for (const channel_invoker& row : chat_channel_invokers)
			{
				if (row.character != no_invoker && row.character == character)
				{
					return &row;
				}
			}
			return nullptr;
		}

		// A backslash at POSITION ZERO escapes an invoker, so a say line can begin with one; anywhere
		// else it is ordinary text. This is what keeps the invoker table cheap to extend.
		static constexpr char chat_invoker_escape = '\\';

		// what a leading backslash may guard; anything else leaves both characters as typed
		[[nodiscard]] static constexpr bool is_escapable(char character)
		{
			return character == chat_invoker_escape || find_channel_invoker(character) != nullptr;
		}

		// DISCRETE backspaces on an empty line that clear the channel; auto-repeat counts for none, so a
		// held key stops dead instead of silently dropping the line to say.
		static constexpr int chat_channel_clear_presses = 2;

		// the armed-clear hint's inset: the field's text inset plus clearance so the caret misses its glyph
		static constexpr int chat_input_hint_inset = 9;
		// the clearance part alone, in chat units, so a surface at another density scales it (HB-0612)
		static constexpr int chat_input_hint_clearance = chat_input_hint_inset - text_box::text_pad_x;

		//========================================================================
		// the resize grip (.claude/design/plans/completed/chat_system.md, phase 6)
		//========================================================================

		// Hover-only, gold while held, double-click resets. Gated on chat_resizable: off hides it and
		// LOCKS the current size rather than resetting it.
		// The grip and its drag are the kit's (ui_resize_grip.h).
		static constexpr double chat_grip_double_click_seconds = 0.35;
		static constexpr double no_grip_click = -1.0; // m_last_grip_click before the first press

		//========================================================================
		// the emoji picker
		//========================================================================

		// A bare ':' opens it under the input line (the kit's emoji_picker, measured by list_popup_metrics).
		// a row at the stock chat face; like the input row it floors here (the emoji face is fixed) and grows with the
		// live pitch (m_picker_row_height, HB-0610)
		static constexpr int chat_picker_stock_row_height = list_popup_metrics::stock_row_height;
		static constexpr int chat_picker_pitch_extra = chat_picker_stock_row_height - chat_line_height;

		//========================================================================
		// ui scale
		//========================================================================

		// how long the chat scale must hold still before the atlases re-resolve; a colour emoji bake is
		// expensive, so a swept scale must not bake at every step
		static constexpr double chat_scale_settle_seconds = 0.25;
		// below this the scale scope is not pushed at all, so the default 100% frame regresses nothing
		static constexpr float chat_scale_epsilon = 0.001f;
		static constexpr float chat_min_scale = 0.01f; // guards the divisions pulling a pointer back through scale

		//========================================================================
		// lang.json ids
		//========================================================================

		// Brackets and side words are client UI strings; the name and text inside them stay raw.
		static constexpr std::string_view id_tag_side = "chat.tag.side";
		static constexpr std::string_view id_tag_speaker = "chat.tag.speaker";
		// the existing world.faction words, so a "[Aresden]" tag cannot drift from the hover nameplate's
		static constexpr std::string_view id_side_aresden = "world.faction.aresden";
		static constexpr std::string_view id_side_elvine = "world.faction.elvine";
		static constexpr std::string_view id_chip_say = "chat.chip.say";
		static constexpr std::string_view id_chip_command = "chat.chip.command";
		// HB-0478: chatcmd.notice.<code> is the template per wire code
		static constexpr std::string_view id_command_notice_prefix = "chatcmd.notice.";
		static constexpr std::uint16_t command_code_ok = 0;       // chat_command_notice::ok
		// HB-0479: an ok whose arguments[0] carries this prefix names its own loc key in place of chatcmd.notice.0
		static constexpr std::string_view command_key_prefix = "chatcmd.";
		// HB-0634: the server's contract key for a /reply ok, with the target's name in arguments[1]; the channel
		// retargets to whisper them
		// lang-ok: matched against the server's key in arguments[0]; the server owns its text (migration 0108)
		static constexpr std::string_view command_key_reply_ok = "chatcmd.reply.ok";
		static constexpr std::size_t reply_ok_target_index = 1;
		static constexpr std::uint16_t command_code_unknown = 1;  // chat_command_notice::unknown_command
		static constexpr std::uint16_t command_code_failed = 6;   // chat_command_notice::command_failed
		static constexpr std::string_view id_command_failed_reason = "chatcmd.notice.6_reason"; // "... failed: {0}"
		static constexpr std::uint16_t command_code_missing = 2;  // chat_command_notice::missing_argument
		static constexpr std::uint16_t command_code_bad_value = 3; // chat_command_notice::bad_value
		static constexpr std::size_t command_notice_max_args = 4;
		// HB-0529: the strip's "sending" state (the palette's own texts live with it, ui_command_palette.h)
		static constexpr std::string_view id_command_sending = "chat.command.sending";
		static constexpr std::size_t command_recent_limit = 5;  // recently used commands listed first
		// HB-0479: the gap between the gm_tag and the line it leads
		static constexpr int gm_tag_gap = 2;
		// the chat gm_tag stands this share of the text height, centred on the row (user, 2026-10-12: 25% smaller,
		// twice - 0.75 x 0.75)
		static constexpr float gm_tag_height_share = 0.5625f;
		[[nodiscard]] static int gm_tag_height(int line_height)
		{
			return static_cast<int>(std::lround(static_cast<float>(line_height) * gm_tag_height_share));
		}
		static constexpr std::string_view id_chip_faction = "chat.chip.faction";
		static constexpr std::string_view id_chip_blocked = "chat.chip.faction_blocked";
		static constexpr std::string_view id_chip_dead = "chat.chip.dead";
		// HB-0562: the whisper channel's chip ("To {}"), the log tags each way, and the undelivered notices
		static constexpr std::string_view id_chip_whisper = "chat.chip.whisper";
		static constexpr std::string_view id_tag_whisper_from = "chat.tag.whisper_from";
		static constexpr std::string_view id_tag_whisper_to = "chat.tag.whisper_to";
		static constexpr std::string_view id_whisper_not_online = "chat.whisper.not_online";
		static constexpr std::string_view id_whisper_no_such_character = "chat.whisper.no_such_character";
		static constexpr std::string_view id_whisper_to_self = "chat.whisper.to_self";
		static constexpr std::string_view id_whisper_undelivered = "chat.whisper.undelivered";
		// "/to" takes the name alone: the invoker and one word; more is refused with this hint (user, 2026-10-16)
		static constexpr std::string_view id_whisper_to_name_only = "chat.whisper.to_name_only";
		static constexpr std::size_t to_command_words = 2;
		// the /to command's id: the server's chat_command_id::to (hb_world chat_commands.id). The client runs it
		// itself - it only enters the whisper channel - so it never goes on the wire.
		static constexpr std::uint16_t command_id_whisper_to = static_cast<std::uint16_t>(hb::shared::game::chat_command_id::to);
		// the server's presence bucket refills one ask per 5 s; the client never asks faster
		static constexpr double min_presence_query_seconds = 5.0;
		static constexpr std::string_view id_clear_hint = "chat.input.clear_channel";
		static constexpr std::string_view id_return_pill = "chat.log.return";
		// the count's slot in that template, either spelling the parser accepts
		static constexpr std::array<std::string_view, 2> return_pill_slots{"{}", "{0}"};
		// one line per chat_reject reason; an unrecognised byte falls to id_reject_unknown
		static constexpr std::string_view id_reject_rate_limited = "chat.rejected.rate_limited";
		static constexpr std::string_view id_reject_dead = "chat.rejected.dead";
		static constexpr std::string_view id_reject_no_faction = "chat.rejected.no_faction";
		static constexpr std::string_view id_reject_too_long = "chat.rejected.too_long";
		static constexpr std::string_view id_reject_empty = "chat.rejected.empty";
		static constexpr std::string_view id_reject_not_printable = "chat.rejected.not_printable";
		static constexpr std::string_view id_reject_bad_channel = "chat.rejected.bad_channel";
		static constexpr std::string_view id_reject_command_as_chat = "chat.rejected.command_as_chat";
		static constexpr std::string_view id_reject_unknown = "chat.rejected.unknown";
		// appended once a SECOND refusal with the same reason folds into one notice, at this repeat count
		static constexpr std::string_view id_reject_repeat = "chat.rejected.repeat";
		static constexpr int chat_notice_first_repeat = 2;
		static constexpr int pill_unmeasured = -1; // m_pill_unseen before the pill is formatted

		//========================================================================
		// nested types
		//========================================================================

		// One drawable row: its message and which wrapped row of it. Rebuilt when the store or column moves.
		struct row_ref
		{
			std::uint32_t message = 0;
			std::uint32_t row = 0;
		};

		// The three faces at the CURRENT chat scale, never stored: the cache may re-bake or evict a lazy
		// size between frames (font_cache.h).
		struct chat_faces
		{
			font& body;
			font& emoji;
			font& chip; // the smaller face the boxed channel chip is set in
		};

		// Everything static for a (column size, viewer side) pair; rebuilt only when one moves.
		struct block_layout
		{
			rect log{};    // the log column
			rect text{};   // the log minus the scrollbar gutter: the wrap column
			rect track{};  // the scrollbar track
			rect grip{};   // the resize handle in the log's bottom-right corner
			rect input{};  // the input row (chip + field)
			rect chip{};   // the channel chip's outlined box inside that row (y placed per frame)
			rect field{};  // the text_box bounds inside the input row
			int chip_column = 0; // the CURRENT channel chip's box width, measured when its label changes
			int visible_rows = chat_visible_rows_default;
			// the scrollbar's parts, floored to whole DEVICE pixels for the live scale (see pixel_floor)
			int scroll_clear = chat_scroll_clear;
			int scrubber_width = chat_scroll_scrubber_width;
		};

		//========================================================================
		// channel + identity
		//========================================================================

		// Latches the channel and clears any armed backspace; `reason` is journalled, never shown.
		void set_channel(hb::shared::net::chat_channel channel, std::string_view reason);
		// Journals an input-line decision that did NOT move the channel. A no-op outside a testing build.
		void note_channel(std::string_view reason) const;
		// A typed character offered to the invoker table and the escape first; true = fully handled here.
		bool handle_invoker_text(char typed);
		// a typed line in command mode: resolve the invoker, answer an unknown one locally, send the rest
		void submit_command(const std::string& typed);
		// HB-0562: /to <name> - the whisper channel latches on that name, and the line stays open on it
		void enter_whisper(const std::string& target);
		// the channel half of enter_whisper; HB-0634 /reply uses it alone, leaving the input as it is
		void retarget_whisper(const std::string& target, std::string_view reason);
		// the whisper target and its chip text, formatted once per target
		void set_whisper_target(std::string target);
		// the shared send gate: the local cooldown (said on the status feed when `announce`)
		[[nodiscard]] bool cooldown_allows(bool announce);
		// the space-separated words in a typed line
		[[nodiscard]] static std::size_t word_count(std::string_view typed);
		// the text checks both inputs share (the server's empty / '/' / printable rules): nullopt = it may go out
		[[nodiscard]] static std::optional<hb::shared::net::chat_reject> local_text_refusal(std::string_view text);
		// a fresh line carries the latched channel: a sticky one, and a whisper only while it has a target
		[[nodiscard]] bool carries_channel() const;
		// the whisper target a remembered line keeps: the channel's name on the whisper channel, none elsewhere
		[[nodiscard]] std::string recorded_target() const;
		// the notice text for an undelivered whisper
		[[nodiscard]] static std::string undelivered_text(const hb::shared::net::whisper_undelivered& notice);
		// the localized text of a command notice (the shared formatting of the server's and the local verdicts)
		[[nodiscard]] std::string format_command_notice(std::uint16_t code, const std::vector<std::string>& args) const;
		void note_recent_command(std::uint16_t command_id);
#ifdef DEF_CLAUDE_TESTING
	public:
		// HB-0529 bridge surface: the input line, the palette rows (the pick marked), the hint / error strip, the
		// grey ghost and (HB-0612) the emoji rows, so a test reads what the player would
		void agent_widgets(std::vector<agent_widget>& out) const;

	private:
#endif
		// HB-0902: the reply's arguments with each well-formed typed token swapped for its localized name
		[[nodiscard]] std::vector<std::string> resolve_typed_arguments(const std::vector<std::string>& wire_args) const;
		// the ok line of a reply: its own cached text when it names a key, else the generic notice
		[[nodiscard]] std::string command_ok_text(const std::vector<std::string>& args) const;
		// a command text's {0}..{3} filled from `values` (extra placeholders stay empty)
		[[nodiscard]] static std::string fill_command_slots(std::string_view pattern, std::span<const std::string> values);
		// a local system line (a notice that is not a chat_reject)
		void append_system_line(std::string text);
		// a command reply's line: an ok to m_on_status when wired, anything else to the log
		void deliver_command_line(std::uint16_t code, std::string text);
		// HB-0479 command panel: the input line's own palette, rebuilt only when the typed line, the list or the scale moves
		void refresh_command_panel(const chat_faces& face_set);
		// the palette's faces and the picker's, from the block's three
		[[nodiscard]] static command_palette::faces palette_faces(const chat_faces& face_set);
		// Up/Down/Tab/Enter while the live palette lists matches; true = consumed
		bool handle_command_key(key_code key);
		// puts a picked row's line in the live field (a command word, or a value in place) and re-measures the palette
		void apply_command_pick(std::string line);
		void draw_command_panel(renderer& target, const chat_faces& face_set);
		// where the input line's list popups hang: under its gold hairline, the log's width
		[[nodiscard]] list_popup_anchor own_list_popup_anchor() const;
		// the keystroke after a leading backslash, which decides what it meant
		bool resolve_escape(char typed);
		bool arm_escape(char typed);
		[[nodiscard]] bool viewer_has_side() const;
		// a side, or GM mode (HB-0479): may this viewer speak on the faction channel?
		[[nodiscard]] bool viewer_may_speak_faction() const;
		// the dead speak on neither channel, so the client refuses up front rather than start a cooldown
		[[nodiscard]] bool viewer_is_dead() const;
		// journal and log text for a channel, never shown
		[[nodiscard]] static std::string_view channel_name(hb::shared::net::chat_channel channel);

		//========================================================================
		// the retained store
		//========================================================================

		// (compose, the "[Elvine] [Corwin]: text" line, is public: the dialog draws the same text)
		[[nodiscard]] static rich_text::faces rich_faces(const chat_faces& face_set);
		void rewrap(chat_line& line, const chat_faces& faces);
		void rebuild_rows();
		// a character entering the world starts a session: its own new file, and a sweep of expired ones
		void begin_session();
		// queues a new line for the session file
		void queue_for_disk(const chat_line& line);
		// the dialog redraws when this changes
		void bump_history_revision();
		[[nodiscard]] static chat_history_file::entry disk_entry(const chat_line& line);
		// a folded repeat notice: the disk record carries the new count
		void requeue_folded_notice(const chat_line& line);
		[[nodiscard]] bool history_has_unwritten() const
		{
			return !m_history_pending.empty() || m_held_notice.has_value();
		}
		// drops lines past the cap, say lines first
		void trim_to_limit();
		// the previous line the overlay shows: the last one that is not a say line
		[[nodiscard]] chat_line* last_overlay_line();
		// The one path every arriving line takes: wrap, push, trim to the cap, and hold a scrolled reader.
		void append_line(chat_line&& line);
		// Folds a refusal into the line before it when that is a notice with the same reason.
		bool fold_repeat_notice(hb::shared::net::chat_reject reason);
		// The notice line for a refusal, with the repeat count once more than one has folded into it.
		[[nodiscard]] static std::string notice_text(hb::shared::net::chat_reject reason, int repeats);

		//========================================================================
		// ui scale
		//========================================================================

		// Picks up the live chat scale and arms the atlas re-resolve; called from every entry point.
		void sync_scale();
		// the debounced re-resolve, once the scale has held still
		void settle_font_scale(double step_seconds);
		// The body, emoji and chip faces at the SETTLED scale (scale 1 lands on the pinned entries).
		[[nodiscard]] chat_faces faces();
		// HB-0610: picks up a changed chat font offset and re-wraps every retained line once (never per frame)
		void sync_face();
		// A logical length widened to at least one whole DEVICE pixel, so a 1px border survives 50%.
		[[nodiscard]] int pixel_floor(int logical) const;
		// A window-logical coordinate pulled back through the block's scale scope about `anchor`.
		[[nodiscard]] int to_chat(int logical, int anchor) const;

		//========================================================================
		// layout, scroll and the resize grip
		//========================================================================

		void ensure_layout(renderer& target, const chat_faces& face_set);
		[[nodiscard]] int max_scroll() const;
		[[nodiscard]] int scroll_track_width() const;
		[[nodiscard]] double row_alpha(const chat_line& line) const;
		// Chat to read right now: a visible row not yet aged out, or a reader scrolled into the history.
		[[nodiscard]] bool has_live_text() const;
		void return_to_current();
		// the pill is on screen (placed during render, so empty until the first frame that draws it)
		[[nodiscard]] bool pill_shown() const;
		[[nodiscard]] bool resize_allowed() const;
		// the live width ceiling: a fraction of ui_width(), so it scales with the window
		[[nodiscard]] int max_log_width(int ui_width) const;
		// Clamps and stores the LOGICAL size, marking the layout dirty when it moved.
		void apply_log_size(int width, int height, int ui_width);
		// Hands the size to the log-size sink; at the end of a gesture, never per frame.
		void persist_log_size();
		void note_resize(std::string_view reason) const;

		//========================================================================
		// the emoji picker
		//========================================================================

		// Re-derives the live picker from the live field's value and caret after every edit.
		void update_picker();
		// a shortcode went in: the commit clicks like any widget activation
		void picked_emoji(bool inserted);

		//========================================================================
		// the live input: the input line's own pieces, or the attached dialog input's (HB-0612)
		//========================================================================

		// the dialog hides the block and has an input attached: every input decision runs on its pieces
		[[nodiscard]] bool using_attached() const
		{
			return m_hidden_by_dialog && m_attached.field != nullptr;
		}
		[[nodiscard]] text_box& live_field() const;
		[[nodiscard]] emoji_picker& live_picker() const;
		[[nodiscard]] command_palette& live_palette() const;
		// the input line itself is open (not the attached input)
		[[nodiscard]] bool own_input_open() const
		{
			return m_input_open && !using_attached();
		}
		// a key or typed text through the live input; the shared core of both inputs
		bool handle_input_keyboard(const event& incoming);

		//========================================================================
		// input
		//========================================================================

		void open_input();
		void close_input();
		void submit();
		// the send tail both input paths share: dead / side / cooldown gates, the wire, the history and the cooldown
		// `announce` puts a refusal the player can fix (dead, no side) on the status feed; the input line only shows its chip
		bool transmit(const std::string& payload, bool announce = false);
		// says a local refusal on the status feed, unless the same reason was said within chat_refusal_quiet_seconds
		void announce_refusal(hb::shared::net::chat_reject reason);
		// a local refusal: the status feed, else the log
		void report_command_error(std::string text);
		// Backspace on an empty line: leaves command mode, or two discrete presses drop a latched channel to say
		void press_empty_backspace(bool repeat);
		// HB-0495: one sent line, as it was typed - its channel, and whether it was a command (no '/' kept)
		struct sent_line
		{
			hb::shared::net::chat_channel channel = hb::shared::net::chat_channel::say;
			bool command = false;
			std::string text;
			std::string whisper_target; // the whisper channel's name (empty on every other channel)

			[[nodiscard]] bool operator==(const sent_line&) const = default;
		};
		// records a sent line, a repeat of the newest stored once
		void remember_sent(sent_line line);
		// Up (-1) / Down (+1) through the history; Down past the newest puts the draft back
		void recall_history(int step);
		// puts a line in the field (caret at its end), in its channel or command mode
		void apply_line(const sent_line& line);
		// the command list is listing matches, so the arrows are its
		[[nodiscard]] bool command_list_open() const;
		bool handle_input_event(const event& incoming, int pointer_x, int pointer_y);
		bool handle_input_key(const event& incoming);
		bool handle_input_text(const event& incoming);
		// a pointer event over the live palette (hover, click) or the live picker / palette (press, wheel)
		bool handle_list_popup_pointer(const event& incoming, int pointer_x, int pointer_y);
		bool handle_input_press(int pointer_x, int pointer_y);
		bool handle_log_pointer(const event& incoming, int pointer_x, int pointer_y);
		bool press_log(int pointer_x, int pointer_y);
		void press_grip(int pointer_x, int pointer_y);
		bool release_log(int pointer_x, int pointer_y);
		void end_resize();
		void release_pill(int pointer_x, int pointer_y);
		bool wheel_log(int wheel, int pointer_x, int pointer_y);

		//========================================================================
		// update
		//========================================================================

		void update_hover(int pointer_x, int pointer_y);
		// HB-0844: the link under the pointer in the log (if any) is the hovered one
		void update_link_hover(int pointer_x, int pointer_y);
		// HB-0844: a link's drawn name changed (an answer landed): every line carrying a link is laid out again
		void relayout_linked_lines();
		void update_resize_drag(int pointer_x, int pointer_y);
		void update_scrubber_drag(int pointer_y, int scrollable);
		void update_fades(double step_seconds, int scrollable);
		[[nodiscard]] static double ease_toward(double current, double target, double step);

		//========================================================================
		// drawing
		//========================================================================

		// Measure and seat the pill and input row BEFORE drawing: the scrim must know where the block ends.
		void place_pill(const chat_faces& face_set);
		void place_input(const chat_faces& face_set);
		void measure_channel_chip(const chat_faces& face_set);
		// The log box, and while the input is open everything down to its hairline, as ONE rect.
		[[nodiscard]] rect scrim_area() const;

		void draw_scrim(renderer& target, const rect& area, double strength) const;
		void draw_log_rows(renderer& target, const chat_faces& face_set) const;
		void draw_scrollbar(renderer& target);
		void draw_grip(renderer& target);
		void draw_pill(renderer& target, const chat_faces& face_set);
		void draw_input(renderer& target, const chat_faces& faces);
		void draw_channel_chip(renderer& target, font& chip_face, const channel_chip& chip);
		void draw_picker(renderer& target, const chat_faces& faces);

		//========================================================================
		// text helpers
		//========================================================================

		// No default case: every named reason is listed, and a byte outside the enum lands on the unknown line.
		[[nodiscard]] static std::string_view reject_word(hb::shared::net::chat_reject reason);
		// the bracket tag for a speaker's side; empty for anything that is not one of the two towns
		[[nodiscard]] static std::string_view side_word(hb::shared::game::faction side);

		//========================================================================
		// state
		//========================================================================

		screen_context& m_context;

		std::deque<chat_line> m_lines;
		std::uint64_t m_history_revision = 0;
		std::uint64_t m_next_serial = 1;
		filter_set m_history_filter{true, true, true, true};
		bool m_history_write_failed = false; // a failed write is reported once, not at every retry
		// the session's character, its file, and the lines not yet appended to it (the game never reads the file back)
		std::string m_history_owner;
		std::filesystem::path m_history_file;
		std::vector<chat_history_file::entry> m_history_pending;
		// the newest notice line, held back until its repeat run ends or the next flush so its "(xN)" count is final
		std::optional<chat_history_file::entry> m_held_notice;
		bool m_history_overflow_logged = false;
		double m_history_save_countdown = 0.0;
		std::vector<row_ref> m_rows;

		std::uint32_t m_viewer_id = 0;
		std::string m_viewer_name;
		hb::shared::game::faction m_viewer_side = hb::shared::game::faction::traveler;

		// scroll state: rows above the bottom, 0 = live. Unseen counts MESSAGES, which is what the pill says.
		int m_scroll = 0;
		int m_unseen = 0;
		return_pill m_pill; // the kit's return pill: its text, size, hover and press live there
		// The pill's line split at the count so only the COUNT draws gold; split from the lang.json pattern,
		// so a translation may put the number anywhere (or nowhere: then it is all prefix).
		int m_pill_unseen = pill_unmeasured; // the count the three parts were formatted + measured for
		// The pill's own hover (it sits below the log box, outside m_hovered). ARMED ON PRESS, ACTIVATED
		// ON RELEASE INSIDE, so the pressed look is on screen before the pill vanishes with the count.

		bool m_hovered = false;
		double m_scrollbar_alpha = 0.0;
		// the log box's background strength, eased on the line fade's cadence; an empty log has none (HB-0494)
		double m_scrim_alpha = 0.0;
		bool m_casting = false; // a spell is winding up; set by the screen every frame
		// since the box was last used (hovered - which covers the wheel and clicks - scrolled, or typed in); faded
		// lines show again while it is in use and age out on the usual delay after (HB-0494). Starts long past it.
		double m_since_interaction = chat_line_life_seconds + chat_line_fade_seconds;
		bool m_dragging_scrubber = false;

		bool m_input_open = false;
		// '/' was consumed at position zero: Enter resolves the line as a command, never as chat
		bool m_command_mode = false;
		// the invoker as typed on the last command we sent: the server's unknown_command reply carries no arguments
		std::string m_last_command_invoker;
		std::deque<sent_line> m_history;  // oldest first
		int m_history_cursor = -1;        // the recalled entry; -1 = not cycling (arrows go to the command list)
		sent_line m_history_draft;        // what was being typed when cycling began
		// LATCHED, not derived from the text: the invoker never reaches the field. Reset to say on open.
		hb::shared::net::chat_channel m_channel = hb::shared::net::chat_channel::say;
		// HB-0562: who the whisper channel sends to, and its chip text ("To <name>"), formatted when it changes
		std::string m_whisper_target;
		std::string m_whisper_chip;
		whisper_book m_whispers;
		chat_link_book m_links;
		std::uint64_t m_links_revision = 0; // the book's revision the linked lines were laid out at
		double m_last_presence_query = -min_presence_query_seconds; // m_clock_seconds of the last ask
		// consecutive discrete backspaces on the empty faction line; any other input resets it
		int m_channel_clear_presses = 0;
		// A backslash just landed at position zero and the NEXT character decides what it meant. It lives
		// one keystroke, visible in the field the whole time, and any other input clears it.
		bool m_escape_pending = false;
		double m_cooldown_seconds = 0.0;
		bool m_hidden_by_dialog = false;
		double m_presence = 1.0; // 0..1 multiplier on everything the block draws, eased toward the dialog's state
		double m_refusal_quiet_seconds = 0.0;
		hb::shared::net::chat_reject m_refusal_quiet_reason = hb::shared::net::chat_reject::empty;
		text_box m_field;
		std::string m_chip_word; // the label chip_column was measured for; empty forces a re-measure
		rect m_field_bounds{}; // what m_field was last seated at - set_bounds resets its horizontal scroll

		// The log's LOGICAL size from the grip, kept in the character profile and applied at world entry whatever
		// chat_resizable says; ui_scale multiplies it at draw time.
		std::function<void(int, int)> m_log_size_sink;
		int m_log_width = chat_log_default_width;
		int m_log_height = chat_log_default_height;
		resize_drag m_resize; // the grip's drag, in chat space
		double m_grip_alpha = 0.0;    // the hover fade, on the scrollbar's own timing
		double m_clock_seconds = 0.0; // monotonic, for the grip's double-click window
		double m_last_grip_click = no_grip_click;

		// The live chat scale, and the debounced one the atlases are resolved at; metrics are logical either way.
		float m_scale = 1.0f;
		float m_font_scale = 1.0f;
		double m_scale_settle_seconds = 0.0;
		// the chat font offset the lines are wrapped for, and the row pitch derived from it (chat_message_face.h)
		int m_face_offset = chat_font_offset_default;
		int m_line_pitch = chat_line_height;
		// the typed line's band and the picker's rows, derived from m_line_pitch in sync_face (never per frame)
		int m_input_height = chat_input_stock_height;
		int m_picker_row_height = chat_picker_stock_row_height;

		// --- the command request (HB-0529): the request the input waits on (0 = none), the next id to send, and the line
		// under the input ---
		std::uint16_t m_command_pending_id = 0;
		std::uint16_t m_next_request_id = 1;
		std::string m_command_error;         // the localized refusal, shown under the input while the line stays
		std::string m_command_error_value;   // the field text the refusal was about; editing the line clears it
		std::vector<std::uint16_t> m_command_recent; // command ids, newest first
		// moves when a value list arrives or the recents change: every palette rebuilds on its next refresh
		std::uint64_t m_palette_revision = 0;
		// format_command_notice, as the palette's live-error source
		std::function<std::string(std::uint16_t code, const std::vector<std::string>& args)> m_notice_format;
		bool m_viewer_gm = false;        // HB-0479: set_viewer_gm

		// --- the input line's own list popups (HB-0612: the kit's), and the attached dialog input ---
		emoji_picker m_picker;
		command_palette m_palette;
		list_popup_metrics m_list_popup_metrics{}; // the overlay's measures: scrollbar parts pixel-floored, rows on the live pitch
		input_surface m_own_surface;     // the input line's own pieces
		input_surface m_attached;        // the chat dialog's (empty = none attached)
		// the attached line was only blurred (a click elsewhere), not put away: focusing it again keeps its mode and
		// channel, where a put-away line starts afresh as open_input does (HB-0508)
		bool m_attached_blurred = false;

		block_layout m_layout;
		bool m_layout_dirty = true;
		int m_layout_ui_width = 0;
		int m_layout_ui_height = 0; // the UI view's height, so the lists hanging down stop at the window bottom
	};

} // namespace hb::client
