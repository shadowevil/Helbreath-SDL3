#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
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

} // namespace hb::client::lang
