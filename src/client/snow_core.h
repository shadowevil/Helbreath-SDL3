#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

// the grass bake's hash and map seed (grass_bake.cpp), declared here so this header needs nothing of grass_bake.h, which
// includes it: the snow fields are as stable as the blades
namespace hb::client::grass_bake
{
	[[nodiscard]] double hash(std::int64_t x, std::int64_t y, std::int64_t salt);
	[[nodiscard]] std::int64_t map_seed_of(std::string_view map_name);
}

// The snow maths with no renderer and no map (HB-0905), shared by the grass bake (blades buried under the snow) and the
// snow field (the ground snow): a port of the snow painter's snow_core.js (src/tools/snow_painter), number for number.
// Header only, so every project that bakes grass gets it with grass_bake.cpp. Depth runs 0 (bare) .. 1 (the deepest
// drift the look allows); the look's depth_px turns it into world px.
namespace hb::client::snow_core
{
	// snow_core.js constants (keep in step; the names are its own)
	inline constexpr double drift_gain = 1.2;         // drift_strength 1: the factor runs 1 - 1.2 .. 1 + 1.2 (clamped at 0)
	inline constexpr double drift_fine_share = 0.2;   // the second octave's share (low: broad undulation, not lumps)
	inline constexpr double drift_fine_scale = 2.3;   // the second octave's frequency against the first
	inline constexpr double drift_fine_offset_x = 17.1;
	inline constexpr double drift_fine_offset_y = 5.3;
	inline constexpr std::int64_t drift_fine_salt = 31;
	inline constexpr std::int64_t drift_salt = 9013;  // keeps the drift field apart from the grass patchiness
	inline constexpr double bald_hold = 0.7;          // bald ground holds 70 % of the snow the grass round it holds
	inline constexpr double mound_gain = 0.06;        // a clump's crown lifts the snow 6 %: never a dome
	inline constexpr double crown_relief = 0.3;       // the crown's tufts feel 30 % less depth (the last to go under)
	inline constexpr double cut_light = 0.5;          // light snow: half the blades, at half height
	inline constexpr double deep_ease_from = 0.5;     // the cut eases to none from half the light / deep threshold
	inline constexpr std::int64_t cut_salt = 7717;    // which blades a half cut keeps (stable per root)
	inline constexpr double visible_px = 1.0;         // snow shows from about 1 px of depth
	inline constexpr double covered_share = 2.0;      // the blades are all under by 2 x cover_px of depth
	inline constexpr double share_floor = 1e-6;       // keeps the cut's ease from dividing by zero
	inline constexpr double smooth_a = 3.0;           // the smoothstep u * u * (3 - 2u)
	inline constexpr double smooth_b = 2.0;

	// What a chunk bake buries its blades under (snow_core.js job.opts.snow). level 0 buries nothing.
	struct burial
	{
		double level = 0.0;          // the map's snow depth, 0..1, in snow_field::burial_bake_step steps
		double depth_px = 0.0;       // look: px at depth 1
		double drift_strength = 0.0;
		double drift_scale = 1.0;
		double threshold = 0.0;      // look: light vs deep (depth)
		double cover_px = 0.0;       // look: full cover from (px of depth)
		std::int64_t seed = 0;       // map_seed of the map
		[[nodiscard]] bool operator==(const burial&) const = default;
	};

	[[nodiscard]] inline double clamp01(double value)
	{
		return value < 0.0 ? 0.0 : value > 1.0 ? 1.0 : value;
	}

	// the smoothstep of value clamped to 0..1
	[[nodiscard]] inline double ease(double value)
	{
		const double u = clamp01(value);
		return u * u * (smooth_a - smooth_b * u);
	}

	// smoothstepped value noise over the grass bake's hash, never wrapped (snow_core.js valueNoise)
	[[nodiscard]] inline double value_noise(double x, double y, std::int64_t seed)
	{
		const double fx_floor = std::floor(x);
		const double fy_floor = std::floor(y);
		const auto ix = static_cast<std::int64_t>(fx_floor);
		const auto iy = static_cast<std::int64_t>(fy_floor);
		const double fx = x - fx_floor;
		const double fy = y - fy_floor;
		const double sx = fx * fx * (smooth_a - smooth_b * fx);
		const double sy = fy * fy * (smooth_a - smooth_b * fy);
		const double a = grass_bake::hash(ix, iy, seed);
		const double b = grass_bake::hash(ix + 1, iy, seed);
		const double c = grass_bake::hash(ix, iy + 1, seed);
		const double d = grass_bake::hash(ix + 1, iy + 1, seed);
		const double top = a + (b - a) * sx;
		const double bottom = c + (d - c) * sx;
		return top + (bottom - top) * sy;
	}

	// 0..1, mean ~0.5: two octaves over world px
	[[nodiscard]] inline double drift(double world_x, double world_y, double scale, std::int64_t seed)
	{
		const double u = world_x / scale;
		const double v = world_y / scale;
		return (1.0 - drift_fine_share) * value_noise(u, v, seed)
		       + drift_fine_share * value_noise(u * drift_fine_scale + drift_fine_offset_x,
		                                        v * drift_fine_scale + drift_fine_offset_y, seed + drift_fine_salt);
	}

	[[nodiscard]] inline double drift_factor(double noise, double strength)
	{
		return std::max(0.0, 1.0 + strength * (2.0 * noise - 1.0) * drift_gain);
	}

	// the grass map seed plus drift_salt (snow_core.js mapSeed)
	[[nodiscard]] inline std::int64_t map_seed(std::string_view map_name)
	{
		return grass_bake::map_seed_of(map_name) + drift_salt;
	}

	// clumps and bald ground under snow, from the grass bake's grow (0 bald .. 1 grass) and dome (0 .. 1 crown)
	[[nodiscard]] inline double hold_of(double grow)
	{
		return bald_hold + (1.0 - bald_hold) * clamp01(grow);
	}

	[[nodiscard]] inline double mound_of(double dome)
	{
		return 1.0 + mound_gain * clamp01(dome);
	}

	[[nodiscard]] inline double crown_of(double dome)
	{
		return 1.0 - crown_relief * clamp01(dome);
	}

	// snow depth in px at a grass root, before the clump and bald terms
	[[nodiscard]] inline double root_px(double world_x, double world_y, const burial& snow)
	{
		return snow.level * drift_factor(drift(world_x, world_y, snow.drift_scale, snow.seed), snow.drift_strength)
		       * snow.depth_px;
	}

	// the share of a blade kept (its height, and the chance it stays): px the local snow, deep_px the same with the
	// crown's relief
	[[nodiscard]] inline double blade_share(double px, double deep_px, const burial& snow)
	{
		if (px <= 0.0)
		{
			return 1.0;
		}
		const double covered = std::max(visible_px * 2.0, snow.cover_px * covered_share);
		const double light = (1.0 + (cut_light - 1.0) * ease(px / visible_px))
		                     * (1.0 - ease((deep_px - visible_px) / (covered - visible_px)));
		const double u = deep_px / snow.depth_px;
		const double from = snow.threshold * deep_ease_from;
		return light * (1.0 - ease((u - from) / std::max(share_floor, snow.threshold - from)));
	}
}
