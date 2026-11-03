#pragma once

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// HB-0481: the markup -> spans step of rich text, with no font or draw dependency, so the server counts a chat
// line's visible characters exactly as the client does. ONE syntax for templates and typed text:
//   **bold**   *italic*   __underline__   ~~strike~~   [gold]named colour[/]   [#ff8000]hex[/]   [255,128,0]r,g,b[/]   :emoji:
// Styles are flags that combine freely; colours nest ([/] closes the newest); anything malformed or unclosed stays literal and never errors.
// Arguments are inserted as literal text, so a name can never inject markup.
namespace hb::shared::game::rich_text
{
	// Which markup a caller accepts; anything not allowed stays literal text.
	struct allowed_syntax
	{
		bool bold = false;
		bool italic = false;
		bool named_colour = false; // [gold] - a name the resolver knows
		bool raw_colour = false;   // [#rrggbb] and [r,g,b]
		bool emoji = false;
		bool underline = false; // __text__
		bool strike = false;    // ~~text~~
	};
	// our own lang.json templates: everything
	inline constexpr allowed_syntax all_syntax{true, true, true, true, true, true, true};
	// text that must never be read as markup (server content shown whole): nothing
	inline constexpr allowed_syntax no_syntax{};
	// what a player may type where formatting is on (chat): every style and emoji, never a colour
	inline constexpr allowed_syntax typed_syntax{true, true, false, false, true, true, true};
	// server content that may name an emoji but is otherwise shown whole (command descriptions, a plain field)
	inline constexpr allowed_syntax emoji_only_syntax{false, false, false, false, true};

	enum class weight : std::uint8_t
	{
		regular,
		bold,
	};

	struct markup_colour
	{
		std::uint8_t r = 0;
		std::uint8_t g = 0;
		std::uint8_t b = 0;
	};

	// Where one visible byte came from in the raw text: [begin, end). An escaped character spans its backslash.
	struct source_range
	{
		std::uint32_t begin = 0;
		std::uint32_t end = 0;
	};

	// One styled piece of parsed text: plain text, or one emoji glyph (codepoint != 0, text = its shortcode).
	struct span
	{
		std::string text;
		weight face = weight::regular;
		bool italic = false;
		bool underline = false;
		bool strike = false;
		std::optional<markup_colour> ink; // empty = the caller's ink
		int emoji_codepoint = 0;
		std::vector<source_range> sources; // one per byte of `text`
	};

	// What the names in markup mean. Either may be empty: then a [name] or :shortcode: is never a tag.
	struct resolver
	{
		std::function<std::optional<markup_colour>(std::string_view)> colour;
		std::function<int(std::string_view)> emoji; // codepoint, 0 = unknown
	};

	// Parses `text` under the caller's subset. "{}" / "{N}" take `arguments` verbatim (never parsed); in a template
	// (one with arguments) "{{" / "}}" are literal braces. Typed text passes no arguments.
	[[nodiscard]] std::vector<span> parse(std::string_view text, std::span<const std::string> arguments,
	                                      allowed_syntax allowed, const resolver& names);
	// The same, with an ink per argument (HB-0840): argument_inks[i], when set, colours argument i's literal text over
	// any markup colour around it. A shorter span, or an empty entry, leaves that argument in the surrounding ink.
	[[nodiscard]] std::vector<span> parse(std::string_view text, std::span<const std::string> arguments,
	                                      std::span<const std::optional<markup_colour>> argument_inks,
	                                      allowed_syntax allowed, const resolver& names);

	// The characters a reader sees: the text with matched markers and escapes removed. Counted with NO resolver, so
	// client and server agree without the client's tables: a :shortcode: counts as its letters.
	[[nodiscard]] std::size_t visible_length(std::string_view text, allowed_syntax allowed);

	// `text` with every markup character escaped, so parsing it under any syntax gives it back verbatim.
	[[nodiscard]] std::string escape(std::string_view text);

	// The text spans read as, markup gone.
	[[nodiscard]] std::string plain_text(const std::vector<span>& spans);

#ifdef DEF_CLAUDE_TESTING
	// HB-0840: per-argument ink over {} and {N}, a short ink span, escaped braces, inside a colour tag, and the
	// argument order (next_auto) unchanged from the plain parse.
	[[nodiscard]] bool self_test_argument_inks();
#endif

} // namespace hb::shared::game::rich_text
