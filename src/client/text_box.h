#pragma once

#include "content_box.h" // kit_border_px
#include "events.h"
#include "font.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_colors.h"
#include "ui_edit_core.h"
#include "ui_editable_text.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// a field's text without the spaces at either end (a typed name never has them)
	[[nodiscard]] std::string trimmed(std::string_view text);

	// A single-line text box: editing, caret, selection, clipboard and optional password masking, clipped
	// and scrolled to keep the caret visible. text_box_group keeps at most ONE box active per screen.
	class text_box : public editable_text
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
			m_filter.alphanumeric_only = restricted;
		}

		void set_digits_only(bool restricted)
		{
			m_filter.digits_only = restricted;
		}

		// No fill and no border - text in `ink` with the three-offset shadow, for a field on a transparent
		// overlay (the chat input line). Off by default.
		void set_chromeless(bool chromeless, const color& ink)
		{
			m_chromeless = chromeless;
			m_ink = ink;
		}

		// The boxed look's text colour (the default is the stock field ink); a chromeless field uses set_chromeless's.
		void set_boxed_ink(const color& ink)
		{
			m_boxed_ink = ink;
		}

		// Re-points the field at another baked size of the same face (a surface inside a live scale scope).
		void set_font(font& text_font)
		{
			m_font = &text_font;
		}

		// Opts in to emoji: a ":shortcode:" draws as one glyph and edits as one unit (rich text, emoji only unless
		// set_syntax allows more), while the value stays ASCII so max_length counts sent bytes. nullptr (the
		// default) turns it off; pass it each frame.
		void set_emoji_face(font* emoji_face)
		{
			m_emoji_face = emoji_face;
		}

		// The markup this box's text carries (HB-0481), set where the box is made. Off (no_syntax, the default):
		// the text is plain and never stripped or altered. On: the field formats LIVE - a span's markers hide, and
		// show dimmed (editable) while the caret is in or beside it - and wherever the value is drawn it parses with
		// this subset.
		void set_syntax(rich_text::allowed_syntax allowed)
		{
			m_syntax = allowed;
			m_view_value.reset();
		}

		// A cap on VISIBLE characters (rich_text::visible_length under the box's syntax) on top of max_length's
		// byte cap; typing stops at whichever comes first. 0 = none.
		void set_visible_limit(std::size_t limit)
		{
			m_max_visible = limit;
		}

		[[nodiscard]] rich_text::allowed_syntax syntax() const
		{
			return m_syntax;
		}

		[[nodiscard]] bool is_active() const
		{
			return m_active;
		}

		// The typed digits as a number, clamped to [low, high] as they accumulate so a long entry cannot overflow;
		// an empty field reads as `low`. One parser for every digits-only count field.
		[[nodiscard]] int number_value(int low, int high) const;
		static constexpr int digit_radix = 10;
		// the typed-length cap (set when a count field's range is known); the value is not re-cut
		void set_max_length(std::size_t max_length) { m_max_length = max_length; }
		// Characters a digits-only field needs to hold `max_value`.
		[[nodiscard]] static constexpr std::size_t digit_capacity(int max_value)
		{
			std::size_t digits = 1;
			for (int rest = max_value / digit_radix; rest > 0; rest /= digit_radix)
			{
				++digits;
			}
			return digits;
		}

		[[nodiscard]] const std::string& get_value() const override
		{
			return m_edit.value;
		}

		// The caret as a BYTE index into the value (the emoji picker scans back from it).
		[[nodiscard]] std::size_t get_caret() const override
		{
			return m_edit.caret;
		}

		// Replaces [begin, end) with `text`, caret after it. Refused (false) past max_length, so a picker
		// insert keeps the typing byte budget.
		bool replace_range(std::size_t begin, std::size_t end, std::string_view text) override;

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

		// The kit field placeholder: greyed hint text while the field is empty (`when` says whether focus clears it), in
		// `face` (null = the field's own) and `ink`. Empty text = none.
		void set_placeholder(std::string text, placeholder_shows when = placeholder_shows::while_empty,
		                     font* face = nullptr, const color& ink = ui_colors::input_placeholder)
		{
			m_placeholder.text = std::move(text);
			m_placeholder.when = when;
			m_placeholder.face = face;
			m_placeholder.ink = ink;
		}
		// the placeholder's look beyond face and ink: the kit text shadow, and its x inside the field (unset = text_pad_x)
		void set_placeholder_look(bool shadowed, std::optional<int> left_inset)
		{
			m_placeholder.shadowed = shadowed;
			m_placeholder.left_inset = left_inset;
		}
		// hides the placeholder while the empty field means something else (a command line)
		void set_placeholder_visible(bool visible) { m_placeholder.visible = visible; }
		[[nodiscard]] const std::string& placeholder() const { return m_placeholder.text; }

		// places the caret from a mouse click and starts a drag selection
		void begin_mouse_selection(int x);
		// ends a drag selection without a release (a modal opened over the owner); the selection stays
		void cancel_press() { m_dragging = false; }
		// HB-0612: where the caret draws, in the box's own space - the text origin, less the horizontal scroll, plus the
		// caret's offset in the shown text (something drawn after the caret lines up with it)
		[[nodiscard]] int caret_x() const
		{
			return m_bounds.x + text_pad_x - m_scroll + caret_pixel(m_edit.caret);
		}

	public:
		static constexpr int text_pad_x = 4; // the text origin's inset inside the bounds

	private:
		static constexpr std::size_t default_max_length = 64;
		static constexpr int selection_inset = 1; // inside the border
		static constexpr int caret_inset = 2;     // inside the border
		static constexpr int caret_width = 1;
		static constexpr char mask_character = '*';

		// Box colors: faded black field, gold border when active, stone gray otherwise.
		static constexpr color field_color = ui_colors::text_field_fill;
		static constexpr color border_active = ui_colors::text_field_border_active;
		static constexpr color border_inactive = ui_colors::text_field_border;
		static constexpr color text_color = ui_colors::text_field_ink;
		static constexpr color selection_color = ui_colors::text_field_selection;
		static constexpr color caret_color = ui_colors::text_field_caret;
		static constexpr std::uint8_t revealed_marker_alpha = 120; // a shown marker is dimmed, so it reads as markup

		// Display and measurement.
		[[nodiscard]] std::string display_string() const;
		[[nodiscard]] int caret_pixel(std::size_t index) const;

		// Live formatting: on, and not masked (a password shows stars).
		[[nodiscard]] bool live_format() const;
		// What the live field draws: the parsed spans, and every visible character's raw range and x extent.
		struct visible_unit
		{
			std::size_t begin = 0; // raw byte range it was typed as (an escape includes its backslash)
			std::size_t end = 0;
			int left = 0;
			int right = 0;
		};
		// one drawn piece: styled text, or a revealed marker run (plain, dimmed)
		struct live_piece
		{
			rich_text::span style; // its text is the piece's text
			int x = 0;
			bool marker = false;
		};
		struct live_view
		{
			std::vector<live_piece> pieces;
			std::vector<visible_unit> units; // revealed marker bytes included: the caret steps over them
		};
		// rebuilt only when the value, the caret, the faces or the syntax change
		[[nodiscard]] const live_view& view() const;
		[[nodiscard]] rich_text::faces live_faces() const;
		[[nodiscard]] rich_text::allowed_syntax live_syntax() const;
		// would `candidate` fit both caps?
		[[nodiscard]] bool fits(std::string_view candidate) const;
		void render_live(renderer& target, int text_x, int text_y) const;
		[[nodiscard]] std::size_t index_from_pixel(int local_x) const;

		// Caret and selection. step_back / step_forward move one EDIT UNIT: a whole adjacent emoji token,
		// otherwise a character.
		[[nodiscard]] std::size_t step_back(std::size_t index) const;
		[[nodiscard]] std::size_t step_forward(std::size_t index) const;
		void move_caret(std::size_t index, bool keep_selection);
		void ensure_caret_visible();

		// Editing.
		void insert_text(std::string_view text);
		void erase_backward();
		void erase_forward();
		// Ctrl+Backspace / Ctrl+Delete (HB-0509): the OS word rule - skip the spaces next to the caret, then the
		// word up to the next space; a selection is erased instead
		void erase_word_backward();
		void erase_word_forward();
		void erase_live_backward(); // one visible character; the markers around it stay
		void erase_live_forward();

		// Key handling.
		void on_key_down(const event& incoming);
		void on_ctrl_key(key_code key, bool shift);
		void on_caret_left(bool extend_selection);
		void select_all();
		void copy_selection() const;
		void cut_selection();

		rect m_bounds;
		font* m_font = nullptr;            // never null after construction; a pointer so set_font can re-seat it
		font* m_emoji_face = nullptr;      // non-null = emoji token mode (see set_emoji_face)
		bool m_masked = false;
		rich_text::allowed_syntax m_syntax = rich_text::no_syntax;
		input_filter m_filter; // what typing and pasting let in
		bool m_chromeless = false;         // no field fill, no border - see set_chromeless
		color m_ink = text_color;          // the chromeless text colour (ignored in the boxed look)
		color m_boxed_ink = text_color;    // the boxed look's text colour (HB-0612: the chat dialog's follows the channel)
		std::size_t m_max_length = default_max_length;
		std::size_t m_max_visible = 0;
		mutable std::optional<std::string> m_view_value; // the value m_view was built for (empty = stale)
		mutable const font* m_view_font = nullptr;
		mutable const font* m_view_emoji = nullptr;
		mutable std::size_t m_view_caret = 0;
		mutable live_view m_view;

		edit_core m_edit; // the value, caret, selection and blink (shared with text_area)
		field_placeholder m_placeholder;
		int m_scroll = 0;
		bool m_active = false;
		bool m_dragging = false;
	};

	// HB-0772: a field's label - the one look for the name beside or above a text box, dropdown, stepper or slider: the
	// gold field-label ink, with the kit drop shadow where the surface's text carries one (the front-end forms, mail).
	struct field_label_style
	{
		color ink = ui_colors::gold_label;
		bool shadowed = false;
	};
	// a label above its field: the air between the label's line and the field's top
	inline constexpr int field_label_gap = 2;
	// beside the field: at `label_x`, centred on the field's height
	void draw_field_label(renderer& target, font& face, std::string_view text, const rect& field, int label_x,
	                      const field_label_style& style = {});
	// the y of a label line above `field` in `face` (a run sharing that line, a hint beside the label)
	[[nodiscard]] int field_label_above_y(font& face, const rect& field);
	// above the field: at its left edge, its line ending field_label_gap over the field's top
	void draw_field_label_above(renderer& target, font& face, std::string_view text, const rect& field,
	                            const field_label_style& style = {});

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
		void deactivate_all(); // no box holds the keys
		[[nodiscard]] text_box* get_active();

	private:
		static constexpr int no_active_box = -1;

		std::vector<text_box*> m_boxes;
		int m_active_index = no_active_box;
	};

} // namespace hb::client
