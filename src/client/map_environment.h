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

	// Per-map environment (data/map_environments.json): INDOOR maps pin to plain noon, DUNGEON maps (underground)
	// to the moonlit dark and get no ambient fish (HB-0721); every other map lives the full cycle.

	enum class map_light : std::uint8_t
	{
		cycle,  // the normal day-night cycle (the default for unlisted maps)
		indoor, // pinned to plain noon, whatever the world clock says
		dungeon, // underground: pinned to full night whatever the world clock says, and no ambient fish
	};

	// The data file's own spelling of a light mode (the bridge's get_state reports it).
	[[nodiscard]] constexpr std::string_view map_light_name(map_light light)
	{
		return light == map_light::indoor ? "indoor" : (light == map_light::dungeon ? "dungeon" : "cycle");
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

	// Whether a map's environment is a dungeon_maps one (a missing list names none).
	[[nodiscard]] constexpr bool is_dungeon(map_light light)
	{
		return light == map_light::dungeon;
	}

} // namespace hb::client::map_environment
