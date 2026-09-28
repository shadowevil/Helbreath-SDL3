#pragma once

#include "events.h"
#include "font.h"
#include "renderer.h"

#include <cstddef>
#include <string>
#include <vector>

namespace hb::client
{

	// A standard single-line text box: insert, backspace/delete, caret movement,
	// selection (shift+arrows / mouse drag / ctrl+a), copy/cut/paste, optional masking
	// for passwords. Rendering clips to the box (scissor) and scrolls horizontally to
	// keep the caret visible. Activation is managed by text_box_group - at most ONE
	// box is active on a screen.
	class text_box
	{
	public:
		text_box(rect bounds, font& text_font, bool masked = false, std::size_t max_length = 64);

		void handle_event(const event& incoming); // active-box input (group routes)
		void update(double step_seconds);         // caret blink
		void render(renderer& target);

		[[nodiscard]] bool contains(int x, int y) const;

		void set_active(bool active);

		// restricts typed input to letters and digits (character names; the server
		// enforces the same rule - this keeps invalid input from ever being sent)
		void set_alphanumeric_only(bool restricted)
		{
			m_alphanumeric_only = restricted;
		}

		// restricts typed input to digits 0-9 (numeric fields like a drop quantity)
		void set_digits_only(bool restricted)
		{
			m_digits_only = restricted;
		}

		// Draws with NO field fill and NO border - just the text (in `ink`, with the standard three-offset
		// shadow so it reads on anything), the selection and the caret. For a field that sits on a
		// TRANSPARENT overlay rather than in a panel: the chat input line, which is a channel chip plus a
		// gold hairline and nothing else (.claude/design/plans/completed/chat_system.md). Off by default - every other field
		// keeps the boxed look, so this changes nothing anywhere else.
		void set_chromeless(bool chromeless, const color& ink)
		{
			m_chromeless = chromeless;
			m_ink = ink;
		}

		// Re-points the field at a different BAKED SIZE of the same face. For a surface drawn inside a live
		// scale scope, which resolves its atlas per frame through font_cache and must never store the
		// reference across one (font_cache.h) - the chat input line, whose block rides ui_scale. Metrics come
		// back in logical units either way, so this cannot move the caret or the box.
		void set_font(font& text_font)
		{
			m_font = &text_font;
		}

		// Opts in to EMOJI TOKENS: a ":shortcode:" naming an authored emoji draws as one colour glyph and
		// edits as ONE unit - one backspace takes the whole thing, the caret never rests inside it, and a
		// click snaps to its nearer edge. The stored value is unchanged ASCII, so the max_length cap still
		// counts the bytes that will be SENT rather than the glyphs that are shown
		// (.claude/design/plans/completed/chat_system.md, emoji). nullptr turns it off, which is the default and what every
		// other field in the client keeps. Never stored across a frame by the caller: pass it again whenever
		// the surface re-resolves its atlas.
		void set_emoji_face(font* emoji_face)
		{
			m_emoji_face = emoji_face;
		}

		[[nodiscard]] bool is_active() const
		{
			return m_active;
		}

		[[nodiscard]] const std::string& get_value() const
		{
			return m_value;
		}

		// Where the caret sits, as a BYTE index into the value. The emoji picker needs it to know which
		// ":shortcode:" is being typed - it scans back from here for the opening colon.
		[[nodiscard]] std::size_t get_caret() const
		{
			return m_caret;
		}

		// Replaces [begin, end) with `text` and leaves the caret after it. REFUSED (returns false, nothing
		// changes) when the result would exceed max_length - which is what makes the emoji picker's insert
		// obey the same byte budget as typing the shortcode by hand.
		bool replace_range(std::size_t begin, std::size_t end, std::string_view text);

		void set_value(std::string value);
		void clear();

		// Re-place the box (a dialog computes its field rect only once it knows its centred panel position, and
		// re-lays it out each frame). Resets the horizontal scroll so the (short) value stays visible.
		void set_bounds(const rect& bounds)
		{
			m_bounds = bounds;
			m_scroll = 0;
		}

		// Where the field currently is. The counterpart to set_bounds, for a caller that has to REPORT the
		// field's rect rather than place it - the agent bridge's widget discovery, whose whole job is
		// handing back the rects a surface already hit-tests against.
		[[nodiscard]] const rect& bounds() const
		{
			return m_bounds;
		}

		// Whether the field draws stars instead of its text. The widget report masks a masked field's value
		// for the same reason the field does: a password belongs in neither a window nor a transcript.
		[[nodiscard]] bool is_masked() const
		{
			return m_masked;
		}

		// places the caret from a mouse click and starts a drag selection
		void begin_mouse_selection(int x);

	private:
		[[nodiscard]] std::string display_string() const;
		// The width of a prefix of the displayed string - emoji-aware when the token mode is on.
		[[nodiscard]] int measure_display(std::string_view shown) const;
		// Whether emoji tokens apply at all: opted in AND not masked (a password shows stars, not glyphs).
		[[nodiscard]] bool emoji_tokens() const;
		// One EDIT UNIT before / after a byte index - a whole emoji token when one is adjacent, otherwise a
		// character. Backspace, delete, the arrows and the click hit-test all move through these.
		[[nodiscard]] std::size_t step_back(std::size_t index) const;
		[[nodiscard]] std::size_t step_forward(std::size_t index) const;
		[[nodiscard]] int caret_pixel(std::size_t index) const;
		[[nodiscard]] std::size_t index_from_pixel(int local_x) const;
		[[nodiscard]] bool has_selection() const;
		void selection_range(std::size_t& first, std::size_t& last) const;
		void erase_selection();
		void insert_text(std::string_view text);
		void move_caret(std::size_t index, bool keep_selection);
		void ensure_caret_visible();
		void reset_blink();

		rect m_bounds;
		font* m_font;                      // never null; a pointer so set_font can re-seat the baked size
		font* m_emoji_face = nullptr;      // non-null = emoji token mode (see set_emoji_face)
		bool m_masked;
		bool m_alphanumeric_only = false;
		bool m_digits_only = false;
		bool m_chromeless = false;         // no field fill, no border - see set_chromeless
		color m_ink{230, 230, 230, 255};   // the chromeless text colour (ignored in the boxed look)
		std::size_t m_max_length;

		std::string m_value;
		std::size_t m_caret = 0;
		std::size_t m_anchor = 0;
		int m_scroll = 0;
		bool m_active = false;
		bool m_dragging = false;
		double m_blink_elapsed = 0.0;
		bool m_caret_visible = true;
	};

	// Owns the single-active-box rule for one screen: routes events, click-to-focus,
	// tab / shift+tab cycling. Boxes themselves are owned by the screen.
	class text_box_group
	{
	public:
		void add(text_box& box);

		// returns true when the event was consumed by a box (or focus handling)
		bool handle_event(const event& incoming);
		void update(double step_seconds);
		void render(renderer& target);

		void activate(std::size_t index);
		[[nodiscard]] text_box* get_active();

	private:
		void deactivate_all();

		std::vector<text_box*> m_boxes;
		int m_active_index = -1;
	};

} // namespace hb::client
