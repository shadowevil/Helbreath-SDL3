#pragma once

#include "renderer.h"
#include "rich_text.h"
#include "ui_colors.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

// The UI kit's shared edit core (HB-0620): what the one-line text_box and the multi-line text_area both edit - the raw
// value, the byte caret and selection anchor, the caret blink, the OS word stops, the typeable-ASCII rule and the caps -
// plus the one field placeholder both draw. Each field keeps only what differs: its layout, its keys and its look.
namespace hb::client
{

	class font;

	// What a field lets in (HB-0620): one rule set the core applies to typing, pasting and set_value alike
	struct input_filter
	{
		bool line_breaks = false;       // a multi-line area: CR / CR LF become one break, a tab a space
		bool alphanumeric_only = false; // a name field: letters and digits only
		bool digits_only = false;       // a number field
	};

	// whether a whole candidate value keeps within the field's caps
	using fits_rule = std::function<bool(std::string_view)>;

	struct edit_core
	{
		static constexpr double caret_blink_seconds = 0.5;
		static constexpr char first_printable_ascii = ' ';
		static constexpr char last_printable_ascii = '~';
		static constexpr char line_break = '\n';
		static constexpr char carriage_return = '\r';
		static constexpr char tab_character = '\t';

		std::string value;
		std::size_t caret = 0;  // a BYTE index into the value
		std::size_t anchor = 0; // the selection's other end (== caret: no selection)
		double blink_elapsed = 0.0;
		bool caret_visible = true;

		[[nodiscard]] bool has_selection() const { return caret != anchor; }
		void selection_range(std::size_t& first, std::size_t& last) const;
		// the caret shows solid from now (any edit or move)
		void reset_blink();
		// the blink's clock, run while the field is focused
		void advance_blink(double step_seconds);
		// The OS word stops (HB-0509): skip the blanks next to `from`, then the word up to the next blank. A blank is a
		// space or a line break.
		[[nodiscard]] std::size_t word_stop_back(std::size_t from) const;
		[[nodiscard]] std::size_t word_stop_forward(std::size_t from) const;

		// the edits every field makes; each leaves no selection, and the caller re-shows the caret
		void erase_selection();
		// erases [from, to) and keeps the caret on the same text (a caret inside the range lands at `from`)
		void erase_range(std::size_t from, std::size_t to);
		// erases the selection, or the word behind / ahead of the caret when there is none
		void erase_word(bool backward);
		// replaces the selection with `text` run through `filter`, as much of it as `fits` allows (a long paste
		// stops at the cap)
		void insert(std::string_view text, const input_filter& filter, const fits_rule& fits);
		// replaces [begin, end) with `text` verbatim (an emoji shortcode) when the result fits; the caret goes after it
		bool replace_range(std::size_t begin, std::size_t end, std::string_view text, const fits_rule& fits);

		[[nodiscard]] static bool is_printable_ascii(char character);
		// `text` reduced to what `filter` lets in
		[[nodiscard]] static std::string filtered(std::string_view text, const input_filter& filter);
		// whether `candidate` keeps within `max_bytes` and, when `max_visible` is not 0, that many visible characters
		[[nodiscard]] static bool fits_caps(std::string_view candidate, std::size_t max_bytes, std::size_t max_visible,
		                                    rich_text::allowed_syntax syntax);
	};

	// When a field's placeholder shows
	enum class placeholder_shows : std::uint8_t
	{
		while_empty,           // a message input: the hint stays while the empty field has the caret
		while_empty_unfocused, // a search or address field: focusing it clears the hint
	};

	// The one field placeholder (HB-0620): greyed hint text in the field's face (or its own), clipped to the field.
	struct field_placeholder
	{
		std::string text;
		placeholder_shows when = placeholder_shows::while_empty;
		font* face = nullptr; // null = the field's own face
		color ink = ui_colors::input_placeholder;
		bool visible = true;  // an owner may hide it while the empty field means something else (a command line)
		bool shadowed = false; // drawn with the kit text shadow (a hint on a dark header, like the shop search)
		std::optional<int> left_inset; // its x inside the field; unset = the field's own text inset

		// draws at (x, y) clipped to `clip` when the field is empty (and, by `when`, unfocused)
		void draw(renderer& target, font& field_face, const rect& clip, int x, int y, bool empty, bool focused) const;
	};

} // namespace hb::client
