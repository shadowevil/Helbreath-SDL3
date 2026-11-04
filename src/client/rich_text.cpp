#include "rich_text.h"

#include "asset_archives.h"
#include "client_config.h"
#include "ui_math.h" // with_alpha, scaled_alpha - the faded run inks
#include "emoji_store.h"

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <utility>

namespace hb::client::rich_text
{
	namespace
	{
		namespace shared_text = hb::shared::game::rich_text;

		// The colours markup may name, from data/text_colors.json; loaded once (load_colours).
		struct named_colour
		{
			std::string name;
			markup_colour ink;
		};
		[[nodiscard]] std::vector<named_colour>& colour_names()
		{
			static std::vector<named_colour> names;
			return names;
		}
		constexpr std::string_view colours_entry = "data/text_colors.json";
		constexpr char hex_prefix = '#';
		constexpr char word_break = ' ';
		constexpr char hard_break = '\n'; // a lang.json newline: ends the row, wrapping or not
		constexpr std::uint8_t opaque = 255;

		// the client's tables behind the shared parse
		[[nodiscard]] const shared_text::resolver& client_names()
		{
			static const shared_text::resolver names{
				[](std::string_view name) -> std::optional<markup_colour>
				{
					for (const named_colour& entry : colour_names())
					{
						if (entry.name == name)
						{
							return entry.ink;
						}
					}
					return std::nullopt;
				},
				[](std::string_view shortcode) { return emoji_store::codepoint_for(shortcode); }};
			return names;
		}

		[[nodiscard]] std::optional<color> to_color(const std::optional<markup_colour>& ink)
		{
			if (!ink)
			{
				return std::nullopt;
			}
			return color{ink->r, ink->g, ink->b, opaque};
		}

		// Spans split into words: each piece knows whether a space stands before it.
		struct piece
		{
			const span* source = nullptr;
			std::string text;
			std::vector<shared_text::source_range> sources;
			bool space_before = false;
			int width = 0;
			int breaks_before = 0; // hard line breaks ahead of this piece
		};

		// The ONE place a style picks its face: the real bold / italic face when the set has one, else a synthetic
		// embolden / slant of what it has.
		struct styled_face
		{
			font& face;
			font::synthetic_style style;
		};
		[[nodiscard]] styled_face resolve(const faces& face_set, weight face, bool italic)
		{
			const bool bold = face == weight::bold;
			if (italic && !bold && face_set.italic != nullptr)
			{
				return styled_face{*face_set.italic, {}};
			}
			font& base = bold && face_set.bold != nullptr ? *face_set.bold : face_set.regular;
			return styled_face{base, font::synthetic_style{bold && face_set.bold == nullptr, italic ? italic_slant : 0.0f}};
		}

		// The underline / strike rules of a run `width` px wide drawn with its top at y, in `ink`, sheared with its
		// slant; the shadow (when it shows) is the same rule one px down-right, as the glyphs' is.
		void draw_rules(renderer& target, bool underline, bool strike, font& face, float x, float y, float width,
		                float scale, float slant, const color& ink, const color& shadow)
		{
			for (const auto& [wanted, kind] : {std::pair{underline, font::rule_kind::underline},
			                                   std::pair{strike, font::rule_kind::strike}})
			{
				if (!wanted)
				{
					continue;
				}
				if (shadow.a != 0)
				{
					face.draw_rule(target, kind, x + rule_shadow_offset, y + rule_shadow_offset, width, scale, shadow, slant);
				}
				face.draw_rule(target, kind, x, y, width, scale, ink, slant);
			}
		}

