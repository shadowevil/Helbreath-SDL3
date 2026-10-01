#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>

namespace hb::shared::config
{

	// spaces per level for every JSON file we write (the servers' and the client's), so each stays hand-editable
	inline constexpr int json_indent_spaces = 2;

	// Loads <app>.json from the working directory (// comments allowed). A missing file writes and returns the
	// defaults; a parse error logs and returns them, leaving the broken file for inspection.
	[[nodiscard]] nlohmann::json load_or_create(const std::filesystem::path& config_file,
	                                            const nlohmann::json& defaults);

} // namespace hb::shared::config
