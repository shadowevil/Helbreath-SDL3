#include "spell_text.h"

#include "lang.h"

#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstddef>

#ifdef DEF_CLAUDE_TESTING
#include "shared/util/log.h"

#include <string>
#include <unordered_set>
#endif

namespace hb::client::spell_text
{
	namespace
	{

		// lang.json id -> string; the translated value for the id (item_text's helper, same job)
		std::string localized(std::string_view id)
		{
			return std::string(lang::get(id));
		}

		// replaces every occurrence of `key` in `text` with `value`
		void inject(std::string& text, std::string_view key, std::string_view value)
		{
			for (std::size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size()))
			{
				text.replace(at, key.size(), value);
			}
		}

		[[nodiscard]] bool is_space(char c)
		{
			return c == ' ' || c == '\t' || c == '\n' || c == '\r';
		}

		// Every duration on the wire and in the spell cache is milliseconds; every duration a tooltip shows is
		// seconds. One named divisor rather than a literal at each of the three sites below.
		constexpr int milliseconds_per_second = 1000;

#ifdef DEF_CLAUDE_TESTING

		// AN UNBINDABLE TOKEN IS NOW LOUD IN DEBUG, because it was silent for months and a player saw it.
		// `status_effect.arrow_protection.description` asked for {arrow_protection_pct}, which the status bar's
		// value list does not bind and deliberately never will, and the braces printed verbatim under a live
		// icon until somebody happened to hover it. Nothing anywhere reported it.
		//
		// WHY THIS AND NOT ONE SHARED TOKEN LIST. There are three vocabularies, not one - the spell book's, the
		// status bar's and item_text's {v1}/{v2} - and they are separate ON PURPOSE: {status_duration} means the
		// AUTHORED full duration in a spell description and the status bar refuses to bind it because it only
		// holds the REMAINING time. Merging the lists would make that collision easier to write, not harder. So
		// the check goes where every vocabulary already funnels through - the substitution itself - and asks the
		// only question that holds for all of them: did this text name something the caller could not answer.
		//
		// It does NOT change what is drawn. The placeholder still renders verbatim (4.29), which is the whole
		// house rule for un-delivered content; this only makes sure the gap is also written down.
		//
		// ONCE PER NAME, mirroring lang.cpp's missing-id report: weave runs every frame a tooltip is up, so a
		// per-frame warning would bury the log it is meant to make readable.
		std::unordered_set<std::string>& reported_unbound_tokens()
		{
			static std::unordered_set<std::string> reported;
			return reported;
		}

		// A token name is lowercase, digits and underscores - the shape every authored placeholder has. Prose
		// that merely contains braces is not a failed binding, so it is not reported as one.
		[[nodiscard]] bool looks_like_token_name(std::string_view name)
		{
			if (name.empty())
			{
				return false;
			}
			return std::all_of(name.begin(), name.end(),
			                   [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; });
		}

