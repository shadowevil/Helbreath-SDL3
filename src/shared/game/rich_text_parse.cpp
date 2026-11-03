#include "rich_text_parse.h"

#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <string>
#include <utility>

namespace hb::shared::game::rich_text
{
	namespace
	{
		constexpr std::string_view bold_marker = "**";
		constexpr char italic_marker = '*';
		constexpr std::string_view underline_marker = "__";
		constexpr std::string_view strike_marker = "~~";
		constexpr std::string_view colour_close = "[/]";
		constexpr char tag_open = '[';
		constexpr char tag_end = ']';
		constexpr char hex_prefix = '#';
		constexpr std::size_t hex_digits = 6;
		constexpr std::size_t hex_pair = 2;
		constexpr int hex_base = 16;
		constexpr char triple_separator = ',';
		constexpr std::size_t triple_count = 3;
		constexpr int channel_limit = 255;
		constexpr char escape_char = '\\';
		constexpr char emoji_delimiter = ':';
		constexpr char placeholder_open = '{';
		constexpr char placeholder_close = '}';
		constexpr std::string_view literal_open_brace = "{{";
		constexpr std::string_view literal_close_brace = "}}";
		constexpr int decimal_base = 10;

		// One lexed piece of the text, before tags are matched.
		enum class token_kind : std::uint8_t
		{
			literal,
			bold,
			italic,
			underline,
			strike,
			colour_open,
			colour_close,
			emoji,
		};
		struct token
		{
			token_kind kind = token_kind::literal;
			std::string text; // literal text, or the tag's raw spelling (shown if it turns out unmatched)
			std::vector<source_range> sources; // one per byte of text
			markup_colour ink{};
			// an argument's own ink (HB-0840): its literal takes it over the colour stack, and is never merged into
			std::optional<markup_colour> argument_ink;
			int codepoint = 0;
			// a style marker: may it open (text follows it) or close (text precedes it)?
			bool can_open = false;
			bool can_close = false;
		};

		[[nodiscard]] std::vector<source_range> each_byte(std::size_t at, std::size_t length)
		{
			std::vector<source_range> ranges;
			ranges.reserve(length);
			for (std::size_t offset = 0; offset < length; ++offset)
			{
				ranges.push_back(source_range{static_cast<std::uint32_t>(at + offset),
				                              static_cast<std::uint32_t>(at + offset + 1)});
			}
			return ranges;
		}

		[[nodiscard]] bool is_blank(char character)
		{
			return character == ' ' || character == '\t' || character == '\n';
		}

		// A marker opens only with text right after it and closes only with text right before it, so "5 * 3" and a
		// stray "[*]" stay literal.
		[[nodiscard]] token marker(token_kind kind, std::string_view text, std::size_t at, std::size_t length)
		{
			token made{kind, std::string(text.substr(at, length)), each_byte(at, length)};
			made.can_open = at + length < text.size() && !is_blank(text[at + length]);
			made.can_close = at > 0 && !is_blank(text[at - 1]);
			return made;
		}

		[[nodiscard]] bool parse_channel(std::string_view digits, int base, int& value)
		{
			if (digits.empty())
			{
				return false;
			}
			const auto [stopped, failure] = std::from_chars(digits.data(), digits.data() + digits.size(), value, base);
			return failure == std::errc{} && stopped == digits.data() + digits.size() && value >= 0 &&
			       value <= channel_limit;
		}

		[[nodiscard]] markup_colour from_channels(const std::array<int, triple_count>& channel)
		{
			return markup_colour{static_cast<std::uint8_t>(channel[0]), static_cast<std::uint8_t>(channel[1]),
			                     static_cast<std::uint8_t>(channel[2])};
		}

		// "#rrggbb", "r,g,b" (raw) or a name the resolver knows (named); anything else is not a colour.
		[[nodiscard]] std::optional<markup_colour> parse_colour(std::string_view inner, allowed_syntax allowed,
		                                                        const resolver& names)
		{
			if (allowed.raw_colour && inner.size() == hex_digits + 1 && inner.front() == hex_prefix)
			{
				std::array<int, triple_count> channel{};
				for (std::size_t at = 0; at < triple_count; ++at)
				{
					const std::string_view pair = inner.substr(1 + at * hex_pair, hex_pair);
					const bool hex = std::all_of(pair.begin(), pair.end(), [](char c)
					{
						return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
					});
					if (!hex || !parse_channel(pair, hex_base, channel[at]))
					{
						return std::nullopt;
					}
				}
				return from_channels(channel);
			}
			if (allowed.raw_colour && std::count(inner.begin(), inner.end(), triple_separator) == triple_count - 1)
			{
				std::array<int, triple_count> channel{};
				std::size_t start = 0;
				for (std::size_t at = 0; at < triple_count; ++at)
				{
					const std::size_t stop = at + 1 < triple_count ? inner.find(triple_separator, start) : inner.size();
					if (!parse_channel(inner.substr(start, stop - start), decimal_base, channel[at]))
					{
						return std::nullopt;
					}
					start = stop + 1;
				}
				return from_channels(channel);
			}
			if (allowed.named_colour && names.colour)
			{
				return names.colour(inner);
			}
			return std::nullopt;
		}

