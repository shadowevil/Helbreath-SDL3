#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hb::client::map_environment
{

	// Per-map lighting environment (data/map_environments.json): INDOOR maps pin to plain noon, NIGHT maps
	// (underground) to the moonlit dark; every other map lives the full cycle.

	enum class map_light : std::uint8_t
	{
		cycle,  // the normal day-night cycle (the default for unlisted maps)
		indoor, // pinned to plain noon, whatever the world clock says
		night,  // pinned to full night, whatever the world clock says
	};

	// The data file's own spelling of a light mode (the bridge's get_state reports it).
	[[nodiscard]] constexpr std::string_view map_light_name(map_light light)
	{
		return light == map_light::indoor ? "indoor" : (light == map_light::night ? "night" : "cycle");
	}

	// The process-wide store the loaders fill.
	struct environment_store
	{
		std::unordered_map<std::string, map_light> by_map;
	};

	// Parse map_environments.json into the process-wide store. Returns false when the file is missing or
	// unparseable - callers may treat that as non-fatal (every map then lives the full cycle).
	[[nodiscard]] bool load(const std::filesystem::path& environments_file);

	// Same, from already-read bytes (the .hba data entry). Empty bytes are treated as a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The named map's lighting environment.
	[[nodiscard]] map_light light_of(std::string_view map_name);

	[[nodiscard]] std::size_t listed_count();

} // namespace hb::client::map_environment
