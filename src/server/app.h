#pragma once

#include <string_view>
#include <vector>

namespace hb::server
{

	inline constexpr std::string_view world_config_file_name = "worldserver.json";

	// Game server entry: config, databases, then the world tick loop. `arguments` is argv, the exe first.
	int run(const std::vector<std::string_view>& arguments);

} // namespace hb::server