		[[nodiscard]] std::vector<piece> split_pieces(const std::vector<span>& spans, const faces& face_set)
		{
			std::vector<piece> pieces;
			bool pending_space = false;
			int pending_breaks = 0;
			for (const span& part : spans)
			{
				if (part.emoji_codepoint != 0)
				{
					const int width = face_set.emoji != nullptr
					    ? static_cast<int>(std::ceil(face_set.emoji->measure_emoji(part.emoji_codepoint) * face_set.scale))
					    : 0;
					pieces.push_back(piece{&part, part.text, part.sources, pending_space, width, pending_breaks});
					pending_space = false;
					pending_breaks = 0;
					continue;
				}
				bool open = false; // a piece of THIS span is being extended
				for (std::size_t at = 0; at < part.text.size(); ++at)
				{
					const char character = part.text[at];
					if (character == hard_break)
					{
						++pending_breaks;
						pending_space = false;
						open = false;
						continue;
					}
					if (character == word_break)
					{
						pending_space = true;
						open = false;
						continue;
					}
					if (!open)
					{
						pieces.push_back(piece{&part, std::string{}, {}, pending_space, 0, pending_breaks});
						pending_space = false;
						pending_breaks = 0;
						open = true;
					}
					pieces.back().text += character;
					if (at < part.sources.size())
					{
						pieces.back().sources.push_back(part.sources[at]);
					}
				}
			}
			for (piece& part : pieces)
			{
				if (part.source->emoji_codepoint == 0)
				{
					const styled_face picked = resolve(face_set, part.source->face, part.source->italic);
					part.width = static_cast<int>(
						std::ceil(static_cast<float>(picked.face.measure_text_styled(part.text, picked.style)) * face_set.scale));
				}
			}
			return pieces;
		}

	}

	bool load_colours(const asset_archives& archives)
	{
		std::vector<named_colour>& names = colour_names();
		names.clear();
		const std::vector<std::uint8_t> bytes = archives.read_data(colours_entry);
		if (bytes.empty())
		{
			hb::log::error("rich_text: no {} - [name] colours render as plain text", colours_entry);
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			const allowed_syntax hex_only{false, false, false, true, false};
			for (const auto& [name, value] : document.items())
			{
				// read through the parser itself, so a name holds exactly what a [#rrggbb] tag would
				std::optional<markup_colour> ink;
				if (value.is_string() && !value.get<std::string>().empty() && value.get<std::string>().front() == hex_prefix)
				{
					const std::vector<span> probe =
						shared_text::parse("[" + value.get<std::string>() + "]x[/]", {}, hex_only, shared_text::resolver{});
					ink = probe.size() == 1 ? probe[0].ink : std::nullopt;
				}
				if (!ink)
				{
					hb::log::warning("rich_text: {} '{}' is not #rrggbb - skipped", colours_entry, name);
					continue;
				}
				names.push_back(named_colour{name, *ink});
			}
		}
		catch (const std::exception& error)
		{
			hb::log::error("rich_text: {} parse failed: {}", colours_entry, error.what());
			return false;
		}
		return !names.empty();
	}

	std::vector<span> parse(std::string_view text, std::span<const std::string> arguments, allowed_syntax allowed)
	{
		return shared_text::parse(text, arguments, allowed, client_names());
	}

	std::vector<span> parse(std::string_view text, std::span<const std::string> arguments, argument_inks inks,
	                        allowed_syntax allowed)
	{
		std::vector<std::optional<markup_colour>> marks;
		marks.reserve(inks.size());
		for (const std::optional<color>& ink : inks)
		{
			std::optional<markup_colour> mark;
			if (ink)
			{
				mark = markup_colour{ink->r, ink->g, ink->b};
			}
			marks.push_back(mark);
		}
		return shared_text::parse(text, arguments, marks, allowed, client_names());
	}

	block layout(const std::vector<span>& spans, const faces& face_set, int width)
	{
		return layout(spans, face_set, width, width);
	}

