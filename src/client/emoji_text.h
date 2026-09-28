#pragma once

#include "font.h"
#include "renderer.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// A chat string is ASCII all the way to the wire: an emoji travels as its ":shortcode:" and becomes a
// glyph only here, at the draw. That is what keeps the packet, the server's store and the client's own
// edit buffer the SAME BYTES - and it is why the 192-byte cap counts what the player typed rather than
// what they see (.claude/design/plans/completed/chat_system.md, emoji).
//
// This is the one place that turns those bytes into a run of text spans and emoji tokens. All three
// chat surfaces - the faction log, the input field and the overhead say bubbles - measure, wrap and
// draw through it, so none of them can disagree about how wide a line is.
//
// An UNAUTHORED shortcode is never a token: it stays inside a text span and renders exactly as typed,
// which is the project's show-server-content-raw rule applied to a string a player wrote.
namespace hb::client::emoji_text
{

	// The colon that opens and closes a shortcode. Named because the scanner, the picker and the
	// substitution all test for it.
	inline constexpr char shortcode_delimiter = ':';

	// One piece of a chat string: a run of plain text (codepoint 0) or one authored emoji token, whose
	// bytes are the whole ":shortcode:" INCLUDING both colons - that span is the edit unit, so one
	// backspace takes all of it and never half a shortcode.
	struct span
	{
		std::size_t begin = 0;
		std::size_t length = 0;
		int codepoint = 0; // 0 = a plain text span
	};

	// A character a shortcode may contain: lowercase ASCII letters, digits and underscore. This is
	// emoji_store's own lexical rule restated per CHARACTER rather than per whole shortcode, because that
	// is what the scanner and the picker's back-scan need - and it is what lets ":name:" be told apart
	// from an emoticon or a URL without a second, looser rule appearing somewhere.
	[[nodiscard]] bool is_shortcode_char(char character);

	// The next authored emoji token at or after `from`. Returns false when the rest of `text` holds none.
	// The scan is exposed because measuring, drawing and wrapping all walk the same tokens and none of
	// them wants a vector allocated per row per frame.
	[[nodiscard]] bool next_token(std::string_view text, std::size_t from, span& found);

	// Every span of `text` in order, appended to `out` (cleared first). For a caller that genuinely wants
	// the whole decomposition - the picker's back-scan does not, and neither does the draw.
	void split(std::string_view text, std::vector<span>& out);

	// The advance of the whole run in LOGICAL px: text through the body face, each token through the
	// emoji face's own advance. Always the UNSCALED width - a caller drawing the run at a scale (the say
	// bubbles, at the world's own scale) multiplies, so a line is measured and wrapped once whatever it is
	// later drawn at.
	[[nodiscard]] int measure(const font& body, const font& emoji_face, std::string_view text);

	// Draws the run at (x, y) - the top-left of the line box. The text takes the original three-offset
	// shadow; the emoji does NOT, because a colour glyph carries its own palette and a dark smear under it
	// is not a lift (font::draw_emoji takes no colour for the same reason). `ink.a` fades the emoji with
	// the row, so an aging log line and its emoji go together.
	void draw_shadowed(renderer& target, font& body, font& emoji_face, std::string_view text, int x, int y,
	                   const color& ink, const color& shadow);

	// The same run at an arbitrary SCALE and float position: text, emoji and the pen between them all ride
	// the scale, so a mixed line stays one line. This is what world-anchored chat draws through - a say
	// bubble belongs to a character, so it takes the world's scale and shrinks with its speaker when the
	// camera zooms out. draw_shadowed above IS this at scale 1.0.
	void draw_shadowed_scaled(renderer& target, font& body, font& emoji_face, std::string_view text, float x,
	                          float y, float scale, const color& ink, const color& shadow);

	// font::wrap_text / wrap_text_hanging measured through `measure` above, so a line carrying emoji wraps
	// to what it will actually DRAW as rather than to the width of its shortcodes. Same algorithm as the
	// face's own wrap (wrap_text_measured in font.h) - only the measurer differs.
	[[nodiscard]] std::vector<std::string> wrap(const font& body, const font& emoji_face,
	                                            std::string_view text, int max_width);
	[[nodiscard]] std::vector<std::string> wrap_hanging(const font& body, const font& emoji_face,
	                                                    std::string_view text, int first_width,
	                                                    int continuation_width);

	// The byte index one EDIT UNIT before / after `index`: the start of the emoji token that ends at
	// `index`, or the end of the one that begins at it. Falls back to one character, so a caller applies
	// these unconditionally and a caret can never come to rest inside a shortcode.
	[[nodiscard]] std::size_t previous_edit_index(std::string_view text, std::size_t index);
	[[nodiscard]] std::size_t next_edit_index(std::string_view text, std::size_t index);

	// Does an authored emoji token END exactly at `index`? The input line asks this after every keystroke:
	// a closing colon that completes a shortcode is the moment it converts, and the moment the picker
	// stops filtering.
	[[nodiscard]] bool token_ends_at(std::string_view text, std::size_t index);

} // namespace hb::client::emoji_text
