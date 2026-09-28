#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>

namespace hb::client::map_environment
{

	// Per-map lighting environment (stage/client/data/map_environments.json). Authored data, never
	// code: which maps are INDOOR (exempt from the day-night cycle, pinned to plain noon - building
	// interiors never darken) and which are always NIGHT (pinned to the moonlit dark with glowing
	// lamps - underground places that never see the sky). Everything else lives the full cycle.

	enum class map_light : std::uint8_t
	{
		cycle,  // the normal day-night cycle (the default for unlisted maps)
		indoor, // pinned to plain noon, whatever the world clock says
		night,  // pinned to full night, whatever the world clock says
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