	block layout(const std::vector<span>& spans, const faces& face_set, int first_width, int continuation_width)
	{
		block laid;
		laid.wrap_width = first_width;
		laid.line_height = face_set.regular.get_line_height();
		for (const font* other : {face_set.bold, face_set.italic})
		{
			if (other != nullptr)
			{
				laid.line_height = std::max(laid.line_height, other->get_line_height());
			}
		}
		laid.line_height =
			static_cast<int>(std::ceil(static_cast<float>(laid.line_height) * face_set.scale)) + face_set.line_gap;
		const int space = static_cast<int>(std::ceil(static_cast<float>(face_set.regular.measure_text(" ")) * face_set.scale));
		const std::vector<piece> pieces = split_pieces(spans, face_set);
		row building;
		int pen = 0;
		std::size_t at = 0;
		while (at < pieces.size())
		{
			// a word is the pieces up to the next one with a space before it; it wraps as one
			std::size_t end = at + 1;
			int word_width = pieces[at].width;
			while (end < pieces.size() && !pieces[end].space_before && pieces[end].breaks_before == 0)
			{
				word_width += pieces[end].width;
				++end;
			}
			if (pieces[at].breaks_before > 0)
			{
				// a hard break ends the row; each further break leaves a blank row
				int blank_rows = pieces[at].breaks_before - 1;
				if (!building.runs.empty())
				{
					building.width = pen;
					laid.rows.push_back(std::move(building));
					building = row{};
					pen = 0;
				}
				else if (laid.rows.empty())
				{
					blank_rows = 0;
				}
				for (int blank = 0; blank < blank_rows; ++blank)
				{
					laid.rows.push_back(row{});
				}
			}
			const bool row_started = !building.runs.empty();
			const int gap = row_started && pieces[at].space_before ? space : 0;
			const int width = laid.rows.empty() ? first_width : continuation_width;
			if (row_started && pen + gap + word_width > width)
			{
				building.width = pen;
				laid.rows.push_back(std::move(building));
				building = row{};
				pen = 0;
			}
			else
			{
				pen += gap;
			}
			for (std::size_t part = at; part < end; ++part)
			{
				const span& source = *pieces[part].source;
				building.runs.push_back(run{pieces[part].text, pieces[part].sources, source.face, source.italic,
				                            source.underline, source.strike, to_color(source.ink),
				                            source.emoji_codepoint, pen, pieces[part].width});
				pen += pieces[part].width;
			}
			at = end;
		}
		if (!building.runs.empty())
		{
			building.width = pen;
			laid.rows.push_back(std::move(building));
		}
		laid.height = laid.line_height * static_cast<int>(laid.rows.size());
		return laid;
	}

	const block& paragraph::layout(std::string_view text, std::span<const std::string> arguments,
	                               allowed_syntax allowed, const faces& face_set, int width, argument_inks inks)
	{
		const bool same_syntax = m_allowed.bold == allowed.bold && m_allowed.italic == allowed.italic &&
		                         m_allowed.underline == allowed.underline && m_allowed.strike == allowed.strike &&
		                         m_allowed.named_colour == allowed.named_colour &&
		                         m_allowed.raw_colour == allowed.raw_colour && m_allowed.emoji == allowed.emoji;
		const bool same_arguments = std::equal(m_arguments.begin(), m_arguments.end(), arguments.begin(),
		                                       arguments.end());
		const bool same_inks = std::equal(m_argument_inks.begin(), m_argument_inks.end(), inks.begin(), inks.end());
		const int line_height = face_set.regular.get_line_height();
		if (m_width == width && m_face == &face_set.regular && m_line_height == line_height &&
		    m_scale == face_set.scale && m_line_gap == face_set.line_gap && same_syntax && same_arguments &&
		    same_inks && m_text == text)
		{
			return m_block;
		}
		m_line_height = line_height;
		m_text = std::string(text);
		m_arguments.assign(arguments.begin(), arguments.end());
		m_argument_inks.assign(inks.begin(), inks.end());
		m_allowed = allowed;
		m_face = &face_set.regular;
		m_scale = face_set.scale;
		m_line_gap = face_set.line_gap;
		m_width = width;
		m_block = rich_text::layout(parse(text, arguments, inks, allowed), face_set, width);
		return m_block;
	}

	int draw_centred(renderer& target, paragraph& cache, std::string_view text, std::span<const std::string> arguments,
	                 allowed_syntax allowed, font& face, int line_gap, int left, int width, int top, const color& ink,
	                 const color& shadow, argument_inks inks)
	{
		const faces face_set{face, nullptr, nullptr, nullptr, 1.0f, line_gap};
		const block& laid = cache.layout(text, arguments, allowed, face_set, width, inks);
		draw(target, laid, face_set, left, width, static_cast<float>(top), align::centre, ink, shadow, 1.0);
		return laid.height;
	}

	void draw_centred_in(renderer& target, paragraph& cache, std::string_view text, allowed_syntax allowed, font& face,
	                     const rect& box, int inset, const color& ink, const color& shadow)
	{
		const faces face_set{face};
		const int width = std::max(1, box.width - 2 * inset);
		const block& laid = cache.layout(text, {}, allowed, face_set, width);
		const int top = box.y + (box.height - laid.height) / 2;
		draw(target, laid, face_set, box.x + inset, width, static_cast<float>(top), align::centre, ink, shadow, 1.0);
	}

