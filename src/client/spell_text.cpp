#include "spell_text.h"

#include "rich_text.h" // escape - the description is server content inside our markup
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
	// A free-function API (spell_text.h), not a class, so these TU-private helpers have no class to be
	// private methods of; the anonymous namespace is their only encapsulation.
	namespace
	{
		// a woven value's markup: the "value" named colour (text_colors.json) the tooltip lifts it out of the grey with
		constexpr std::string_view value_open = "[value]";
		constexpr std::string_view value_close = "[/]";

#ifdef DEF_CLAUDE_TESTING

		// An unbound description token still renders verbatim (4.29); in debug it is also reported once per
		// name, so a missing binding is written down instead of only visible to whoever hovers it.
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
			return lang::localized("spell.element.magic");
		case hb::shared::game::damage_element::earth:
			return lang::localized("spell.element.earth");
		case hb::shared::game::damage_element::lightning:
			return lang::localized("spell.element.lightning");
		case hb::shared::game::damage_element::fire:
			return lang::localized("spell.element.fire");
		case hb::shared::game::damage_element::ice:
			return lang::localized("spell.element.ice");
		default:
			return {}; // a code this client does not know (see spell_text.h) - omitted, never guessed
		}
	}

	std::string lock_reason(spell_lock lock)
	{
		switch (lock)
		{
		case spell_lock::insufficient_int:
			return lang::localized("spell.locked.insufficient_int");
		case spell_lock::insufficient_spirit:
			return lang::localized("spell.locked.insufficient_spirit");
		case spell_lock::item_not_equipped:
			return lang::localized("spell.locked.item_not_equipped");
		case spell_lock::hands_not_free:
			return lang::localized("spell.locked.hands_not_free");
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
		std::string text = lang::localized("spell.tooltip.mana");
		lang::inject(text, "{n}", std::to_string(mana));
		return text;
	}

	std::string element_line(hb::shared::game::damage_element which)
	{
		const std::string name = element_name(which);
		if (name.empty())
		{
			return {};
		}
		std::string text = lang::localized("spell.tooltip.element");
		lang::inject(text, "{name}", name);
		return text;
	}

	std::string required_int_line(int required_int)
	{
		if (required_int <= 0)
		{
			return {};
		}
		std::string text = lang::localized("spell.tooltip.required_int");
		lang::inject(text, "{n}", std::to_string(required_int));
		return text;
	}

	std::string required_spirit_line(int required_spirit)
	{
		if (required_spirit <= 0)
		{
			return {};
		}
		std::string text = lang::localized("spell.tooltip.required_spirit");
		lang::inject(text, "{n}", std::to_string(required_spirit));
		return text;
	}

	std::string required_level_line(int required_level)
	{
		if (required_level <= 0)
		{
			return {};
		}
		std::string text = lang::localized("spell.tooltip.required_level");
		lang::inject(text, "{n}", std::to_string(required_level));
		return text;
	}

	std::string required_item_line(std::string_view item_name)
	{
		if (item_name.empty())
		{
			return {};
		}
		std::string text = lang::localized("spell.tooltip.required_item");
		lang::inject(text, "{name}", item_name);
		return text;
	}

	std::string requires_wand_line(bool requires_wand)
	{
		return requires_wand ? lang::localized("spell.tooltip.requires_wand") : std::string{};
	}

	std::string duration_text(int milliseconds)
	{
		// an int, not units::milliseconds_per_second: duration_text splits seconds and tenths with integer / and %
		constexpr int integer_milliseconds_per_second = 1000;
		constexpr int tenths_per_unit = 10; // the one decimal a fractional duration shows

		if (milliseconds <= 0)
		{
			return {};
		}
		// whole seconds where they divide, else one decimal, so 1500 ms never rounds to "1 second"
		const int whole = milliseconds / integer_milliseconds_per_second;
		const int remainder = milliseconds % integer_milliseconds_per_second;
		std::string value;
		if (remainder == 0)
		{
			value = std::to_string(whole);
		}
		else
		{
			// one decimal, floored - the same direction every other rounding in a tooltip takes
			const int tenths = remainder / (integer_milliseconds_per_second / tenths_per_unit);
			value = std::to_string(whole) + "." + std::to_string(tenths);
		}
		// singular and plural are separate entries: the plural rule is the translator's, not a suffixed "s"
		std::string text = lang::localized(milliseconds == integer_milliseconds_per_second ? "spell.duration.second"
		                                                                            : "spell.duration.seconds");
		lang::inject(text, "{n}", value);
		return text;
	}

	std::string weave_markup(std::string_view text, std::span<const description_value> values)
	{
		std::string markup;
		std::size_t cursor = 0;
		while (cursor < text.size())
		{
			const std::size_t open = text.find('{', cursor);
			const std::size_t close = open == std::string_view::npos ? open : text.find('}', open + 1);
			if (close == std::string_view::npos)
			{
				markup += rich_text::escape(text.substr(cursor)); // an unterminated brace is just prose
				break;
			}
			markup += rich_text::escape(text.substr(cursor, open - cursor));
			const std::string_view name = text.substr(open + 1, close - open - 1);
			const auto found = std::find_if(values.begin(), values.end(),
			                                [name](const description_value& value) { return value.first == name; });
			if (found != values.end())
			{
				markup += value_open;
				markup += rich_text::escape(found->second);
				markup += value_close;
			}
			else
			{
				// an unheld value stays VERBATIM (4.29); a debug build also reports it once per name
				markup += rich_text::escape(text.substr(open, close - open + 1));
#ifdef DEF_CLAUDE_TESTING
				report_unbound_token(name);
#endif
			}
			cursor = close + 1;
		}
		return markup;
	}

} // namespace hb::client::spell_text