		[[nodiscard]] bool any_colour(allowed_syntax allowed)
		{
			return allowed.named_colour || allowed.raw_colour;
		}

		[[nodiscard]] bool any_syntax(allowed_syntax allowed)
		{
			return allowed.bold || allowed.italic || allowed.underline || allowed.strike || any_colour(allowed) ||
			       allowed.emoji;
		}

		// ":shortcode:" at `at` naming a known emoji: its codepoint and length, else 0.
		[[nodiscard]] int match_emoji(std::string_view text, std::size_t at, const resolver& names, std::size_t& length)
		{
			if (!names.emoji)
			{
				return 0;
			}
			const std::size_t close = text.find(emoji_delimiter, at + 1);
			if (close == std::string_view::npos || close == at + 1)
			{
				return 0;
			}
			length = close - at + 1;
			return names.emoji(text.substr(at + 1, close - at - 1));
		}

		// "{}" / "{N}" at `at` naming an argument that exists: its index and length.
		[[nodiscard]] bool match_placeholder(std::string_view text, std::size_t at, std::size_t& next_auto,
		                                     std::size_t argument_count, std::size_t& index, std::size_t& length)
		{
			const std::size_t close = text.find(placeholder_close, at);
			if (close == std::string_view::npos)
			{
				return false;
			}
			const std::string_view digits = text.substr(at + 1, close - at - 1);
			std::size_t wanted = next_auto;
			if (!digits.empty())
			{
				const auto [stopped, failure] =
					std::from_chars(digits.data(), digits.data() + digits.size(), wanted, decimal_base);
				if (failure != std::errc{} || stopped != digits.data() + digits.size())
				{
					return false;
				}
			}
			if (wanted >= argument_count)
			{
				return false; // a slot with nothing to fill it stays literal
			}
			if (digits.empty())
			{
				++next_auto;
			}
			index = wanted;
			length = close - at + 1;
			return true;
		}

		// Appends `text`, every byte of it sourced from raw [begin, end).
		void add_literal(std::vector<token>& tokens, std::string_view text, std::size_t begin, std::size_t end)
		{
			if (tokens.empty() || tokens.back().kind != token_kind::literal || tokens.back().argument_ink.has_value())
			{
				tokens.push_back(token{});
			}
			tokens.back().text += text;
			for (std::size_t at = 0; at < text.size(); ++at)
			{
				tokens.back().sources.push_back(
					source_range{static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end)});
			}
		}

