#pragma once

#include "shared/util/claude_testing.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstddef>

#ifdef DEF_CLAUDE_TESTING
#include "shared/util/config.h" // file_watch: the outside-change check

#include <filesystem>
#include <optional>
#include <string_view>
#endif

namespace hb::client
{
	// HB-0905: the ground snow's look, the snow painter's client look keys this phase reads (snow_data.py CLIENT_SPECS).
	// The compiled values are the painter's defaults; the trail and drift-bank keys belong to later phases.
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
		// the snow caps (phase 5) and the shared edge rule they draw their lips with
		double cap_edge = 0.08;        // cap soft edge (depth)
		double overhang = 0.6;         // cap overhang: snow rolled over roof and ledge edges
		double cap_thickness = 3.0;    // px the cap stands proud of a roof at full cover
		double edge_height = 1.0;      // snow edges: crest height
		double edge_wave = 0.5;        // snow edges: crest waviness
		double edge_shade = 0.5;       // snow edges: face shade below the lit crest
		double edge_contact = 0.5;     // snow edges: contact shadow where the snow meets the art
		[[nodiscard]] bool operator==(const snow_look&) const = default;
	};

	// The snow's faint blue (snow_layer.js setTint): the lit colour and the shade colour, leaning from neutral toward the
	// cool ones by the look's tint keys; at night the strength rises by snow_night_tint_gain. Ground snow and caps share it.
	inline constexpr std::array<double, 3> snow_white_rgb{246.0, 247.0, 248.0};
	inline constexpr std::array<double, 3> snow_cool_rgb{222.0, 234.0, 255.0};
	inline constexpr std::array<double, 3> snow_grey_rgb{176.0, 180.0, 186.0};
	inline constexpr std::array<double, 3> snow_blue_grey_rgb{150.0, 172.0, 218.0};
	inline constexpr double snow_night_tint_gain = 1.4;

	struct snow_tint
	{
		std::array<double, 3> snow{};
		std::array<double, 3> shadow{};
	};

	[[nodiscard]] inline snow_tint snow_tint_of(const snow_look& look, bool night)
	{
		const double k = std::min(1.0, look.tint_strength * (night ? snow_night_tint_gain : 1.0));
		snow_tint out{};
		for (std::size_t i = 0; i < out.snow.size(); ++i)
		{
			out.snow[i] = snow_white_rgb[i] + (snow_cool_rgb[i] - snow_white_rgb[i]) * look.tint_base * k;
			out.shadow[i] = snow_grey_rgb[i] + (snow_blue_grey_rgb[i] - snow_grey_rgb[i]) * look.tint_shadow * k;
		}
		return out;
	}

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
