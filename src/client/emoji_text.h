#pragma once

#include "font.h"
#include "renderer.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Chat text with ":shortcode:" emoji: the one place every chat surface measures, wraps and draws it
// (.claude/design/plans/completed/chat_system.md, emoji). An unauthored shortcode stays plain text.
namespace hb::client::emoji_text
{

	inline constexpr char shortcode_delimiter = ':';
	inline constexpr float unit_scale = 1.0f; // a run drawn at its own logical size

	// How heavy a shadowed run draws: emboldened repeats every pass one output pixel to the right.
	enum class text_weight
	{
		normal,
		emboldened
	};

	// A run of plain text (codepoint 0) or one authored emoji token spanning its whole ":shortcode:",
	// colons included - that span is the edit unit.
	struct span
	{
		std::size_t begin = 0;
		std::size_t length = 0;
		int codepoint = 0; // 0 = a plain text span
	};

	// Lowercase ASCII letter, digit or underscore: emoji_store's shortcode rule, per character.
	[[nodiscard]] bool is_shortcode_char(char character);

	// The next authored emoji token at or after `from`; false when none is left. No allocation.
	[[nodiscard]] bool next_token(std::string_view text, std::size_t from, span& found);

	// Every span of `text` in order, into `out` (cleared first).
	void split(std::string_view text, std::vector<span>& out);

	// The run's UNSCALED advance in logical px; a caller drawing at a scale multiplies.
	[[nodiscard]] int measure(const font& body, const font& emoji_face, std::string_view text);

	// Draws the run at `scale` with its top-left at (x, y). Text takes the three-offset shadow; an emoji
	// takes none and fades only by `ink.a`, since a colour glyph carries its own palette.
	// `weight` emboldened draws the text through font::draw_text_scaled_emboldened instead.
	void draw_shadowed_scaled(renderer& target, font& body, font& emoji_face, std::string_view text, float x,
	                          float y, float scale, const color& ink, const color& shadow,
	                          text_weight weight = text_weight::normal);

	// font::wrap_text_hanging measured through `measure`, so a line wraps to what it will DRAW as.
	[[nodiscard]] std::vector<std::string> wrap_hanging(const font& body, const font& emoji_face,
	                                                    std::string_view text, int first_width,
	                                                    int continuation_width);

	// The byte index one EDIT UNIT before / after `index`: a whole adjacent emoji token, else one character.
	[[nodiscard]] std::size_t previous_edit_index(std::string_view text, std::size_t index);
	[[nodiscard]] std::size_t next_edit_index(std::string_view text, std::size_t index);

	// Does an authored emoji token END exactly at `index`? (the input line's convert-and-close moment)
	[[nodiscard]] bool token_ends_at(std::string_view text, std::size_t index);

} // namespace hb::client::emoji_text