		// An argument's text, sourced from its placeholder [begin, end): its own token when it has an ink.
		void add_argument(std::vector<token>& tokens, std::string_view text, std::size_t begin, std::size_t end,
		                  const std::optional<markup_colour>& ink)
		{
			if (ink.has_value())
			{
				token inked;
				inked.argument_ink = ink;
				tokens.push_back(std::move(inked));
				tokens.back().text = text;
				tokens.back().sources.assign(
					text.size(), source_range{static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end)});
				return;
			}
			add_literal(tokens, text, begin, end);
		}

		// An escape at `at` (rest starts with the backslash): appends what it stands for, returns the bytes used.
		[[nodiscard]] std::size_t lex_escape(std::vector<token>& tokens, std::string_view rest, std::size_t at,
		                                     allowed_syntax allowed)
		{
			// \\ -> \, and \ before [ ** * __ _ ~~ ~ : makes them literal; any other backslash is itself
			const std::string_view after = rest.substr(1);
			if (after.front() == escape_char || (any_colour(allowed) && after.front() == tag_open) ||
			    (allowed.emoji && after.front() == emoji_delimiter))
			{
				add_literal(tokens, after.substr(0, 1), at, at + 2);
				return 2;
			}
			if (allowed.bold && after.starts_with(bold_marker))
			{
				add_literal(tokens, bold_marker, at, at + 1 + bold_marker.size());
				return 1 + bold_marker.size();
			}
			if ((allowed.italic || allowed.bold) && after.front() == italic_marker)
			{
				add_literal(tokens, after.substr(0, 1), at, at + 2);
				return 2;
			}
			for (const auto& [enabled, pair] : {std::pair{allowed.underline, underline_marker},
			                                    std::pair{allowed.strike, strike_marker}})
			{
				// "\__" keeps both characters literal, "\_" the one
				if (enabled && after.starts_with(pair))
				{
					add_literal(tokens, pair, at, at + 1 + pair.size());
					return 1 + pair.size();
				}
				if (enabled && after.front() == pair.front())
				{
					add_literal(tokens, after.substr(0, 1), at, at + 2);
					return 2;
				}
			}
			add_literal(tokens, rest.substr(0, 1), at, at + 1);
			return 1;
		}

		// Pass 1: split the text into literal text and candidate tags. Arguments land as literal text here.
		[[nodiscard]] std::vector<token> lex(std::string_view text, std::span<const std::string> arguments,
		                                     std::span<const std::optional<markup_colour>> argument_inks,
		                                     allowed_syntax allowed, const resolver& names)
		{
			std::vector<token> tokens;
			std::size_t next_auto = 0;
			std::size_t at = 0;
			while (at < text.size())
			{
				const std::string_view rest = text.substr(at);
				std::size_t length = 0;
				std::size_t index = 0;
				if (rest.front() == escape_char && rest.size() > 1 && any_syntax(allowed))
				{
					at += lex_escape(tokens, rest, at, allowed);
				}
				// only a template (one with arguments) escapes braces: typed text keeps "{{" as typed
				else if (!arguments.empty() &&
				         (rest.starts_with(literal_open_brace) || rest.starts_with(literal_close_brace)))
				{
					add_literal(tokens, rest.substr(0, 1), at, at + literal_open_brace.size());
					at += literal_open_brace.size();
				}
				else if (rest.front() == placeholder_open &&
				         match_placeholder(text, at, next_auto, arguments.size(), index, length))
				{
					// DATA: never lexed, never a tag
					const std::optional<markup_colour> ink =
						index < argument_inks.size() ? argument_inks[index] : std::nullopt;
					add_argument(tokens, arguments[index], at, at + length, ink);
					at += length;
				}
				else if (allowed.bold && rest.starts_with(bold_marker))
				{
					tokens.push_back(marker(token_kind::bold, text, at, bold_marker.size()));
					at += bold_marker.size();
				}
				else if (allowed.underline && rest.starts_with(underline_marker))
				{
					tokens.push_back(marker(token_kind::underline, text, at, underline_marker.size()));
					at += underline_marker.size();
				}
				else if (allowed.strike && rest.starts_with(strike_marker))
				{
					tokens.push_back(marker(token_kind::strike, text, at, strike_marker.size()));
					at += strike_marker.size();
				}
				else if (allowed.italic && rest.front() == italic_marker)
				{
					tokens.push_back(marker(token_kind::italic, text, at, 1));
					++at;
				}
				else if (any_colour(allowed) && rest.starts_with(colour_close))
				{
					tokens.push_back(token{token_kind::colour_close, std::string(colour_close),
					                       each_byte(at, colour_close.size())});
					at += colour_close.size();
				}
				else if (const std::size_t end = rest.find(tag_end);
				         any_colour(allowed) && rest.front() == tag_open && end != std::string_view::npos &&
				         parse_colour(rest.substr(1, end - 1), allowed, names).has_value())
				{
					tokens.push_back(token{token_kind::colour_open, std::string(rest.substr(0, end + 1)),
					                       each_byte(at, end + 1), *parse_colour(rest.substr(1, end - 1), allowed, names)});
					at += end + 1;
				}
				else if (const int codepoint = allowed.emoji && rest.front() == emoji_delimiter
				                                   ? match_emoji(text, at, names, length) : 0;
				         codepoint != 0)
				{
					// one edit unit: every byte of the shortcode maps to the whole of it
					token glyph{token_kind::emoji, std::string(rest.substr(0, length))};
					glyph.sources.assign(length, source_range{static_cast<std::uint32_t>(at),
					                                          static_cast<std::uint32_t>(at + length)});
					glyph.codepoint = codepoint;
					tokens.push_back(std::move(glyph));
					at += length;
				}
				else
				{
					add_literal(tokens, rest.substr(0, 1), at, at + 1);
					++at;
				}
			}
			return tokens;
		}

		// A style marker pairs with the next one that can close it; any it cannot pair turns literal.
		void match_markers(std::vector<token>& tokens, token_kind kind)
		{
			std::optional<std::size_t> open;
			for (std::size_t at = 0; at < tokens.size(); ++at)
			{
				if (tokens[at].kind != kind)
				{
					continue;
				}
				if (open && tokens[at].can_close)
				{
					if (at == *open + 1)
					{
						// an empty pair ("****") formats nothing, so both stay text
						tokens[*open].kind = token_kind::literal;
						tokens[at].kind = token_kind::literal;
					}
					open.reset(); // a pair: both stay markers
				}
				else if (tokens[at].can_open)
				{
					if (open)
					{
						tokens[*open].kind = token_kind::literal;
					}
					open = at;
				}
				else
				{
					tokens[at].kind = token_kind::literal;
				}
			}
			if (open)
			{
				tokens[*open].kind = token_kind::literal;
			}
		}

		// Pass 2: a tag counts only when it pairs; an unpaired marker or an unmatched [x] / [/] turns back into text.
		void match(std::vector<token>& tokens)
		{
			match_markers(tokens, token_kind::bold);
			match_markers(tokens, token_kind::italic);
			match_markers(tokens, token_kind::underline);
			match_markers(tokens, token_kind::strike);
			std::vector<std::size_t> opens;
			for (std::size_t at = 0; at < tokens.size(); ++at)
			{
				if (tokens[at].kind == token_kind::colour_open)
				{
					opens.push_back(at);
				}
				else if (tokens[at].kind == token_kind::colour_close)
				{
					if (opens.empty())
					{
						tokens[at].kind = token_kind::literal;
					}
					else
					{
						opens.pop_back();
					}
				}
			}
			for (const std::size_t unclosed : opens)
			{
				tokens[unclosed].kind = token_kind::literal;
			}
		}

		[[nodiscard]] bool same_colour(const std::optional<markup_colour>& a, const std::optional<markup_colour>& b)
		{
			if (a.has_value() != b.has_value())
			{
				return false;
			}
			return !a.has_value() || (a->r == b->r && a->g == b->g && a->b == b->b);
		}
	}

	std::vector<span> parse(std::string_view text, std::span<const std::string> arguments, allowed_syntax allowed,
	                        const resolver& names)
	{
		return parse(text, arguments, {}, allowed, names);
	}

	std::vector<span> parse(std::string_view text, std::span<const std::string> arguments,
	                        std::span<const std::optional<markup_colour>> argument_inks, allowed_syntax allowed,
	                        const resolver& names)
	{
		std::vector<token> tokens = lex(text, arguments, argument_inks, allowed, names);
		match(tokens);
		std::vector<span> spans;
		weight face = weight::regular;
		bool italic = false;
		bool underline = false;
		bool strike = false;
		std::vector<markup_colour> inks; // the colour stack; the top is the live ink
		for (token& piece : tokens)
		{
			const std::optional<markup_colour> ink =
				inks.empty() ? std::nullopt : std::optional<markup_colour>(inks.back());
			switch (piece.kind)
			{
			case token_kind::bold:
				face = face == weight::bold ? weight::regular : weight::bold;
				break;
			case token_kind::italic:
				italic = !italic;
				break;
			case token_kind::underline:
				underline = !underline;
				break;
			case token_kind::strike:
				strike = !strike;
				break;
			case token_kind::colour_open:
				inks.push_back(piece.ink);
				break;
			case token_kind::colour_close:
				inks.pop_back();
				break;
			case token_kind::emoji:
				spans.push_back(
					span{piece.text, face, italic, underline, strike, ink, piece.codepoint, std::move(piece.sources)});
				break;
			case token_kind::literal:
			default:
			{
				const std::optional<markup_colour> literal_ink =
					piece.argument_ink.has_value() ? piece.argument_ink : ink;
				if (spans.empty() || spans.back().emoji_codepoint != 0 || spans.back().face != face ||
				    spans.back().italic != italic || spans.back().underline != underline ||
				    spans.back().strike != strike || !same_colour(spans.back().ink, literal_ink))
				{
					spans.push_back(span{std::string{}, face, italic, underline, strike, literal_ink, 0, {}});
				}
				spans.back().text += piece.text;
				spans.back().sources.insert(spans.back().sources.end(), piece.sources.begin(), piece.sources.end());
				break;
			}
			}
		}
		return spans;
	}

	std::size_t visible_length(std::string_view text, allowed_syntax allowed)
	{
		std::size_t length = 0;
		for (const span& part : parse(text, {}, allowed, resolver{}))
		{
			length += part.text.size();
		}
		return length;
	}

	std::string escape(std::string_view text)
	{
		std::string escaped;
		escaped.reserve(text.size());
		for (const char character : text)
		{
			if (character == escape_char || character == tag_open || character == italic_marker ||
			    character == underline_marker.front() || character == strike_marker.front() ||
			    character == emoji_delimiter)
			{
				escaped += escape_char;
			}
			escaped += character;
		}
		return escaped;
	}

	std::string plain_text(const std::vector<span>& spans)
	{
		std::string text;
		for (const span& part : spans)
		{
			text += part.text;
		}
		return text;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test_argument_inks()
	{
		hb::shared::util::self_test_checks check;
		constexpr markup_colour pale{200, 200, 255};
		constexpr markup_colour green{0, 255, 0};
		const std::optional<markup_colour> plain_ink = std::nullopt;
		const resolver names{};
		// the spans as (text, ink) pairs, so a case states exactly what it expects
		using piece = std::pair<std::string, std::optional<markup_colour>>;
		const auto pieces = [](const std::vector<span>& spans)
		{
			std::vector<piece> out;
			for (const span& part : spans)
			{
				out.emplace_back(part.text, part.ink);
			}
			return out;
		};
		const auto same = [](const std::vector<piece>& got, const std::vector<piece>& wanted)
		{
			return got.size() == wanted.size() &&
			       std::equal(got.begin(), got.end(), wanted.begin(), [](const piece& a, const piece& b)
			                  { return a.first == b.first && same_colour(a.second, b.second); });
		};

		const std::array<std::string, 1> one{"Sword"};
		const std::array<std::optional<markup_colour>, 1> one_pale{pale};
		check(same(pieces(parse("Take {} now", one, one_pale, all_syntax, names)),
		           {{"Take ", plain_ink}, {"Sword", pale}, {" now", plain_ink}}),
		      "rich text inks: an inked {} is its own span in its ink, the text around it in the caller's");
		check(same(pieces(parse("Take {} now", one, {}, all_syntax, names)), {{"Take Sword now", plain_ink}}),
		      "rich text inks: no ink span reads as the plain parse");

		const std::array<std::string, 2> two{"A", "B"};
		const std::array<std::optional<markup_colour>, 2> first_pale{pale, std::nullopt};
		check(same(pieces(parse("{1} and {0}", two, first_pale, all_syntax, names)),
		           {{"B and ", plain_ink}, {"A", pale}}),
		      "rich text inks: {N} takes argument N's ink; an empty entry leaves its argument uninked");

		const std::array<std::string, 3> three{"a", "b", "c"};
		check(same(pieces(parse("{} {} {}", three, one_pale, all_syntax, names)),
		           {{"a", pale}, {" b c", plain_ink}}),
		      "rich text inks: an ink span shorter than the arguments inks only the ones it covers");

		check(same(pieces(parse("{{{}}}", one, one_pale, all_syntax, names)),
		           {{"{", plain_ink}, {"Sword", pale}, {"}", plain_ink}}),
		      "rich text inks: escaped braces stay literal beside an inked argument");

		check(same(pieces(parse("[#00ff00]x{}y[/]", one, one_pale, all_syntax, names)),
		           {{"x", green}, {"Sword", pale}, {"y", green}}) &&
		          same(pieces(parse("[#00ff00]x{}y[/]", one, {}, all_syntax, names)), {{"xSwordy", green}}),
		      "rich text inks: an argument's ink wins over the colour tag around it; without one it takes the tag's");

		// next_auto: {} after {N} still counts from its own position, exactly as the plain parse reads it
		const std::array<std::optional<markup_colour>, 3> all_empty{};
		const std::string_view mixed = "{} {1} {} {}";
		check(plain_text(parse(mixed, three, all_empty, all_syntax, names)) ==
		              plain_text(parse(mixed, three, all_syntax, names)) &&
		          plain_text(parse(mixed, three, all_syntax, names)) == "a b b c",
		      "rich text inks: the argument order (next_auto) matches the plain parse");
		return check.ok();
	}
#endif

} // namespace hb::shared::game::rich_text
