#pragma once

#include "events.h"
#include "font.h"
#include "renderer.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// A single-line text box: editing, caret, selection, clipboard and optional password masking, clipped
	// and scrolled to keep the caret visible. text_box_group keeps at most ONE box active per screen.
	class text_box
	{
	public:
		text_box(rect bounds, font& text_font, bool masked = false, std::size_t max_length = default_max_length);

		void handle_event(const event& incoming); // active-box input (group routes)
		void update(double step_seconds);         // caret blink
		void render(renderer& target);

		[[nodiscard]] bool contains(int x, int y) const;

		void set_active(bool active);

		// Typed-input filters. The server enforces the same rules; these keep invalid input from being sent.
		void set_alphanumeric_only(bool restricted)
		{
			m_alphanumeric_only = restricted;
		}

		void set_digits_only(bool restricted)
		{
			m_digits_only = restricted;
		}

		// No fill and no border - text in `ink` with the three-offset shadow, for a field on a transparent
		// overlay (the chat input line). Off by default.
		void set_chromeless(bool chromeless, const color& ink)
		{
			m_chromeless = chromeless;
			m_ink = ink;
		}

		// Re-points the field at another baked size of the same face (a surface inside a live scale scope).
		void set_font(font& text_font)
		{
			m_font = &text_font;
		}

		// Opts in to emoji tokens: a ":shortcode:" draws as one glyph and edits as one unit, while the value
		// stays ASCII so max_length counts sent bytes. nullptr (the default) turns it off; pass it each frame.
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

		// The caret as a BYTE index into the value (the emoji picker scans back from it).
		[[nodiscard]] std::size_t get_caret() const
		{
			return m_caret;
		}

		// Replaces [begin, end) with `text`, caret after it. Refused (false) past max_length, so a picker
		// insert keeps the typing byte budget.
		bool replace_range(std::size_t begin, std::size_t end, std::string_view text);

		void set_value(std::string value);
		void clear();

		// Re-places the box and resets the horizontal scroll.
		void set_bounds(const rect& bounds)
		{
			m_bounds = bounds;
			m_scroll = 0;
		}

		[[nodiscard]] const rect& bounds() const
		{
			return m_bounds;
		}

		// A masked field draws stars; the agent bridge's widget report masks its value too.
		[[nodiscard]] bool is_masked() const
		{
			return m_masked;
		}

		// places the caret from a mouse click and starts a drag selection
		void begin_mouse_selection(int x);

	private:
		static constexpr std::size_t default_max_length = 64;
		static constexpr int text_pad_x = 4;
		static constexpr int border_width = 1;
		static constexpr int selection_inset = 1; // inside the border
		static constexpr int caret_inset = 2;     // inside the border
		static constexpr int caret_width = 1;
		static constexpr double caret_blink_seconds = 0.5;
		static constexpr char mask_character = '*';
		static constexpr char first_printable_ascii = ' ';
		static constexpr char last_printable_ascii = '~';

		// Box colors: faded black field, gold border when active, stone gray otherwise.
		static constexpr color field_color{0, 0, 0, 170};
		static constexpr color border_active{208, 168, 92, 255};
		static constexpr color border_inactive{110, 104, 96, 255};
		static constexpr color text_color{230, 230, 230, 255};
		static constexpr color selection_color{84, 112, 168, 170};
		static constexpr color caret_color{230, 196, 120, 255};

		[[nodiscard]] static bool is_printable_ascii(char character);

		// Display and measurement.
		[[nodiscard]] std::string display_string() const;
		// The width of a prefix of the displayed string - emoji-aware when the token mode is on.
		[[nodiscard]] int measure_display(std::string_view shown) const;
		// Opted in AND not masked: a password shows stars, not glyphs.
		[[nodiscard]] bool emoji_tokens() const;
		[[nodiscard]] int caret_pixel(std::size_t index) const;
		[[nodiscard]] std::size_t index_from_pixel(int local_x) const;

		// Caret and selection. step_back / step_forward move one EDIT UNIT: a whole adjacent emoji token,
		// otherwise a character.
		[[nodiscard]] std::size_t step_back(std::size_t index) const;
		[[nodiscard]] std::size_t step_forward(std::size_t index) const;
		[[nodiscard]] bool has_selection() const;
		void selection_range(std::size_t& first, std::size_t& last) const;
		void move_caret(std::size_t index, bool keep_selection);
		void ensure_caret_visible();
		void reset_blink();

		// Editing.
		void erase_selection();
		void insert_text(std::string_view text);
		void erase_backward();
		void erase_forward();

		// Key handling.
		void on_key_down(const event& incoming);
		void on_ctrl_key(key_code key);
		void on_caret_left(bool extend_selection);
		void select_all();
		void copy_selection() const;
		void cut_selection();

		rect m_bounds;
		font* m_font = nullptr;            // never null after construction; a pointer so set_font can re-seat it
		font* m_emoji_face = nullptr;      // non-null = emoji token mode (see set_emoji_face)
		bool m_masked = false;
		bool m_alphanumeric_only = false;
		bool m_digits_only = false;
		bool m_chromeless = false;         // no field fill, no border - see set_chromeless
		color m_ink = text_color;          // the chromeless text colour (ignored in the boxed look)
		std::size_t m_max_length = default_max_length;

		std::string m_value;
		std::size_t m_caret = 0;
		std::size_t m_anchor = 0;
		int m_scroll = 0;
		bool m_active = false;
		bool m_dragging = false;
		double m_blink_elapsed = 0.0;
		bool m_caret_visible = true;
	};

	// Owns the single-active-box rule for one screen: routes events, click-to-focus, tab / shift+tab
	// cycling. The boxes themselves are owned by the screen.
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
		static constexpr int no_active_box = -1;

		void deactivate_all();

		std::vector<text_box*> m_boxes;
		int m_active_index = no_active_box;
	};

} // namespace hb::client
