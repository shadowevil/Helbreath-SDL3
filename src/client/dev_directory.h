#pragma once

#include <filesystem>
#include <string_view>
#include <system_error>

namespace hb::client
{

	// The client's dev directory, <asset root>/dev: loose authoring files (light_emitters.json, the *.local.json the
	// editors write). It is never inside an archive and a deploy leaves it alone.
	inline constexpr std::string_view dev_directory = "dev";

	// Makes the folder a dev file lives in, so the first save creates it; failure surfaces when the write itself fails.
	inline void ensure_parent_directory(const std::filesystem::path& file)
	{
		std::error_code ignored;
		std::filesystem::create_directories(file.parent_path(), ignored);
	}

} // namespace hb::client
