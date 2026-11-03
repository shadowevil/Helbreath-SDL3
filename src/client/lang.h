#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::client::lang
{

	constexpr std::string_view default_locale = "enUS";

	// Transparent hashing lets get() look up a string_view without allocating - it runs many times per frame.
	struct string_hash
	{
		using is_transparent = void;

		[[nodiscard]] std::size_t operator()(std::string_view text) const noexcept
		{
			return std::hash<std::string_view>{}(text);
		}
	};

	using string_table = std::unordered_map<std::string, std::string, string_hash, std::equal_to<>>;

	// Loads lang.json (the .hba data entry): string ids, each with per-locale variants (enUS is the only
	// locale). All user-facing text comes from here. Empty bytes are a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// Returns the enUS string for the id; unknown ids return the id itself and
	// warn once, so missing entries are visible but never fatal.
	[[nodiscard]] std::string_view get(std::string_view id);

	// The same lookup as an owned string, for text that is built up or stored.
	[[nodiscard]] std::string localized(std::string_view id);

	// Replaces every occurrence of the placeholder `key` ("{n}") in `text` with `value`.
	void inject(std::string& text, std::string_view key, std::string_view value);

	// HB-0618: the one way to fill a template with arguments. "{}" takes the next argument, "{N}" argument N, and
	// "{{" / "}}" are literal braces; both styles live in lang.json. Arguments go in verbatim (never re-scanned), and
	// a placeholder with no argument stays as written so a missing one is visible.
	[[nodiscard]] std::string fill(std::string_view pattern, std::span<const std::string_view> arguments);
	// fill() on the lang.json text for `id`
	[[nodiscard]] std::string format(std::string_view id, std::initializer_list<std::string_view> arguments);
	// "a / b" from the one shared template (durability, experience, the vitals): the kit's fraction form
	[[nodiscard]] std::string fraction(std::int64_t numerator, std::int64_t denominator);

	// A fraction drawn every frame: rebuilt only when either number changes.
	class fraction_text
	{
	public:
		[[nodiscard]] const std::string& get(std::int64_t numerator, std::int64_t denominator)
		{
			if (!m_built || numerator != m_numerator || denominator != m_denominator)
			{
				m_built = true;
				m_numerator = numerator;
				m_denominator = denominator;
				m_text = fraction(numerator, denominator);
			}
			return m_text;
		}

	private:
		bool m_built = false;
		std::int64_t m_numerator = 0;
		std::int64_t m_denominator = 0;
		std::string m_text;
	};

} // namespace hb::client::lang