	std::size_t visible_units(const std::vector<span>& spans)
	{
		std::size_t units = 0;
		for (const span& part : spans)
		{
			units += part.emoji_codepoint != 0
			             ? 1
			             : static_cast<std::size_t>(std::count_if(part.text.begin(), part.text.end(),
			                                                      [](char c) { return c != word_break; }));
		}
		return units;
	}

	std::size_t visible_units(const block& laid)
	{
		std::size_t units = 0;
		for (const row& line : laid.rows)
		{
			for (const run& part : line.runs)
			{
				units += part.emoji_codepoint != 0 ? 1 : part.text.size();
			}
		}
		return units;
	}

	reveal_head draw_revealed(renderer& target, const block& laid, const faces& face_set, float left, float top,
	                          const color& ink, const color& shadow, std::size_t budget)
	{
		reveal_head head{left, top};
		for (std::size_t at = 0; at < laid.rows.size() && budget > 0; ++at)
		{
			const float y = top + static_cast<float>(laid.line_height) * static_cast<float>(at);
			head = reveal_head{left, y};
			for (const run& part : laid.rows[at].runs)
			{
				if (budget == 0)
				{
					break;
				}
				const float x = left + static_cast<float>(part.x);
				span piece{part.text, part.face, part.italic, part.underline, part.strike, std::nullopt,
				           part.emoji_codepoint, {}};
				if (part.ink)
				{
					piece.ink = markup_colour{part.ink->r, part.ink->g, part.ink->b};
				}
				if (part.emoji_codepoint == 0 && budget < part.text.size())
				{
					piece.text.resize(budget); // the reveal head is inside this run
				}
				budget -= part.emoji_codepoint != 0 ? 1 : piece.text.size();
				draw_span(target, piece, piece.text, face_set, x, y, ink, shadow);
				head.x = x + static_cast<float>(measure_span(piece, piece.text, face_set));
			}
		}
		return head;
	}

	block make(std::string_view template_text, std::span<const std::string> arguments, const faces& face_set,
	           int width)
	{
		return layout(parse(template_text, arguments), face_set, width);
	}

	void draw(renderer& target, const block& laid, const faces& face_set, int left, int width, float top,
	          align alignment, const color& ink, const color& shadow, double alpha)
	{
		for (std::size_t at = 0; at < laid.rows.size(); ++at)
		{
			const row& line = laid.rows[at];
			const float row_left = alignment == align::centre
			    ? static_cast<float>(left) + static_cast<float>(width - line.width) / 2.0f
			    : static_cast<float>(left);
			const float y = top + static_cast<float>(laid.line_height) * static_cast<float>(at);
			draw_row(target, laid, at, face_set, row_left, y, ink, shadow, alpha);
		}
	}

	int measure_span(const span& part, std::string_view text, const faces& face_set)
	{
		if (part.emoji_codepoint != 0)
		{
			return face_set.emoji != nullptr
			    ? static_cast<int>(std::ceil(face_set.emoji->measure_emoji(part.emoji_codepoint) * face_set.scale))
			    : 0;
		}
		const styled_face picked = resolve(face_set, part.face, part.italic);
		return static_cast<int>(
			std::ceil(static_cast<float>(picked.face.measure_text_styled(text, picked.style)) * face_set.scale));
	}

	void draw_span(renderer& target, const span& part, std::string_view text, const faces& face_set, float x, float y,
	               const color& ink, const color& shadow)
	{
		if (part.emoji_codepoint != 0)
		{
			if (face_set.emoji != nullptr)
			{
				face_set.emoji->draw_emoji_scaled(target, part.emoji_codepoint, x, y, face_set.scale, ink.a);
			}
			return;
		}
		const styled_face picked = resolve(face_set, part.face, part.italic);
		const color text_ink = to_color(part.ink).value_or(ink);
		picked.face.draw_text_styled(target, text, x, y, face_set.scale, text_ink, shadow, picked.style);
		draw_rules(target, part.underline, part.strike, picked.face, x, y,
		           static_cast<float>(measure_span(part, text, face_set)), face_set.scale, picked.style.slant, text_ink,
		           shadow);
	}

	void draw_row(renderer& target, const block& laid, std::size_t row_index, const faces& face_set, float x, float y,
	              const color& ink, const color& shadow, double alpha)
	{
		if (row_index >= laid.rows.size())
		{
			return;
		}
		draw_runs(target, laid.rows[row_index], face_set, x, y, ink, shadow, alpha, 1.0f);
	}

