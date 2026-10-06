#pragma once

#include "events.h"
#include "screen.h" // screen_context (fonts, the live settings) + the event vocabulary
#include "text_box.h"

#include "shared/game/entity.h"  // game::faction - the speaker's side, for the traveler's tag
#include "shared/net/protocol.h" // chat_channel / chat_message / chat_text_size

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	// The log's row pitch in UI logical px; say_bubbles rides it too, so chat has one line density.
	inline constexpr int chat_line_height = 13;

	// The top-left FACTION LOG plus the INPUT LINE beneath it (.claude/design/plans/completed/chat_system.md,
	// phases 3+4). Say never enters the log; it goes straight to `m_on_say`.
	class chat_overlay
	{
	public:
		explicit chat_overlay(screen_context& context);

		// --- wire in ---

		// One broadcast line, the speaker's own copy included (the client never echoes locally). Faction
		// lines enter the retained log; say lines go to m_on_say.
		void receive(const hb::shared::net::chat_message& incoming);
		// The server refused the line we just sent (speaker only). EVERY reason renders as a muted notice,
		// even one the client already prevents: that arrival is client/server drift made visible.
		void reject(hb::shared::net::chat_reject reason);
		// Who is reading: id and name mark the viewer's OWN lines; a factioned side hides the traveler's tag.
		void set_viewer(std::uint32_t entity_id, std::string name, hb::shared::game::faction side);

		// --- wire out ---

		// The input line's send. The invoker is already consumed - `text` is what goes on the wire.
		std::function<void(hb::shared::net::chat_channel channel, const std::string& text)> m_on_send;
		// A say line, which never reaches the log. Unset = say is dropped.
		std::function<void(const hb::shared::net::chat_message& line)> m_on_say;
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
		void update(double step_seconds);
		void render(renderer& target);

	private:
		//========================================================================
		// geometry, in UI logical space (ui_width() x 480, never device px or a hardcoded 640)
		//========================================================================

		static constexpr int chat_anchor_x = 6;
		static constexpr int chat_anchor_y = 6;
		static constexpr int chat_log_default_width = 375;
		static constexpr int chat_log_default_height = 104;
		// the resize floor, which also clamps the column on a narrow window
		static constexpr int chat_log_min_width = 200;
		// the row count the DEFAULT height gives; a resized log shows height / chat_line_height
		static constexpr int chat_visible_rows_default = chat_log_default_height / chat_line_height;

		// the height bounds in rows (three to twenty), derived from the pitch so the two cannot disagree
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

		// retained lines; older ones fall off the front and are gone
		static constexpr std::size_t chat_history_limit = 200;

		// a line fades out of the overlay after this long (over the tail below); it stays scrollable
		static constexpr double chat_line_life_seconds = 30.0;
		static constexpr double chat_line_fade_seconds = 1.0;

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
		// the idle strength of the log box's background: dimmed, not gone, so the box stays findable.
		// 0.40 was measured against this world's dark palette (decisions/ui-palette.md).
		static constexpr double chat_scrim_dim_fraction = 0.40;

		// the pill and the input line stack UNDER the log, so typing grows the block downward
		static constexpr int chat_block_gap = 3;
		static constexpr int chat_pill_height = 14;
		static constexpr int chat_pill_pad_x = 6;
		// square: a radius on something 14 px tall reads as a smudge rather than a rounded box
		static constexpr int chat_pill_radius = 0;
		static constexpr int chat_input_height = 14;
		// between the chip's box and the field box (the field adds its own text inset inside that)
		static constexpr int chat_chip_gap = 5;
		static constexpr int chat_input_underline_height = 1;        // the gold hairline
		static constexpr std::uint8_t chat_input_cooling_alpha = 90; // the hairline while the cooldown runs

		// The channel chip: a BOXED uppercase word in the channel's colour, 1px square outline, set two px
		// smaller than the body so it reads as a label. Square; only the picker panel is rounded.
		static constexpr float chat_chip_face_height = 9.0f;
		static constexpr int chat_chip_pad_x = 3;
		static constexpr int chat_chip_border = 1;
		static constexpr int chat_chip_radius = 0;
		// 1 px clear of the 14px input row top and bottom, which keeps it off the gold hairline
		static constexpr int chat_chip_height = 12;

		// keeps a legitimate client under the server's limit (1 per 2s, burst 3), which refuses silently
		static constexpr double chat_send_cooldown_seconds = 2.0;

		//========================================================================
		// channel invokers
		//========================================================================

		// The channel is the FIRST CHARACTER, consumed the instant it is typed. ONE TABLE, not a rule
		// about the bang: a new channel is a new row here, never a second special case.
		struct channel_invoker
		{
			char character = '\0';
			hb::shared::net::chat_channel channel = hb::shared::net::chat_channel::say;
		};

		static constexpr std::array<channel_invoker, 1> chat_channel_invokers{{
			{'!', hb::shared::net::chat_channel::faction},
		}};

		// the row a character invokes, or nullptr; a linear scan, once per keystroke
		[[nodiscard]] static constexpr const channel_invoker* find_channel_invoker(char character)
		{
			for (const channel_invoker& row : chat_channel_invokers)
			{
				if (row.character == character)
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

		//========================================================================
		// the resize grip (.claude/design/plans/completed/chat_system.md, phase 6)
		//========================================================================

		// Hover-only, gold while held, double-click resets. Gated on chat_resizable: off hides it and
		// LOCKS the current size rather than resetting it.
		static constexpr int chat_grip_size = 9;
		static constexpr int chat_grip_notch_gap = 3; // pitch of the diagonal notch lines drawn in it
		static constexpr int chat_grip_notches = 3;
		static constexpr int chat_grip_notch_thickness = 1;
		static constexpr double chat_grip_double_click_seconds = 0.35;
		static constexpr double no_grip_click = -1.0; // m_last_grip_click before the first press

		//========================================================================
		// the emoji picker
		//========================================================================

		// A bare ':' opens it under the input line: six rows at a time, SHRINKING to fit the matches.
		static constexpr int chat_picker_row_height = 19;
		static constexpr int chat_picker_visible_rows = 6;
		static constexpr int chat_picker_pad_y = 3;
		static constexpr int chat_picker_radius = 4;
		static constexpr int chat_picker_row_inset = 2; // how far the selected row's wash sits inside the panel
		static constexpr int chat_picker_wheel_rows = 3;
		static constexpr int chat_picker_pad_left = 8;
		static constexpr int chat_picker_bar_inset = 3; // the scrollbar's clearance from the panel's edges

		// the glyph is centred in a FIXED column, so every ":shortcode:" label starts at the same x
		static constexpr int chat_picker_glyph_column = 16;
		static constexpr int chat_picker_glyph_gap = 10; // between that column and the ":shortcode:" label

		// one delimiter either side of a ":shortcode:"
		static constexpr std::size_t shortcode_delimiter_count = 2;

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
		static constexpr std::string_view id_chip_faction = "chat.chip.faction";
		static constexpr std::string_view id_chip_blocked = "chat.chip.faction_blocked";
		static constexpr std::string_view id_chip_dead = "chat.chip.dead";
		static constexpr std::string_view id_clear_hint = "chat.input.clear_channel";
		static constexpr std::string_view id_return_pill = "chat.log.return";
		// one line per chat_reject reason; an unrecognised byte falls to id_reject_unknown
		static constexpr std::string_view id_reject_rate_limited = "chat.rejected.rate_limited";
		static constexpr std::string_view id_reject_dead = "chat.rejected.dead";
		static constexpr std::string_view id_reject_no_faction = "chat.rejected.no_faction";
		static constexpr std::string_view id_reject_too_long = "chat.rejected.too_long";
		static constexpr std::string_view id_reject_empty = "chat.rejected.empty";
		static constexpr std::string_view id_reject_not_printable = "chat.rejected.not_printable";
		static constexpr std::string_view id_reject_bad_channel = "chat.rejected.bad_channel";
		static constexpr std::string_view id_reject_unknown = "chat.rejected.unknown";
		// appended once a SECOND refusal with the same reason folds into one notice, at this repeat count
		static constexpr std::string_view id_reject_repeat = "chat.rejected.repeat";
		static constexpr int chat_notice_first_repeat = 2;
		// the placeholder a lang.json line substitutes into; the pill splits on it so the count gets its own colour
		static constexpr std::string_view lang_placeholder = "{}";
		static constexpr int pill_unmeasured = -1; // m_pill_unseen before the pill is formatted

		//========================================================================
		// nested types
		//========================================================================

		// One received line, retained exactly as the wire delivered it; name and text are raw server content.
		struct chat_line
		{
			std::uint32_t speaker_id = 0;
			std::string speaker_name;
			hb::shared::game::faction speaker_side = hb::shared::game::faction::traveler;
			std::string text;
			bool own = false; // spoken by the viewer: the saturation-lifted shade
			// A SERVER NOTICE (a chat_rejected reason): ages and scrolls like chat, but takes no tag,
			// speaker or channel colour.
			bool notice = false;
			// Which refusal, and how many consecutive same-reason refusals folded into it. Only notices
			// ever collapse; two people saying "hi" is two lines.
			hb::shared::net::chat_reject notice_reason = hb::shared::net::chat_reject::rate_limited;
			int notice_repeats = 1;
			double age_seconds = 0.0;      // since it arrived - drives the fade out of the overlay
			std::vector<std::string> rows; // the composed tag + text, wrapped to the column; measured ONCE
		};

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
			int chip_column = 0; // reserved for the WIDEST channel chip BOX, so the field never moves
			int visible_rows = chat_visible_rows_default;
			// the scrollbar's parts, floored to whole DEVICE pixels for the live scale (see pixel_floor)
			int scroll_clear = chat_scroll_clear;
			int scrubber_width = chat_scroll_scrubber_width;
		};

		// the chip's word and ink for the current channel and viewer state
		struct channel_chip
		{
			std::string_view word;
			color ink{};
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
		// the keystroke after a leading backslash, which decides what it meant
		bool resolve_escape(char typed);
		bool arm_escape(char typed);
		[[nodiscard]] bool viewer_has_side() const;
		// the dead speak on neither channel, so the client refuses up front rather than start a cooldown
		[[nodiscard]] bool viewer_is_dead() const;
		// journal and log text for a channel, never shown
		[[nodiscard]] static std::string_view channel_name(hb::shared::net::chat_channel channel);

		//========================================================================
		// the retained store
		//========================================================================

		// "[Elvine] [Corwin]: text" for a traveler, "[Corwin]: text" for a factioned viewer.
		[[nodiscard]] std::string compose(const chat_line& line) const;
		void rewrap(chat_line& line, const chat_faces& faces);
		void rebuild_rows();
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
		// the stored size read back from client.json, clamped to what the grip could have made
		void load_log_size();
		// Clamps and stores the LOGICAL size, marking the layout dirty when it moved.
		void apply_log_size(int width, int height, int ui_width);
		// Writes the size to the game settings and persists them; at the end of a gesture, never per frame.
		void persist_log_size();
		void note_resize(std::string_view reason) const;

		//========================================================================
		// the emoji picker
		//========================================================================

		// Re-derives the picker from the field's value and caret after every edit.
		void update_picker();
		void show_picker(std::size_t anchor, const std::string& query, std::vector<std::size_t>&& matches);
		void close_picker(std::string_view reason);
		void move_picker_selection(int delta);
		void insert_picked();
		void click_picker(int pointer_x, int pointer_y);
		void scroll_picker(int wheel);
		[[nodiscard]] int picker_rows() const;
		// the ':' that opened the shortcode run ending at the caret, or npos
		[[nodiscard]] static std::size_t find_picker_anchor(const std::string& value, std::size_t caret);
		// whether the ':' at `anchor` closes a ":word:" run rather than opening a new one
		[[nodiscard]] static bool closes_shortcode_run(const std::string& value, std::size_t anchor);
		[[nodiscard]] static std::vector<std::size_t> match_shortcodes(const std::string& query);

		//========================================================================
		// input
		//========================================================================

		void open_input();
		void close_input();
		void submit();
		bool handle_input_event(const event& incoming, int pointer_x, int pointer_y);
		bool handle_input_key(const event& incoming);
		bool handle_picker_key(key_code key);
		void press_empty_backspace(bool repeat);
		bool handle_input_text(const event& incoming);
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
		void update_resize_drag(int pointer_x, int pointer_y);
		void update_scrubber_drag(int pointer_y, int scrollable);
		void update_fades(double step_seconds, int scrollable);
		[[nodiscard]] static double ease_toward(double current, double target, double step);

		//========================================================================
		// drawing
		//========================================================================

		// Measure and seat the pill and input row BEFORE drawing: the scrim must know where the block ends.
		void place_pill(const chat_faces& face_set);
		void place_input();
		// The log box, and while the input is open everything down to its hairline, as ONE rect.
		[[nodiscard]] rect scrim_area() const;

		void draw_scrim(renderer& target, const rect& area, double strength) const;
		void draw_log_rows(renderer& target, const chat_faces& face_set) const;
		void draw_scrollbar(renderer& target);
		void draw_grip(renderer& target);
		void draw_pill(renderer& target, const chat_faces& face_set);
		void draw_input(renderer& target, const chat_faces& faces);
		[[nodiscard]] channel_chip current_chip() const;
		void draw_chip(renderer& target, font& chip_face, const channel_chip& chip);
		void draw_picker(renderer& target, const chat_faces& faces);
		void draw_picker_row(renderer& target, const chat_faces& face_set, const std::string& shortcode,
		                     int codepoint, int row_y, bool selected) const;
		void draw_picker_scrollbar(renderer& target, int rows) const;
		[[nodiscard]] static int scrubber_height(int track_height, int visible_rows, int total_rows);

		//========================================================================
		// text helpers
		//========================================================================

		// No default case: every named reason is listed, and a byte outside the enum lands on the unknown line.
		[[nodiscard]] static std::string_view reject_word(hb::shared::net::chat_reject reason);
		// the bracket tag for a speaker's side; empty for anything that is not one of the two towns
		[[nodiscard]] static std::string_view side_word(hb::shared::game::faction side);
		// One lang.json line with one substitution; a malformed pattern falls back to the raw pattern.
		[[nodiscard]] static std::string format_one(std::string_view id, std::string_view value);
		[[nodiscard]] static std::uint8_t scaled_alpha(std::uint8_t base, double strength);
		[[nodiscard]] static color with_alpha(const color& base, std::uint8_t alpha);
		// ":shortcode:" - what the picker inserts and the wire carries, delimited in one place
		[[nodiscard]] static std::string wrap_shortcode(std::string_view shortcode);

		//========================================================================
		// state
		//========================================================================

		screen_context& m_context;

		std::deque<chat_line> m_lines;
		std::vector<row_ref> m_rows;

		std::uint32_t m_viewer_id = 0;
		std::string m_viewer_name;
		hb::shared::game::faction m_viewer_side = hb::shared::game::faction::traveler;

		// scroll state: rows above the bottom, 0 = live. Unseen counts MESSAGES, which is what the pill says.
		int m_scroll = 0;
		int m_unseen = 0;
		rect m_pill{};
		// The pill's line split at the count so only the COUNT draws gold; split from the lang.json pattern,
		// so a translation may put the number anywhere (or nowhere: then it is all prefix).
		std::string m_pill_prefix;
		std::string m_pill_count;
		std::string m_pill_suffix;
		int m_pill_unseen = pill_unmeasured; // the count the three parts were formatted + measured for
		// The pill's own hover (it sits below the log box, outside m_hovered). ARMED ON PRESS, ACTIVATED
		// ON RELEASE INSIDE, so the pressed look is on screen before the pill vanishes with the count.
		bool m_pill_hovered = false;
		bool m_pill_pressed = false;

		bool m_hovered = false;
		double m_scrollbar_alpha = 0.0;
		// the log box's background strength, eased on the scrollbar's cadence; starts dimmed, as an empty log is
		double m_scrim_alpha = chat_scrim_dim_fraction;
		bool m_dragging_scrubber = false;

		bool m_input_open = false;
		// LATCHED, not derived from the text: the invoker never reaches the field. Reset to say on open.
		hb::shared::net::chat_channel m_channel = hb::shared::net::chat_channel::say;
		// consecutive discrete backspaces on the empty faction line; any other input resets it
		int m_channel_clear_presses = 0;
		// A backslash just landed at position zero and the NEXT character decides what it meant. It lives
		// one keystroke, visible in the field the whole time, and any other input clears it.
		bool m_escape_pending = false;
		double m_cooldown_seconds = 0.0;
		text_box m_field;
		rect m_field_bounds{}; // what m_field was last seated at - set_bounds resets its horizontal scroll

		// The log's LOGICAL size from the grip, persisted to client.json and applied at boot whatever
		// chat_resizable says; ui_scale multiplies it at draw time.
		int m_log_width = chat_log_default_width;
		int m_log_height = chat_log_default_height;
		bool m_resizing = false;
		int m_resize_grab_x = 0;      // where the drag started, in chat space
		int m_resize_grab_y = 0;
		int m_resize_start_width = 0; // and what the box measured then
		int m_resize_start_height = 0;
		double m_grip_alpha = 0.0;    // the hover fade, on the scrollbar's own timing
		double m_clock_seconds = 0.0; // monotonic, for the grip's double-click window
		double m_last_grip_click = no_grip_click;

		// The live chat scale, and the debounced one the atlases are resolved at; metrics are logical either way.
		float m_scale = 1.0f;
		float m_font_scale = 1.0f;
		double m_scale_settle_seconds = 0.0;

		// --- the emoji picker ---
		bool m_picker_open = false;
		std::size_t m_picker_anchor = 0; // byte index of the ':' that opened it
		std::string m_picker_query;      // what has been typed since, lowercased shortcode characters
		std::vector<std::size_t> m_picker_matches; // indices into emoji_store::entries(), in file order
		int m_picker_selected = 0;
		int m_picker_scroll = 0; // index of the first visible row
		rect m_picker_panel{};   // measured in render, hit-tested on the next event
		rect m_picker_track{};

		block_layout m_layout;
		bool m_layout_dirty = true;
		int m_layout_ui_width = 0;
	};

} // namespace hb::client
