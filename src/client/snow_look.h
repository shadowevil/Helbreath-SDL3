#pragma once

#include "shared/util/claude_testing.h"

#include <nlohmann/json.hpp>

#ifdef DEF_CLAUDE_TESTING
#include "shared/util/config.h" // file_watch: the outside-change check

#include <filesystem>
#include <optional>
#include <string_view>
#endif

namespace hb::client
{
	// HB-0905: the ground snow's look, the snow painter's client look keys this phase reads (snow_data.py CLIENT_SPECS).
	// The compiled values are the painter's defaults; the trail, cap, drift-bank and edge keys belong to later phases.
	struct snow_look
	{
		double depth_px = 20.0;        // snow depth at 1.0 (px): buries blades
		double drift_strength = 0.25;  // broad, low undulation
		double drift_scale = 420.0;    // px
		double step_reach = 2.0;       // step-down reach past grass (tiles)
		double step_count = 3.0;       // step-down steps past grass
		double edge_light = 0.6;       // the thick edge step (share of the grass depth)
		double blanket = 0.12;         // thin blanket on every other ground tile (depth at the month's peak)
		double blanket_opacity = 0.75; // thin blanket opacity off grass
		double step_feather = 6.0;     // step-down edge feather (px at 1x)
		double frost = 0.25;           // light-snow frost on blades that poke through (snow share of each grass px)
		double tint_strength = 0.35;   // blue hue strength (deepens at night)
		double tint_base = 0.5;        // blue hue in lit snow
		double tint_shadow = 0.8;      // blue hue in shade
		double cover_px = 2.5;         // full cover from (px of depth)
		double grain = 0.35;           // fine noise, thin-snow breakup
		double shade = 0.6;            // shading from the depth slopes
		double glint = 0.6;            // glint strength
		double glint_density = 0.5;
		double bloom = 0.5;            // glint bloom
		double threshold = 0.35;       // light vs deep (depth)
		[[nodiscard]] bool operator==(const snow_look&) const = default;
	};

#ifdef DEF_CLAUDE_TESTING
	// A look file's "client" block over the compiled values: each known key clamped to the painter's range, a missing one
	// kept, an unknown one ignored (the later phases' keys). Debug only: the Release look is the compiled one.
	[[nodiscard]] snow_look parse_snow_look(const nlohmann::json& client_block);

	inline constexpr std::string_view snow_look_local_file = "snow_look.local.json";

	// HB-0905: the Debug build reads the snow painter's look file, dev/snow_look.local.json (the grass look file's format,
	// grass_look_menu.md sect. 2-3): the active preset's client block, or the compiled look with no preset, as the painter
	// does. Read only: the client never writes it.
	class snow_look_file
	{
	public:
		// Binds the file and reads it.
		void load(const std::filesystem::path& file);
		[[nodiscard]] bool is_loaded() const { return m_watch.has_value(); }
		// True when an outside change landed a different look (asked about once a second).
		[[nodiscard]] bool poll();
		[[nodiscard]] const snow_look& look() const { return m_look; }

	private:
		static constexpr std::int64_t file_format = 1;
		// the file's look, or nullopt when it does not parse (logged; the last good look stays)
		[[nodiscard]] std::optional<snow_look> read_disk() const;

		std::filesystem::path m_file;
		std::optional<hb::shared::config::file_watch> m_watch;
		snow_look m_look{};
	};
#endif
}