	void draw_runs(renderer& target, const row& line, const faces& face_set, float x, float y, const color& ink,
	               const color& shadow, double alpha, float position_scale)
	{
		const double fade = std::clamp(alpha, 0.0, 1.0);
		const color faded_shadow = with_alpha(shadow, fade);
		const run* previous = nullptr; // a rule runs on across the space between two ruled words of one row
		for (const run& part : line.runs)
		{
			const float run_x = x + static_cast<float>(part.x) * position_scale;
			const run* before = std::exchange(previous, &part);
			if (part.emoji_codepoint != 0)
			{
				if (face_set.emoji != nullptr)
				{
					face_set.emoji->draw_emoji_scaled(target, part.emoji_codepoint, run_x, y, face_set.scale,
					                                  scaled_alpha(opaque, fade));
				}
				continue;
			}
			const color text_ink = with_alpha(part.ink.value_or(ink), fade);
			const styled_face picked = resolve(face_set, part.face, part.italic);
			picked.face.draw_text_styled(target, part.text, run_x, y, face_set.scale, text_ink, faded_shadow,
			                             picked.style);
			const float run_width = static_cast<float>(part.width) * position_scale;
			for (const bool strike : {false, true})
			{
				const bool ruled = strike ? part.strike : part.underline;
				const bool joined = before != nullptr && before->emoji_codepoint == 0 &&
				                    (strike ? before->strike : before->underline);
				const float start = joined ? x + static_cast<float>(before->x + before->width) * position_scale : run_x;
				if (ruled)
				{
					draw_rules(target, !strike, strike, picked.face, start, y, run_x + run_width - start, face_set.scale,
					           picked.style.slant, text_ink, faded_shadow);
				}
			}
		}
	}

	bool is_shortcode_char(char character)
	{
		return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == '_';
	}

	bool emoji_ends_at(std::string_view text, std::size_t index)
	{
		for (const span& part : parse(text.substr(0, std::min(index, text.size())), {}, emoji_only_syntax))
		{
			if (part.emoji_codepoint != 0 && !part.sources.empty() && part.sources.front().end == index)
			{
				return true;
			}
		}
		return false;
	}

