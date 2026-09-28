#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>

namespace hb::client::lang
{

	// Loads stage/client/data/lang.json: one universal map of string ids, each entry holding
	// per-locale variants ("enUS" is the default and current only locale). All
	// user-facing text comes from here (.claude/design/decisions.md hard rule).
	[[nodiscard]] bool load(const std::filesystem::path& lang_file);

	// Same, from already-read bytes (the .hba data entry). Empty bytes are treated as a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// Returns the enUS string for the id; unknown ids return the id itself and
	// warn once, so missing entries are visible but never fatal.
	[[nodiscard]] std::string_view get(std::string_view id);

} // namespace hb::client::lang
