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

	//============================================================================
	// the overlay's logical geometry (.claude/design/plans/completed/chat_system.md)
	//============================================================================

	// Everything below is authored in the client's UI LOGICAL space - ui_width() x 480 - never device
	// pixels and never against a hardcoded 640. The overlay anchors to the top-left corner, so the only
	// thing ui_width() decides today is how much room the column is allowed (the clamp in ensure_layout).
	inline constexpr int chat_anchor_x = 6;
	inline constexpr int chat_anchor_y = 6;
	inline constexpr int chat_log_default_width = 375;
	inline constexpr int chat_log_default_height = 104;
	// The resize floor/ceiling. The floor is also what clamps the column on a narrow window.
	inline constexpr int chat_log_min_width = 200;
	inline constexpr int chat_line_height = 13;
	// 104 / 13 = the 8 rows the default height shows. With the grip in, the visible-row count stops being a
	// constant and becomes height / chat_line_height - this is only what the DEFAULT height gives.
	inline constexpr int chat_visible_rows_default = chat_log_default_height / chat_line_height;

	// The height bounds, in rows rather than in pixels: three lines to twenty, which is 39 to 260 logical.
	// Derived from the row pitch so the two can never disagree about what "three lines" means.
	inline constexpr int chat_log_min_rows = 3;
	inline constexpr int chat_log_max_rows = 20;
	inline constexpr int chat_log_min_height = chat_line_height * chat_log_min_rows;
	inline constexpr int chat_log_max_height = chat_line_height * chat_log_max_rows;
	// The width CEILING is a FRACTION of the window rather than a number, so it still means something at
	// 4K: 60% of ui_width() is the 512 the spec names, at the ~853-wide 16:9 UI view. It also keeps the box
	// clear of the minimap and the action bar at every window size, so their draw order never comes up.
	inline constexpr float chat_log_max_width_fraction = 0.60f;
	// ...and the ABSOLUTE ceiling on a STORED width, which the fraction resolves to at 16:9. The live resize
	// is bounded by the fraction (a narrow window lowers it further); this is what a value coming back from
	// client.json is clamped to, so a hand-edited or stale file can never produce a box the grip could not
	// have made - a window wide enough to make the fraction exceed 512 must not turn that into a legal size.
	inline constexpr int chat_log_max_width = 512;

	// A wrapped row is indented by this much, and only a message's FIRST row may touch the left edge.
	// This is a SECURITY control, not typography: a continuation row starting at column zero can be
	// crafted to read as a fresh "[Name]:" line from another player.
	inline constexpr int chat_hanging_indent = 10;

	// How many lines the log retains. Lines beyond this fall off the front and are gone.
	inline constexpr std::size_t chat_history_limit = 200;

	// A line fades OUT OF THE OVERLAY after this long (over the fade tail below) and is then only
	// reachable by scrolling - it stays in the retained history either way.
	inline constexpr double chat_line_life_seconds = 30.0;
	inline constexpr double chat_line_fade_seconds = 1.0;

	// The scrollbar: a 4-wide track carrying a 2-wide scrubber with 1 logical px clear each side, the
	// scrubber floored at 8 tall. It is invisible at rest, fades in over ~140ms on hover, and stays up
	// the whole time the log is scrolled off the bottom.
	//
	// The TRACK is geometry only in the log: it reserves the gutter and it is what a scrubber drag hit-tests
	// against, but nothing paints it (ui_colors.h). The picker paints its own.
	inline constexpr int chat_scroll_track_width = 4;
	inline constexpr int chat_scroll_scrubber_width = 2;
	inline constexpr int chat_scroll_clear = 1;
	inline constexpr int chat_scroll_min_scrubber = 8;
	inline constexpr int chat_scroll_gutter = chat_scroll_track_width + 2; // track + the text's clearance
	inline constexpr double chat_scrollbar_fade_seconds = 0.14;
	inline constexpr int chat_scroll_wheel_rows = 3; // rows one wheel notch moves

	// The dark scrim under the text: solid for the left part of the column, then ramped to nothing at the
	// right edge in this many steps (fill_rect has no gradient, and a texture for a wash this small is not
	// worth a bake).
	inline constexpr int chat_scrim_steps = 24;
	inline constexpr float chat_scrim_hold_fraction = 0.5f;

	// THE SCRIM IS THE LOG BOX'S BACKGROUND - covers the WHOLE box at whatever size the grip left it, not
	// just the rows carrying text, and stays DIMMED rather than gone when idle so the box is still findable.
	// 0.40 was MEASURED against this world's dark palette, not guessed - see RATIONALE TO FILE.
	inline constexpr double chat_scrim_dim_fraction = 0.40;

	// The "return to current" pill and the input line stack UNDER the log, in that order: typing grows
	// the block downward and the history never moves.
	inline constexpr int chat_block_gap = 3;
	inline constexpr int chat_pill_height = 14;
	inline constexpr int chat_pill_pad_x = 6;
	// SQUARE, like the chip and unlike the picker panel: the pill is a small control sitting against the
	// log's own square corner, and a radius on something 14 logical px tall reads as a smudge rather than
	// as a rounded box.
	inline constexpr int chat_pill_radius = 0;
	inline constexpr int chat_input_height = 14;
	// Between the channel chip's BOX and the field box; the field adds its own small text inset inside that,
	// so the gap you see is a little wider than this number.
	inline constexpr int chat_chip_gap = 5;
	inline constexpr int chat_input_underline_height = 1; // the gold hairline
	inline constexpr std::uint8_t chat_input_cooling_alpha = 90; // the hairline while the cooldown runs

	// The channel chip is a BOXED uppercase word in the channel's own colour: a 1px square outline, 3
	// logical px of padding each side, on a face two px smaller than the body so it reads as a label on the
	// line rather than as the first word of it. Square deliberately - the picker panel is the only rounded
	// thing in the block.
	inline constexpr float chat_chip_face_height = 9.0f;
	inline constexpr int chat_chip_pad_x = 3;
	inline constexpr int chat_chip_border = 1;
	inline constexpr int chat_chip_radius = 0;
	// The outline's box inside the 14px input row: 1 logical px of clearance top and bottom, which also
	// keeps it off the gold hairline under the row.
	inline constexpr int chat_chip_height = 12;

	// The local send cooldown. The server rate-limits at 1 per 2s with a burst of 3 and never replies to a
	// refusal, so this exists to keep a legitimate client from ever reaching that limit.
	inline constexpr double chat_send_cooldown_seconds = 2.0;

	// The channel is the FIRST CHARACTER, and it is CONSUMED THE INSTANT IT IS TYPED - an invoker at
	// position zero flips the chip and never appears in the field, so there is no stray character on screen
	// and no wait to see which channel you are on.
	//
	// THIS IS ONE TABLE, NOT A RULE ABOUT THE BANG. Guild, party and whisper are coming, and adding one
	// must mean adding a ROW here - never re-deciding this interaction and never a second special case
	// beside the first. '!' is simply the only entry today.
	struct channel_invoker
	{
		char character;
		hb::shared::net::chat_channel channel;
	};

	inline constexpr std::array<channel_invoker, 1> chat_channel_invokers{{
		{'!', hb::shared::net::chat_channel::faction},
	}};

	// The row a character invokes, or nullptr when it invokes nothing. A linear scan is the whole lookup
	// and stays the whole lookup however long the table gets: this runs once per keystroke.
	[[nodiscard]] constexpr const channel_invoker* find_channel_invoker(char character)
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

	// A BACKSLASH ESCAPES AN INVOKER, so a say line CAN begin with one when that is what the player meant:
	// '\' then '!' sends a literal '!' on say. It is special at POSITION ZERO ONLY and only before an
	// invoker or another backslash - a backslash anywhere else in a message is ordinary text and is never
	// touched, because people type backslashes and a chat message is not a programming language.
	//
	// This is what keeps the table above cheap to extend: without it, every character promoted to an
	// invoker would be one more that a say line could never start with.
	inline constexpr char chat_invoker_escape = '\\';

	// What a leading backslash may guard. Anything else means nothing was being escaped, so both
	// characters stay exactly as typed.
	[[nodiscard]] constexpr bool is_escapable(char character)
	{
		return character == chat_invoker_escape || find_channel_invoker(character) != nullptr;
	}

	// ...and clearing the channel again takes this many DISCRETE backspace presses on an empty field, with
	// auto-repeat counting for none of them. Holding backspace to wipe a message has to stop dead at the
	// channel: a repeat that ran past the end of the text would silently drop the line to say, and the next
	// thing typed would go to the whole street instead of the faction. That is the mistake the chip exists
	// to prevent, so the two presses are the point rather than a nicety.
	inline constexpr int chat_channel_clear_presses = 2;

	// Where the armed-clear hint starts inside the empty field: the field's own text inset plus enough
	// clearance that the caret never sits on the hint's first glyph.
	inline constexpr int chat_input_hint_inset = 9;

	//============================================================================
	// the resize grip (.claude/design/plans/completed/chat_system.md, phase 6)
	//============================================================================

	// A square handle in the log's bottom-right corner. Hover-only, like the scrollbar, so the window is
	// still fully transparent at rest; gold while held; double-click resets to the default size. Gated on
	// the chat_resizable game setting - off hides it and LOCKS the current size rather than resetting it.
	inline constexpr int chat_grip_size = 9;
	inline constexpr int chat_grip_notch_gap = 3; // pitch of the diagonal notch lines drawn in it
	inline constexpr int chat_grip_notches = 3;
	inline constexpr double chat_grip_double_click_seconds = 0.35;

	//============================================================================
	// the emoji picker
	//============================================================================

	// A bare ':' opens it under the input line. Six rows at a time, scrolling for the rest of the set;
	// every keystroke filters and the panel SHRINKS to fit its matches, so two matches is a two-row panel
	// rather than six rows of empty.
	inline constexpr int chat_picker_row_height = 19;
	inline constexpr int chat_picker_visible_rows = 6;
	inline constexpr int chat_picker_pad_y = 3;
	inline constexpr int chat_picker_radius = 4;
	inline constexpr int chat_picker_row_inset = 2;  // how far the selected row's wash sits inside the panel
	inline constexpr int chat_picker_wheel_rows = 3;

	// A row's padding is ASYMMETRIC on purpose: 8 on the left, 12 on the right so the label clears the
	// panel's own scrollbar rather than running under it.
	inline constexpr int chat_picker_pad_left = 8;
	inline constexpr int chat_picker_pad_right = 12;
	inline constexpr int chat_picker_bar_inset = 3; // the scrollbar's clearance from the panel's edges

	// THE GLYPH SITS IN A FIXED COLUMN, CENTRED IN IT - not at its own measured width plus a gap. Emoji are
	// variable-width, so a measured layout starts every ":shortcode:" at a different x and the list reads as
	// ragged text rather than as two columns. A fixed column is what makes the labels line up.
	inline constexpr int chat_picker_glyph_column = 16;
	inline constexpr int chat_picker_glyph_gap = 10; // between that column and the ":shortcode:" label

	//============================================================================
	// ui scale
	//============================================================================

	// How long the effective chat scale must hold still before the block re-resolves its font atlases at
	// the new density. A COLOUR emoji atlas is expensive to bake (font_cache.h), so a scale that is being
	// swept through its presets must not bake at every step on the way.
	inline constexpr double chat_scale_settle_seconds = 0.25;

	//============================================================================
	// the retained store
	//============================================================================

	// One received line, retained exactly as the wire delivered it. The name and the text are RAW
	// server-authored content and are never localized - only the bracket punctuation, the side words and
	// the channel chips come from lang.json.
	//
	// This is the unit phases 5 and 6 build on: the bubble director takes the same fields off `on_say`
	// (say lines never enter this store - they are ephemeral today), and the history dialog, when it
	// lands, reads this deque rather than minting a second one.
	struct chat_line
	{
		std::uint32_t speaker_id = 0;
		std::string speaker_name;
		hb::shared::game::faction speaker_side = hb::shared::game::faction::traveler;
		std::string text;
		bool own = false;              // spoken by the viewer: the saturation-lifted shade
		// A SERVER NOTICE rather than something somebody said (a chat_rejected reason). It shares the store
		// so it ages, scrolls and is retained like everything else - but it takes no tag, no speaker and no
		// channel colour, because a refusal that looked like chat would read as a message from nobody.
		bool notice = false;
		// ...and which refusal it is, plus how many CONSECUTIVE refusals with that same reason folded into
		// it. The server sends one chat_rejected per refused message, so a burst over the rate limit arrives
		// as up to three identical notices in a row; they collapse into one line carrying a count instead.
		// Meaningless unless `notice` is set. ONLY notices ever collapse - two people saying "hi" is two
		// lines, and two DIFFERENT reasons are two notices.
		hb::shared::net::chat_reject notice_reason = hb::shared::net::chat_reject::rate_limited;
		int notice_repeats = 1;
		double age_seconds = 0.0;      // since it arrived - drives the fade out of the overlay
		std::vector<std::string> rows; // the composed tag + text, wrapped to the column; measured ONCE
	};

	//============================================================================
	// the overlay
	//============================================================================

	// The top-left FACTION LOG plus the INPUT LINE beneath it (.claude/design/plans/completed/chat_system.md, phases 3+4).
	// It carries faction chat only; say never appears in it and is handed straight to `on_say`.
	//
	// Owned by in_game_screen, which routes chat_message into receive(), points on_send at its send
	// helper, and draws this UNDER the HUD and the dialog windows (the draw order in the spec).
	class chat_overlay
	{
	public:
		explicit chat_overlay(screen_context& context);

		// --- wire in ---

		// One broadcast line, the speaker's own copy included (the client never echoes locally, so this is
		// the single path every message renders through). Faction lines enter the retained log; say lines
		// go to on_say and are otherwise dropped.
		void receive(const hb::shared::net::chat_message& incoming);

		// The server refused the line we just sent, and this is why - sent to the SPEAKER ONLY, never
		// broadcast. Rendered as one muted notice in the log.
		//
		// EVERY reason is rendered, including the ones the client already prevents locally. That is the whole
		// point of the notice: the client mirrors most of these rules, so a legitimate player rarely sees one -
		// and a reason arriving for a rule we thought we enforced is exactly the client/server drift that the
		// dead case proved is otherwise invisible. An unrecognised reason byte renders too.
		void reject(hb::shared::net::chat_reject reason);

		// Who is reading. The id and the name decide which lines are the viewer's OWN; the side decides
		// whether the traveler's "[Aresden]" / "[Elvine]" tag is drawn at all - a factioned viewer only
		// ever receives their own side's lines and renders no faction tag.
		void set_viewer(std::uint32_t entity_id, std::string name, hb::shared::game::faction side);

		// --- wire out ---

		// The input line's send. The leading '!' is already consumed - `text` is what goes on the wire.
		std::function<void(hb::shared::net::chat_channel channel, const std::string& text)> on_send;
		// Phase 5's seam: a say line, which never reaches the log. Unset today, so say is dropped, which
		// is exactly what "say is ephemeral for now" means.
		std::function<void(const hb::shared::net::chat_message& line)> on_say;
		// Is the viewer DEAD? A predicate rather than a pushed flag, because death and revive are set in
		// several places in the world screen and a chip that missed one of them would be worse than no chip
		// at all. The server refuses chat from a dead player on BOTH channels; this is what lets the client
		// say so up front instead of letting Enter swallow the line. Unset = alive (menus, tests).
		std::function<bool()> viewer_dead;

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
		// One drawable row: which retained message it belongs to and which of that message's wrapped rows
		// it is. Rebuilt whenever the store or the column changes - never per frame.
		struct row_ref
		{
			std::uint32_t message = 0;
			std::uint32_t row = 0;
		};

		// The three faces the block draws with, resolved together for the CURRENT chat scale. Held for the
		// call that asked for them and never stored: the cache may re-bake or evict a lazy size between
		// frames (font_cache.h), so every entry point re-resolves rather than caching a pointer.
		struct chat_faces
		{
			font& body;
			font& emoji;
			font& chip; // the smaller face the boxed channel chip is set in
		};

		// The measured block. Everything static for a given (column size, viewer side) pair lives here and
		// is rebuilt only when one of those moves - a resize included, which is why the grip marks the
		// layout dirty rather than patching a rect.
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

		// Latches the input line's channel and clears any armed backspace with it. `reason` names what moved
		// it ("open", "invoker", "backspace") and is journalled, never shown.
		void set_channel(hb::shared::net::chat_channel channel, std::string_view reason);
		// Records an input-line decision that did NOT move the channel, onto the same chat_channel event:
		// where a backspace on the empty faction line landed ("armed", "repeat_ignored"), and what a leading
		// backslash turned out to mean ("escape_armed", "escaped", "escape_literal"). Both rules are then
		// assertable from the journal rather than by pixel-hunting. A no-op outside a testing build.
		void note_channel(std::string_view reason) const;
		// One typed character offered to the invoker table and the escape BEFORE the field sees it. Returns
		// true when the keystroke was fully dealt with here and must not reach the field as well.
		bool handle_invoker_text(char typed);
		// Whether the viewer may speak on the faction channel at all.
		[[nodiscard]] bool viewer_has_side() const;
		// ...and whether they may speak at all. The dead speak on neither channel: the server refuses it
		// outright, so the client refuses it up front rather than starting a cooldown on a line nobody hears.
		[[nodiscard]] bool viewer_is_dead() const;

		// "[Elvine] [Corwin]: text" for a traveler, "[Corwin]: text" for a factioned viewer.
		[[nodiscard]] std::string compose(const chat_line& line) const;
		void rewrap(chat_line& line, const chat_faces& faces);
		void rebuild_rows();

		// Wraps an already-composed line, pushes it, trims the history to chat_history_limit, rebuilds the row
		// index, and - only when the reader has scrolled back - holds their position and counts the arrival as
		// unseen. Every arriving line (a chat message, a refusal notice) takes this one path, so the history cap
		// and the scroll hold cannot drift apart between them.
		void append_line(chat_line&& line);

		// --- ui scale -------------------------------------------------------------------------------
		// Picks up the live effective chat scale and arms the atlas re-resolve when it moved. Called from
		// every entry point, because a pointer hit-test outside render needs the same scale the draw used.
		void sync_scale();
		// The body + colour emoji faces at the SETTLED scale (font_cache's lazy path, which lands back on
		// the pinned screen-density entries whenever that scale is 1).
		[[nodiscard]] chat_faces faces();
		// A logical length widened until it is at least one whole DEVICE pixel at the current scale. The
		// scrollbar's 1px clear border is half a pixel at 50% and simply vanishes without this.
		[[nodiscard]] int pixel_floor(int logical) const;
		// A pointer position in the window's logical space, pulled back through the block's scale scope so
		// it can be tested against the block's own (unscaled) rects.
		[[nodiscard]] int to_chat_x(int logical_x) const;
		[[nodiscard]] int to_chat_y(int logical_y) const;

		void ensure_layout(renderer& target, const chat_faces& face_set);
		[[nodiscard]] int max_scroll() const;
		[[nodiscard]] double row_alpha(const chat_line& line) const;
		// Whether there is CHAT TO READ right now: a row inside the visible band that has not aged out, or a
		// reader scrolled up into the history. One of the two things that holds the scrim at full strength.
		[[nodiscard]] bool has_live_text() const;
		void return_to_current();
		// Whether the pill is on screen at all, which is what its hover/press tracking is gated on. It is
		// placed during render, so the rect is empty until the first frame that draws it.
		[[nodiscard]] bool pill_shown() const;
		// The notice line one refusal reason renders as, with the repeat count appended once it has folded
		// more than one refusal into it. One place, so an appended notice and a collapsed one can never
		// disagree about the wording.
		[[nodiscard]] static std::string notice_text(hb::shared::net::chat_reject reason, int repeats);

		void open_input();
		void close_input();
		void submit();

		// --- the resize grip ------------------------------------------------------------------------
		[[nodiscard]] bool resize_allowed() const;
		// The live width ceiling: a fraction of ui_width(), so it scales with the window.
		[[nodiscard]] int max_log_width(int ui_width) const;
		// Clamps and stores a size, marking the layout dirty when it actually moved. The clamp applies to
		// the STORED logical value, never to the scaled one.
		void apply_log_size(int width, int height, int ui_width);
		// Writes the current size into the game settings and asks the application to persist them. Called
		// when a drag ENDS and on the double-click reset - never per frame during a drag, which would rewrite
		// client.json continuously for the length of a gesture.
		void persist_log_size();

		// --- the emoji picker -----------------------------------------------------------------------
		// Re-derives the picker from the field's value and caret after every edit: which ':' opened it,
		// what has been typed since, and which authored shortcodes still match. Closes it when nothing
		// does, when the token just completed, or when the caret left the run.
		void update_picker();
		void close_picker(std::string_view reason);
		void move_picker_selection(int delta);
		void insert_picked();
		[[nodiscard]] int picker_rows() const;

		// Measures + seats the pill and the input row BEFORE anything is drawn, because the scrim has to
		// know where the block ends before it can cover it.
		void place_pill(const chat_faces& face_set);
		void place_input();
		// What the scrim covers: the log box, and - while the input line is OPEN - everything down to the
		// gold hairline under the field. ONE rect, so the log and the field read as one surface rather than
		// as two bands with a gap between them.
		[[nodiscard]] rect scrim_area() const;

		void draw_scrim(renderer& target, const rect& area, double strength) const;
		void draw_scrollbar(renderer& target);
		void draw_grip(renderer& target);
		void draw_pill(renderer& target, const chat_faces& face_set);
		void draw_input(renderer& target, const chat_faces& faces);
		void draw_picker(renderer& target, const chat_faces& faces);

		// --- lang.json ids. Bracket punctuation and side words are CLIENT-authored UI strings; the player
		// name and message text inside them are server-authored content and stay raw. ---
		static constexpr std::string_view id_tag_side = "chat.tag.side";
		static constexpr std::string_view id_tag_speaker = "chat.tag.speaker";
		// the side words are the EXISTING world.faction ids (in_game_screen.cpp, faction_label) - chat mints
		// no chat.side.* pair of its own, so a "[Aresden]" tag cannot drift from the hover nameplate's
		static constexpr std::string_view id_side_aresden = "world.faction.aresden";
		static constexpr std::string_view id_side_elvine = "world.faction.elvine";
		static constexpr std::string_view id_chip_say = "chat.chip.say";
		static constexpr std::string_view id_chip_faction = "chat.chip.faction";
		static constexpr std::string_view id_chip_blocked = "chat.chip.faction_blocked";
		static constexpr std::string_view id_chip_dead = "chat.chip.dead";
		static constexpr std::string_view id_clear_hint = "chat.input.clear_channel";
		static constexpr std::string_view id_return_pill = "chat.log.return";
		// one line per chat_reject reason, INCLUDING the ones the client already refuses locally - those are
		// exactly the arrivals that mean client and server have drifted, and a silent one would hide it. An
		// unrecognised byte falls to id_reject_unknown.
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
		// the placeholder a lang.json line substitutes a value into; the pill splits on this so the COUNT can
		// draw in its own colour without deciding where in the sentence it goes
		static constexpr std::string_view lang_placeholder = "{}";
		// below this the scale scope is not pushed at all, so the default 100% frame regresses nothing
		static constexpr float chat_scale_epsilon = 0.001f;
		static constexpr float chat_min_scale = 0.01f; // guards the divisions pulling a pointer back through scale

		// The lang.json line for one refusal reason. No default case swallowing an unknown value: every named
		// reason is listed, so a protocol addition fails to compile here rather than quietly rendering nothing.
		[[nodiscard]] static std::string_view reject_word(hb::shared::net::chat_reject reason);
		// The bracket tag for a speaker's side; empty for anything that is not one of the two towns (a
		// traveler cannot speak on a faction channel, so a line tagged with one is not a case that exists).
		[[nodiscard]] static std::string_view side_word(hb::shared::game::faction side);
		// One lang.json format line with a single substitution, guarded against a malformed pattern (falls
		// back to the raw pattern, which is visible and harmless rather than throwing out of the packet handler).
		[[nodiscard]] static std::string format_one(std::string_view id, std::string_view value);
		[[nodiscard]] static std::uint8_t scaled_alpha(std::uint8_t base, double strength);
		[[nodiscard]] static color with_alpha(const color& base, std::uint8_t alpha);
		// ":shortcode:" - what the picker inserts and what travels on the wire, built here rather than
		// concatenated at three call sites so the delimiters come from one place.
		[[nodiscard]] static std::string wrap_shortcode(std::string_view shortcode);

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
		// The pill's line, split at the count so only the COUNT draws in gold and the words around it stay
		// muted. Split from the lang.json PATTERN rather than assumed to be "<n> word", so a translation is
		// free to put the number anywhere in the line - or leave it out, in which case the whole line is
		// simply the prefix.
		std::string m_pill_prefix;
		std::string m_pill_count;
		std::string m_pill_suffix;
		int m_pill_unseen = -1; // the count the three parts were formatted + measured for (-1 = never)
		// The pill's three button states. It is the only cue that the thing is interactive, so the hover is
		// tracked separately from the log's - the pill sits BELOW the log box and is not inside m_hovered.
		//
		// ARMED ON PRESS, ACTIVATED ON RELEASE INSIDE, which is what makes the pressed state exist at all:
		// returning to current clears the unseen count and the pill vanishes with it, so activating on the
		// press would mean the held look was never on screen for a frame. It is also what a button does -
		// press, drag off, release cancels.
		bool m_pill_hovered = false;
		bool m_pill_pressed = false;

		bool m_hovered = false;
		double m_scrollbar_alpha = 0.0;
		// The log box's background strength, eased between chat_scrim_dim_fraction and full on the same
		// ~140ms cadence the scrollbar and the grip already fade with, rather than a third timing. Starts
		// dimmed, which is what an empty log is.
		double m_scrim_alpha = chat_scrim_dim_fraction;
		bool m_dragging_scrubber = false;

		bool m_input_open = false;
		// The channel is LATCHED STATE, not a function of the text: the selecting '!' is eaten on the
		// keystroke and never reaches the field, so there is nothing left in the value to derive it from.
		// Reset to say every time the line opens.
		hb::shared::net::chat_channel m_channel = hb::shared::net::chat_channel::say;
		// How many CONSECUTIVE discrete backspaces have landed on the empty faction line. One arms the hint,
		// chat_channel_clear_presses clears the channel, an auto-repeat counts for neither, and any other
		// input drops it back to zero.
		int m_channel_clear_presses = 0;
		// A backslash has just landed at position zero and the NEXT typed character decides what it meant.
		// It lives exactly one keystroke: the backslash is in the field the whole time it is pending, so this
		// is a dead key rather than hidden state, and any other input (a key, a click, closing the line)
		// clears it.
		bool m_escape_pending = false;
		double m_cooldown_seconds = 0.0;
		text_box m_field;
		rect m_field_bounds{}; // what m_field was last seated at - set_bounds resets its horizontal scroll

		// The log's size in LOGICAL px - the player's own, from the grip. Stored unscaled, so ui_scale
		// multiplies it at draw time and the clamps still read in the units the spec names.
		//
		// PERSISTED to client.json, and INDEPENDENT of chat_resizable: turning resizing off locks the size
		// and the stored one still applies at boot, so "off" preserves what the player chose rather than
		// reverting them to the default. Loaded (and clamped) in the constructor.
		int m_log_width = chat_log_default_width;
		int m_log_height = chat_log_default_height;
		bool m_resizing = false;
		int m_resize_grab_x = 0;      // where the drag started, in chat space
		int m_resize_grab_y = 0;
		int m_resize_start_width = 0; // and what the box measured then
		int m_resize_start_height = 0;
		double m_grip_alpha = 0.0;         // the hover fade, on the scrollbar's own timing
		double m_clock_seconds = 0.0;      // monotonic, for the grip's double-click window
		double m_last_grip_click = -1.0;

		// The live effective chat scale, and the (debounced) one the font atlases are resolved at. They
		// differ only while a scale change is settling - metrics are logical either way, so nothing moves.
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