	std::vector<std::size_t> revealed_markers(const std::vector<span>& spans, std::size_t raw_length, std::size_t caret)
	{
		// which raw bytes some visible character came from; the rest are hidden markers
		std::vector<bool> covered(raw_length, false);
		for (const span& part : spans)
		{
			for (const shared_text::source_range& range : part.sources)
			{
				for (std::size_t at = range.begin; at < range.end && at < raw_length; ++at)
				{
					covered[at] = true;
				}
			}
		}
		const auto styled = [](const span& part)
		{
			return part.face == weight::bold || part.italic || part.underline || part.strike || part.ink.has_value();
		};
		std::vector<std::size_t> shown;
		std::size_t at = 0;
		while (at < spans.size())
		{
			if (!styled(spans[at]) || spans[at].sources.empty())
			{
				++at;
				continue;
			}
			// one region: consecutive styled spans (a nested style is still the same region)
			std::size_t begin = spans[at].sources.front().begin;
			std::size_t end = spans[at].sources.back().end;
			while (at < spans.size() && styled(spans[at]) && !spans[at].sources.empty())
			{
				end = spans[at].sources.back().end;
				++at;
			}
			while (begin > 0 && !covered[begin - 1])
			{
				--begin;
			}
			while (end < raw_length && !covered[end])
			{
				++end;
			}
			if (caret < begin || caret > end)
			{
				continue;
			}
			for (std::size_t byte = begin; byte < end; ++byte)
			{
				if (!covered[byte])
				{
					shown.push_back(byte);
				}
			}
		}
		return shown;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test()
	{
		bool passed = true;
		const auto check = [&passed](bool condition, std::string_view what)
		{
			if (!condition)
			{
				passed = false;
				hb::log::error("rich_text self-test FAILED: {}", what);
			}
		};
		const auto plain = [](std::string_view text) { return plain_text(parse(text, {})); };
		const auto spans_of = [](std::string_view text) { return parse(text, {}); };

		// arguments are data: their markup never parses
		const std::array<std::string, 2> hostile{"**Evil** [gold]Sword[/]", "[#ff0000]x[/] \\**"};
		const std::vector<span> injected = parse("Picked up {} x{}", hostile);
		check(injected.size() == 1 && injected[0].face == weight::regular && !injected[0].ink.has_value(),
		      "an argument's markup stays one plain span");
		check(plain_text(injected) == "Picked up **Evil** [gold]Sword[/] x[#ff0000]x[/] \\**",
		      "an argument is inserted verbatim");

		// the syntax
		const std::vector<span> bold = parse("**DANGER** health below {}%", std::array<std::string, 1>{"20"});
		check(bold.size() == 2 && bold[0].face == weight::bold && bold[0].text == "DANGER" &&
		          bold[1].text == " health below 20%",
		      "bold");
		const std::vector<span> named = spans_of("a [gold]b[/] c");
		check(named.size() == 3 && named[1].ink.has_value() && !named[2].ink.has_value(), "a named colour");
		const std::vector<span> hex = spans_of("[#FF8000]x[/]");
		check(hex.size() == 1 && hex[0].ink && hex[0].ink->r == 255 && hex[0].ink->g == 128 && hex[0].ink->b == 0,
		      "a hex colour");
		const std::vector<span> triple = spans_of("[255,128,0]x[/]");
		check(triple.size() == 1 && triple[0].ink && triple[0].ink->g == 128, "an r,g,b colour");
		const std::vector<span> nested = spans_of("[gold]a[bad]b[/]c[/]");
		check(nested.size() == 3 && nested[0].ink && nested[2].ink && nested[0].ink->r == nested[2].ink->r &&
		          nested[1].ink->r != nested[0].ink->r,
		      "colours nest as a stack");
		check(plain_text(parse("{{x}} {1} {0}", std::array<std::string, 2>{"A", "B"})) == "{x} B A",
		      "braces and numbered arguments");
		check(plain("{} {5}") == "{} {5}", "a placeholder with no argument stays literal");

		// strictness: malformed renders literally
		check(plain("[*]x[/]") == "[*]x[/]" && spans_of("[*]x[/]").size() == 1, "[*] is not a tag");
		check(plain("[hi]x[/]") == "[hi]x[/]", "an unknown name is not a tag");
		check(plain("[1,2]x[/]") == "[1,2]x[/]", "two numbers are not a colour");
		check(plain("[256,0,0]x[/]") == "[256,0,0]x[/]", "a channel above 255 is not a colour");
		check(plain("[#12345]x[/]") == "[#12345]x[/]", "five hex digits are not a colour");
		check(plain("a [/] b") == "a [/] b", "a lone [/] is literal");
		check(plain("[gold]never closed") == "[gold]never closed" && !spans_of("[gold]never closed")[0].ink,
		      "an unclosed opener is literal");
		check(plain("5 ** 3") == "5 ** 3" && spans_of("5 ** 3")[0].face == weight::regular, "a single ** is literal");
		check(plain("**a** **b") == "a **b", "the odd ** out is literal");
		const std::string mixed = "[*] [hi]x[/] 5 * 3 and 5 ** 3";
		check(plain(mixed) == mixed && spans_of(mixed).size() == 1, "stray markers in one line all stay literal");

		// escapes
		check(plain("\\[gold]x[/]") == "[gold]x[/]" && !spans_of("\\[gold]x[/]")[0].ink, "\\[ is literal");
		check(plain("\\**x**") == "**x**", "\\** is literal");
		check(plain("\\:smile:") == ":smile:", "\\: is literal");
		check(plain("a\\\\b") == "a\\b", "\\\\ is one backslash");
		check(plain("a\\b") == "a\\b", "any other backslash is itself");

		// subsets
		check(plain_text(parse("**x** [gold]y[/] \\[", {}, no_syntax)) == "**x** [gold]y[/] \\[",
		      "no_syntax keeps everything literal, escapes included");
		// italic
		const std::vector<span> slanted = spans_of("an *aside* here");
		check(slanted.size() == 3 && slanted[1].italic && slanted[1].text == "aside" && !slanted[2].italic,
		      "italic");
		check(plain("5 * 3") == "5 * 3" && !spans_of("5 * 3")[0].italic, "a single * is literal");
		check(plain("\\*x*") == "*x*" && !spans_of("\\*x*")[0].italic, "\\* is literal");
		const std::vector<span> both = spans_of("***x***");
		check(both.size() == 1 && both[0].face == weight::bold && both[0].italic && both[0].text == "x",
		      "*** is bold and italic");
		check(plain_text(parse("*x*", {}, allowed_syntax{true, false, false, false, false})) == "*x*",
		      "a subset without italic keeps * literal");

		// underline and strike, and every style combining with every other (HB-0484)
		const std::vector<span> ruled = spans_of("a __b__ ~~c~~");
		check(ruled.size() == 4 && ruled[1].underline && ruled[1].text == "b" && ruled[3].strike && !ruled[2].underline,
		      "underline and strike");
		check(plain("\\__x__") == "__x__" && plain("a\\_b") == "a_b" && plain("\\~~x~~") == "~~x~~",
		      "\\_ and \\~ escape");
		check(plain("snake_case __ x") == "snake_case __ x", "a lone _ or an unflanked __ is literal");
		const std::vector<span> chained = spans_of("**a *b __c ~~d~~__* e**");
		check(chained.size() == 5 && chained[3].face == weight::bold && chained[3].italic && chained[3].underline &&
		          chained[3].strike && chained[4].face == weight::bold && !chained[4].italic,
		      "styles nest as independent flags");
		check(visible_length("__a__ ~~b~~", typed_syntax) == 3, "underline and strike markers are not counted");

		const allowed_syntax chat_like{true, false, true, false, false};
		check(plain_text(parse("[#ff0000]x[/]", {}, chat_like)) == "[#ff0000]x[/]", "a subset can forbid raw colours");

		// a text box with formatting off (no_syntax) shows its value exactly as typed
		check(plain_text(parse("**x**", {}, no_syntax)) == "**x**", "a box with the flag off shows **x** literally");
		// the visible count the chat cap uses (shared with the server)
		check(visible_length("**hi** *a*", typed_syntax) == 4, "markers are not counted");
		check(visible_length("\\**x", typed_syntax) == 3, "an escape counts as what it shows");
		check(visible_length("**hi**", no_syntax) == 6, "with the flag off every byte counts");
		check(visible_length(":smile:", typed_syntax) == 7, "a shortcode counts as its letters");
		check(plain_text(parse("{{x}}", {}, typed_syntax)) == "{{x}}", "typed braces stay as typed");

		// reveal-on-caret (the live chat input)
		const std::string marked = "**hi** x";
		const std::vector<span> marked_spans = parse(marked, {}, typed_syntax);
		check(revealed_markers(marked_spans, marked.size(), 3) == std::vector<std::size_t>{0, 1, 4, 5},
		      "the caret inside a span reveals its markers");
		check(revealed_markers(marked_spans, marked.size(), 0).size() == 4 &&
		          revealed_markers(marked_spans, marked.size(), 6).size() == 4,
		      "the caret touching a marker reveals the span");
		check(revealed_markers(marked_spans, marked.size(), 8).empty(), "the caret leaving the span hides its markers");
		const std::vector<span> broken = parse("**hi*", {}, typed_syntax); // Backspace over the revealed closing '*'
		check(plain_text(broken) == "**hi*" && broken.size() == 1 && broken[0].face == weight::regular,
		      "backspace across a revealed closing marker un-formats");
		const std::vector<span> after = parse("**hi**x", {}, typed_syntax);
		check(after.size() == 2 && after[0].face == weight::bold && after[1].text == "x" &&
		          after[1].face == weight::regular,
		      "typing after the closing marker continues as plain text");
		check(plain_text(parse("****", {}, typed_syntax)) == "****" && visible_length("****", typed_syntax) == 4,
		      "an empty pair stays literal");

		// the typewriter's units: drawn characters only, markup and spaces cost none
		check(visible_units(parse("**ab** c", {})) == 3, "the typewriter counts visible characters, not markup");
		// a server sentence woven into markup stays verbatim, its value coloured
		const std::vector<span> woven = parse(escape("Deals *2x* [fire]") + "[value]12[/]", {});
		check(plain_text(woven) == "Deals *2x* [fire]12" && woven.back().ink.has_value(),
		      "escaped server text stays verbatim beside a coloured value");
		return passed;
	}
#endif

	std::string ink_open(const color& ink)
	{
		return std::format("[#{:02x}{:02x}{:02x}]", static_cast<int>(ink.r), static_cast<int>(ink.g),
		                   static_cast<int>(ink.b));
	}

} // namespace hb::client::rich_text
