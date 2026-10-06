#include "tuning_json.h"

#include "angles.h"          // degrees_per_radian - branch_angle is authored in degrees
#include "bolt_geometry.h"   // bolt_max_splits
#include "status_overlays.h" // the [r, g, b] channel indices and ceiling the data files share

#include "shared/util/units.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace hb::client
{
	namespace units = hb::shared::units;

	void read_milliseconds(const nlohmann::json& block, std::string_view key, double low_ms, double high_ms,
	                       double& seconds, const tuning_origin& origin)
	{
		double milliseconds = seconds * units::milliseconds_per_second;
		read_ranged(block, key, low_ms, high_ms, milliseconds, origin);
		seconds = milliseconds / units::milliseconds_per_second;
	}

	void read_rgb(const nlohmann::json& block, std::string_view key, color& out, const tuning_origin& origin)
	{
		const auto found = block.find(key);
		if (found == block.end())
		{
			return;
		}
		if (!found->is_array() || found->size() < aura_tint_channel_count)
		{
			log::warning("{}: '{}' {} '{}' is not [r,g,b] - kept", origin.source, origin.name, origin.group, key);
			return;
		}
		std::array<int, aura_tint_channel_count> channels{};
		for (std::size_t index = 0; index < aura_tint_channel_count; ++index)
		{
			if (!(*found)[index].is_number())
			{
				log::warning("{}: '{}' {} '{}' has a channel that is not a number - kept", origin.source, origin.name,
				             origin.group, key);
				return;
			}
			channels[index] = (*found)[index].get<int>();
			if (channels[index] < 0 || channels[index] > max_channel_value)
			{
				log::warning("{}: '{}' {} '{}' channel {} outside 0..{} - kept", origin.source, origin.name,
				             origin.group, key, channels[index], max_channel_value);
				return;
			}
		}
		out = color{static_cast<std::uint8_t>(channels[channel_r]), static_cast<std::uint8_t>(channels[channel_g]),
		            static_cast<std::uint8_t>(channels[channel_b]), static_cast<std::uint8_t>(max_channel_value)};
	}

	bool read_static_spec(const nlohmann::json& block, const tuning_origin& origin, static_spec& out)
	{
		// THE "static" BLOCK'S KEYS AND RANGES (static_spec says what each does). Lengths are fractions of the roots'
		// scale: a body's height under statuses.json, a tile under critical_static.json. Roughness matches the beam's.
		//   arcs 1..96 (a critical strike's: the cap its per-tile density fills to), splits 1..bolt_max_splits
		//   branches / twigs 0..6
		//   reach, wander, branch_reach 0.01..2 (wander 0..2), reach_spread 0..0.9
		//   roughness 0.3..0.9, branch_angle 0..150 degrees, branch_alpha 0..1
		//   root_center / root_width / root_height 0..2: the body ellipse; along a critical strike root_center alone
		//   is read, as the height on each body (a share of its height) the path runs between
		//   core_width / glow_width 0.5..24 px; core, glow, accent_core, accent_glow, hot [r,g,b] 0..255
		//   accent_share 0..1, hot_mix 0..1, intensity 0..255 (a fresh arc's peak; 0 = draws nothing)
		//   flicker_ms 20..2000, flicker_spread 0..0.9, duty 0.05..1, skip_chance 0..0.9
		//   strikes 0..8 (0 = crackles out of step for as long as it is drawn; N = every arc strikes N times together
		//   and burns steady, the Nth holding until the effect ends - a critical strike's snap)
		constexpr int max_static_arcs = 96; // a cost bound only: each is one web of at most a few dozen quads
		constexpr int max_static_forks = 6;
		constexpr double min_static_fraction = 0.01;
		constexpr double max_static_fraction = 2.0;
		constexpr double max_static_spread = 0.9;
		constexpr double min_static_roughness = 0.3;
		constexpr double max_static_roughness = 0.9;
		constexpr double max_static_branch_degrees = 150.0;
		constexpr double min_static_width = 0.5;
		constexpr double max_static_width = 24.0;
		constexpr double min_static_flicker_ms = 20.0;
		constexpr double max_static_flicker_ms = 2000.0;
		constexpr double min_static_duty = 0.05;
		constexpr int max_static_strikes = 8; // past a handful of re-strikes a snap is a crackle: use 0 for that

		if (!block.is_object())
		{
			log::warning("{}: '{}' authors a {} block that is not an object - ignored", origin.source, origin.name,
			             origin.group);
			return false;
		}
		static_spec spec = out;
		read_ranged(block, "arcs", 1, max_static_arcs, spec.arcs, origin);
		read_ranged(block, "reach", min_static_fraction, max_static_fraction, spec.reach, origin);
		read_ranged(block, "reach_spread", 0.0, max_static_spread, spec.reach_spread, origin);
		read_ranged(block, "splits", 1, bolt_max_splits, spec.splits, origin);
		read_ranged(block, "wander", 0.0, max_static_fraction, spec.wander, origin);
		read_ranged(block, "roughness", min_static_roughness, max_static_roughness, spec.roughness, origin);
		read_ranged(block, "branches", 0, max_static_forks, spec.branches, origin);
		read_ranged(block, "twigs", 0, max_static_forks, spec.twigs, origin);
		read_ranged(block, "branch_reach", min_static_fraction, max_static_fraction, spec.branch_reach, origin);
		// authored in degrees, stored as radians
		double branch_degrees = spec.branch_angle_radians * degrees_per_radian;
		read_ranged(block, "branch_angle", 0.0, max_static_branch_degrees, branch_degrees, origin);
		spec.branch_angle_radians = branch_degrees / degrees_per_radian;
		read_ranged(block, "branch_alpha", 0.0, 1.0, spec.branch_alpha, origin);
		read_ranged(block, "root_center", 0.0, max_static_fraction, spec.root_center, origin);
		read_ranged(block, "root_width", 0.0, max_static_fraction, spec.root_width, origin);
		read_ranged(block, "root_height", 0.0, max_static_fraction, spec.root_height, origin);
		read_ranged(block, "core_width", min_static_width, max_static_width, spec.core_width, origin);
		read_ranged(block, "glow_width", min_static_width, max_static_width, spec.glow_width, origin);
		read_rgb(block, "core", spec.primary.core, origin);
		read_rgb(block, "glow", spec.primary.glow, origin);
		read_rgb(block, "accent_core", spec.accent.core, origin);
		read_rgb(block, "accent_glow", spec.accent.glow, origin);
		read_ranged(block, "accent_share", 0.0, 1.0, spec.accent_share, origin);
		read_rgb(block, "hot", spec.hot, origin);
		read_ranged(block, "hot_mix", 0.0, 1.0, spec.hot_mix, origin);
		int intensity = spec.intensity;
		read_ranged(block, "intensity", 0, max_channel_value, intensity, origin);
		spec.intensity = static_cast<std::uint8_t>(intensity);
		double flicker_ms = spec.flicker_seconds * units::milliseconds_per_second;
		read_ranged(block, "flicker_ms", min_static_flicker_ms, max_static_flicker_ms, flicker_ms, origin);
		spec.flicker_seconds = flicker_ms / units::milliseconds_per_second;
		read_ranged(block, "flicker_spread", 0.0, max_static_spread, spec.flicker_spread, origin);
		read_ranged(block, "duty", min_static_duty, 1.0, spec.duty, origin);
		read_ranged(block, "skip_chance", 0.0, max_static_spread, spec.skip_chance, origin);
		read_ranged(block, "strikes", 0, max_static_strikes, spec.strikes, origin);
		out = spec;
		return spec.intensity > 0;
	}

} // namespace hb::client
