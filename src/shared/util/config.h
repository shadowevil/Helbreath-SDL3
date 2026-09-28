#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>

namespace hb::shared::config
{

	// Loads <app>.json from the working directory. Missing file -> the defaults are
	// written to disk (self-provisioning) and returned. Parse errors return the defaults
	// after logging (the broken file is left untouched for the user to inspect).
	// JSON // comments are allowed.
	[[nodiscard]] nlohmann::json load_or_create(const std::filesystem::path& config_file,
	                                            const nlohmann::json& defaults);

} // namespace hb::shared::config