		void report_unbound_token(std::string_view name)
		{
			if (!looks_like_token_name(name))
			{
				return;
			}
			if (reported_unbound_tokens().insert(std::string(name)).second)
			{
				log::warning("description token {{{}}} is not bound by any value list - it will print verbatim",
				             name);
			}
		}

#endif // DEF_CLAUDE_TESTING

	} // namespace

	std::string element_name(hb::shared::game::damage_element which)
	{
		switch (which)
		{
		case hb::shared::game::damage_element::magic:
			return localized("spell.element.magic");
		case hb::shared::game::damage_element::earth:
			return localized("spell.element.earth");
		case hb::shared::game::damage_element::lightning:
			return localized("spell.element.lightning");
		case hb::shared::game::damage_element::fire:
			return localized("spell.element.fire");
		case hb::shared::game::damage_element::ice:
			return localized("spell.element.ice");
		default:
			return {}; // a code this client does not know (see spell_text.h) - omitted, never guessed
		}
	}

	std::string lock_reason(spell_lock lock)
	{
		switch (lock)
		{
		case spell_lock::insufficient_int:
			return localized("spell.locked.insufficient_int");
		case spell_lock::insufficient_spirit:
			return localized("spell.locked.insufficient_spirit");
		case spell_lock::none:
		default:
			return {};
		}
	}

	std::string mana_line(int mana)
	{
		if (mana <= 0)
		{
			return {}; // a spell that costs nothing says nothing about mana
		}
		std::string text = localized("spell.tooltip.mana");
		inject(text, "{n}", std::to_string(mana));
		return text;
	}

	std::string element_line(hb::shared::game::damage_element which)
	{
		const std::string name = element_name(which);
		if (name.empty())
		{
			return {};
		}
		std::string text = localized("spell.tooltip.element");
		inject(text, "{name}", name);
		return text;
	}

	std::string required_int_line(int required_int)
	{
		if (required_int <= 0)
		{
			return {};
		}
		std::string text = localized("spell.tooltip.required_int");
		inject(text, "{n}", std::to_string(required_int));
		return text;
	}

	std::string required_spirit_line(int required_spirit)
	{
		if (required_spirit <= 0)
		{
			return {};
		}
		std::string text = localized("spell.tooltip.required_spirit");
		inject(text, "{n}", std::to_string(required_spirit));
		return text;
	}

	std::string duration_text(int milliseconds)
	{
		if (milliseconds <= 0)
		{
			return {};
		}
		// WHOLE SECONDS where they divide, one decimal otherwise. A status is authored in whole seconds today
		// (Blizzard's freeze is 2000 ms), and "2 seconds" is what a player reads; a future 1500 ms rider must
		// not silently round to "1 second" or grow a bogus "1.0".
		const int whole = milliseconds / milliseconds_per_second;
		const int remainder = milliseconds % milliseconds_per_second;
		std::string value;
		if (remainder == 0)
		{
			value = std::to_string(whole);
		}
		else
		{
			// one decimal, floored - the same direction every other rounding in a tooltip takes
			value = std::to_string(whole) + "." + std::to_string(remainder / (milliseconds_per_second / 10));
		}
		// SINGULAR and PLURAL are separate lang.json entries, not a suffixed "s": the plural rule is the
		// translator's, and several languages do not form it by appending a letter.
		std::string text = localized(milliseconds == milliseconds_per_second ? "spell.duration.second"
		                                                                    : "spell.duration.seconds");
		inject(text, "{n}", value);
		return text;
	}

	std::vector<description_span> weave(std::string_view text, std::span<const description_value> values)
	{
		std::vector<description_span> spans;
		if (text.empty())
		{
			return spans;
		}
		// Appends prose, merging into the previous prose run so the wrap never sees two adjacent
		// non-emphasis runs (which would break a word across a run boundary).
		const auto push_prose = [&spans](std::string_view piece)
		{
			if (piece.empty())
			{
				return;
			}
			if (!spans.empty() && !spans.back().emphasis)
			{
				spans.back().text.append(piece);
				return;
			}
			spans.push_back(description_span{std::string(piece), false});
		};

		std::size_t cursor = 0;
		while (cursor < text.size())
		{
			const std::size_t open = text.find('{', cursor);
			if (open == std::string_view::npos)
			{
				push_prose(text.substr(cursor));
				break;
			}
			const std::size_t close = text.find('}', open + 1);
			if (close == std::string_view::npos)
			{
				push_prose(text.substr(cursor)); // an unterminated brace is just prose
				break;
			}
			push_prose(text.substr(cursor, open - cursor));
			const std::string_view name = text.substr(open + 1, close - open - 1);
			const auto found = std::find_if(values.begin(), values.end(),
			                                [name](const description_value& value)
			                                { return value.first == name; });
			if (found != values.end())
			{
				spans.push_back(description_span{found->second, true});
			}
			else
			{
				// A value this build does not hold: the placeholder stays VERBATIM (4.29) rather than
				// becoming a hole in the sentence, so an unresolved value is visible instead of silent.
				// In a debug build it is also WRITTEN DOWN, once per name - see report_unbound_token.
				push_prose(text.substr(open, close - open + 1));
#ifdef DEF_CLAUDE_TESTING
				report_unbound_token(name);
#endif
			}
			cursor = close + 1;
		}
		return spans;
	}

	std::vector<std::vector<description_span>> wrap_spans(std::span<const description_span> spans,
	                                                      int wrap_width,
	                                                      const std::function<int(std::string_view)>& measure)
	{
		std::vector<std::vector<description_span>> lines;
		if (spans.empty() || wrap_width <= 0 || !measure)
		{
			return lines;
		}
		// Pass one: the sentence as WORDS, each carrying its run's emphasis and whether whitespace actually
		// separated it from the word before. That second flag is what stops "{damage_min}-{damage_max}" from
		// wrapping out as "3 - 8": a run boundary is not a word boundary, and only real whitespace is.
		struct token
		{
			std::string_view text;
			bool emphasis = false;
			bool space_before = false;
		};
		std::vector<token> words;
		bool pending_space = false;
		for (const description_span& span : spans)
		{
			std::size_t at = 0;
			while (at < span.text.size())
			{
				if (is_space(span.text[at]))
				{
					pending_space = true;
					++at;
					continue;
				}
				const std::size_t start = at;
				while (at < span.text.size() && !is_space(span.text[at]))
				{
					++at;
				}
				words.push_back(token{std::string_view(span.text).substr(start, at - start), span.emphasis,
				                      pending_space && !words.empty()});
				pending_space = false;
			}
		}

		// Pass two: greedy fill. A word is merged into the line's last run when the emphasis matches, so a
		// line is drawn as few pieces as possible.
		std::vector<description_span> current;
		int current_width = 0;
		const auto append = [&current](std::string_view piece, bool emphasis)
		{
			if (!current.empty() && current.back().emphasis == emphasis)
			{
				current.back().text.append(piece);
				return;
			}
			current.push_back(description_span{std::string(piece), emphasis});
		};
		const int space_width = measure(" ");
		for (const token& word : words)
		{
			const int word_width = measure(word.text);
			const int separator = (!current.empty() && word.space_before) ? space_width : 0;
			if (!current.empty() && current_width + separator + word_width > wrap_width && word.space_before)
			{
				// break HERE - and only where whitespace already allowed it, so a value welded to its
				// punctuation never comes apart
				lines.push_back(current);
				current.clear();
				current_width = 0;
			}
			else if (separator > 0)
			{
				append(" ", current.back().emphasis);
				current_width += separator;
			}
			append(word.text, word.emphasis);
			current_width += word_width;
		}
		if (!current.empty())
		{
			lines.push_back(current);
		}
		return lines;
	}

} // namespace hb::client::spell_text
