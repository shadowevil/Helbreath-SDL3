#include "critical_static.h"

#include "asset_archives.h"
#include "client_config.h"
#include "light_controller.h"
#include "light_source.h" // the ground pool taper, foreshortening and lifted-pool rule
#include "tuning_json.h"

#include "shared/game/tile_geometry.h" // tile_pixels - the unit every length here is authored in
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>

namespace hb::client
{
	namespace units = hb::shared::units;

	void critical_static::load(const asset_archives& archives)
	{
		// the ranges of the keys critical_static_tuning documents; the two static blocks take tuning_json.cpp's
		constexpr std::string_view source = "critical static";
		constexpr std::string_view record = "critical_static";
		constexpr double max_travel_ms = 1000.0;
		constexpr double max_hold_ms = 2000.0;
		constexpr double min_fade_ms = 10.0; // a strike never just blinks out: the fade is always seen
		constexpr double max_fade_ms = 1000.0;
		constexpr double min_fade_curve = 0.25;
		constexpr double max_fade_curve = 8.0;
		constexpr double min_front_width_tiles = 0.05; // a hard front still needs a couple of pixels of edge
		constexpr double max_spread_tiles = 2.0;
		constexpr double max_impact_bias = 8.0;
		constexpr double max_run_tiles = 4.0; // taper, drift and the fronts' edges: past this they outrun any line
		constexpr double max_density = 32.0;  // per tile; the blocks' "arcs" caps bound the cost in any case
		constexpr double max_light_strength = 4.0; // spent as whole additive passes, so this bounds the draw cost
		constexpr double min_light_radius = 4.0;
		constexpr double max_light_radius = 480.0;

		m_tuning = critical_static_tuning{};
		const std::vector<std::uint8_t> bytes = archives.read_data(data_entry);
		if (bytes.empty())
		{
			log::warning("critical static: no {} in the archive set - drawing with the defaults", data_entry);
		}
		else
		{
			try
			{
				// ignore_comments: the tuning file explains its keys inline, like teleport_smoke.json
				const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
				if (!document.is_object())
				{
					log::warning("critical static: {} is not an object - drawing with the defaults", data_entry);
				}
				else
				{
					if (const auto enabled = document.find("enabled");
					    enabled != document.end() && enabled->is_boolean())
					{
						m_tuning.enabled = enabled->get<bool>();
					}
					const tuning_origin top{source, record, "file"};
					read_milliseconds(document, "travel_ms", 0.0, max_travel_ms, m_tuning.travel_seconds, top);
					read_milliseconds(document, "hold_ms", 0.0, max_hold_ms, m_tuning.hold_seconds, top);
					read_milliseconds(document, "fade_ms", min_fade_ms, max_fade_ms, m_tuning.fade_seconds, top);
					read_ranged(document, "front_width", min_front_width_tiles, max_run_tiles, m_tuning.front_width_tiles,
					            top);
					read_ranged(document, "fade_width", min_front_width_tiles, max_run_tiles, m_tuning.fade_width_tiles,
					            top);
					read_ranged(document, "fade_curve", min_fade_curve, max_fade_curve, m_tuning.fade_curve, top);
					if (const auto path = document.find("path"); path != document.end() && path->is_object())
					{
						const tuning_origin origin{source, record, "path"};
						read_ranged(*path, "clear", 0.0, max_spread_tiles, m_tuning.clear_tiles, origin);
						read_ranged(*path, "spread", 0.0, max_spread_tiles, m_tuning.arc_spread_tiles, origin);
						read_ranged(*path, "speck_spread", 0.0, max_spread_tiles, m_tuning.speck_spread_tiles,
						            origin);
						read_ranged(*path, "impact_bias", 0.0, max_impact_bias, m_tuning.impact_bias, origin);
						read_ranged(*path, "taper", 0.0, max_run_tiles, m_tuning.taper_tiles, origin);
						read_ranged(*path, "drift", 0.0, max_run_tiles, m_tuning.drift_tiles, origin);
						read_ranged(*path, "spark_density", 0.0, max_density, m_tuning.spark_density, origin);
						read_ranged(*path, "speck_density", 0.0, max_density, m_tuning.speck_density, origin);
					}
					if (const auto arcs = document.find("static"); arcs != document.end())
					{
						// false only says the block draws nothing (intensity 0), which is a legitimate "arcs off"
						static_cast<void>(read_static_spec(*arcs, tuning_origin{source, record, "static"},
						                                   m_tuning.arcs));
					}
					if (const auto specks = document.find("specks"); specks != document.end())
					{
						static_cast<void>(read_static_spec(*specks, tuning_origin{source, record, "specks"},
						                                   m_tuning.specks));
					}
					if (const auto light = document.find("light"); light != document.end() && light->is_object())
					{
						const tuning_origin origin{source, record, "light"};
						if (const auto lit = light->find("enabled"); lit != light->end() && lit->is_boolean())
						{
							m_tuning.light_enabled = lit->get<bool>();
						}
						read_rgb(*light, "color", m_tuning.light_color, origin);
						read_ranged(*light, "strength", 0.0, max_light_strength, m_tuning.light_strength, origin);
						read_ranged(*light, "half_width", min_light_radius, max_light_radius,
						            m_tuning.light_half_width, origin);
						read_ranged(*light, "flicker", 0.0, 1.0, m_tuning.light_flicker, origin);
					}
				}
			}
			catch (const std::exception& error)
			{
				log::warning("critical static: {} parse failed ({}) - drawing with the defaults", data_entry,
				             error.what());
			}
		}
		log::info("critical static: tuning ({}; go {:.0f} flash {:.0f} fade {:.0f} ms, sparks {:.1f}/tile up to {} specks "
		          "{:.1f}/tile up to {}, at {}/{} x{}/{} strikes, spread {:.2f}/{:.2f} drift {:.2f}, light {} {:.2f} w{:.0f})",
		          m_tuning.enabled ? "on" : "off", m_tuning.travel_seconds * units::milliseconds_per_second,
		          m_tuning.hold_seconds * units::milliseconds_per_second,
		          m_tuning.fade_seconds * units::milliseconds_per_second, m_tuning.spark_density, m_tuning.arcs.arcs,
		          m_tuning.speck_density, m_tuning.specks.arcs, m_tuning.arcs.intensity, m_tuning.specks.intensity,
		          m_tuning.arcs.strikes, m_tuning.specks.strikes, m_tuning.arc_spread_tiles, m_tuning.speck_spread_tiles,
		          m_tuning.drift_tiles, m_tuning.light_enabled ? "on" : "off", m_tuning.light_strength,
		          m_tuning.light_half_width);
	}

	void critical_static::start(std::uint32_t attacker_id, std::uint32_t target_id, const body& attacker,
	                            const body& target, double delay_seconds)
	{
		if (!m_tuning.enabled)
		{
			return;
		}
		if (m_strikes.size() >= max_strikes)
		{
			m_strikes.erase(m_strikes.begin());
		}
		strike fresh;
		fresh.attacker_id = attacker_id;
		fresh.target_id = target_id;
		fresh.attacker = attacker;
		fresh.target = target;
		fresh.delay_seconds = std::max(0.0, delay_seconds);
		// every strike its own pattern, so two swings in a row never crackle alike
		fresh.seed = (m_next_seed * seed_mix) ^ attacker_id;
		++m_next_seed;
		m_strikes.push_back(fresh);
	}

	void critical_static::start_riding(std::uint32_t attacker_id, std::uint32_t target_id, const body& attacker,
	                                   const body& target, const world_point& from_point, const world_point& to_point,
	                                   double delay_seconds, double flight_seconds)
	{
		start(attacker_id, target_id, attacker, target, delay_seconds);
		if (!m_tuning.enabled || m_strikes.empty())
		{
			return;
		}
		strike& fresh = m_strikes.back();
		fresh.rides_arrow = true;
		fresh.travel_override_seconds = std::max(0.0, flight_seconds);
		fresh.line_from = from_point;
		fresh.line_to = to_point;
	}

	void critical_static::advance(double seconds)
	{
		for (strike& subject : m_strikes)
		{
			if (subject.delay_seconds > 0.0)
			{
				// the part of the step past the impact already counts toward its life
				const double landed_after = seconds - subject.delay_seconds;
				subject.delay_seconds = std::max(0.0, -landed_after);
				subject.age_seconds += std::max(0.0, landed_after);
				continue;
			}
			subject.age_seconds += seconds;
		}
		std::erase_if(m_strikes, [this](const strike& subject)
		              { return subject.age_seconds >= lifetime_seconds(subject); });
	}

	double critical_static::travel_progress(const strike& subject) const
	{
		const double travel = travel_seconds_of(subject);
		if (travel <= 0.0)
		{
			return 1.0; // no GO: the field is whole from the impact
		}
		return std::clamp(subject.age_seconds / travel, 0.0, 1.0);
	}

	double critical_static::fade_progress(const strike& subject) const
	{
		const double faded = subject.age_seconds - travel_seconds_of(subject) - m_tuning.hold_seconds;
		return std::clamp(faded / m_tuning.fade_seconds, 0.0, 1.0);
	}

	bool critical_static::field_line_of(const strike& subject, field_line& out) const
	{
		constexpr double tile = static_cast<double>(hb::shared::game::tile_pixels);
		// body point to body point, clear of the attacker's own body; a ride-along strike runs the arrow's own line
		out.from_point = subject.rides_arrow ? subject.line_from : body_point(subject.attacker);
		out.to_point = subject.rides_arrow ? subject.line_to : body_point(subject.target);
		const double line_tiles =
			std::hypot(out.to_point.x - out.from_point.x, out.to_point.y - out.from_point.y) / tile;
		if (line_tiles <= 0.0)
		{
			return false; // stacked on the target: no line to burn along
		}
		out.start = subject.rides_arrow ? 0.0 : std::min(m_tuning.clear_tiles / line_tiles, 1.0);
		out.field_tiles = line_tiles * (1.0 - out.start);
		return out.field_tiles > 0.0;
	}

	critical_static::field_fronts critical_static::fronts_of(const strike& subject, double field_tiles) const
	{
		field_fronts fronts;
		// GO: a front lights the field from the start and its whole edge is on the target as the travel ends
		fronts.grow_width = m_tuning.front_width_tiles / field_tiles;
		fronts.grow_front = (1.0 + fronts.grow_width) * travel_progress(subject);
		// FADE: a front puts it out from the start, its edge a fixed band in tiles so it is seen to travel, and the
		// last sparks to go are on the target
		fronts.sweep_width = m_tuning.fade_width_tiles / field_tiles;
		fronts.sweep_front = -fronts.sweep_width + (1.0 + fronts.sweep_width) * fade_progress(subject);
		return fronts;
	}

	int critical_static::arcs_for(double density, double field_tiles, int cap)
	{
		return std::clamp(static_cast<int>(std::ceil(density * field_tiles)), 0, cap);
	}

	world_point critical_static::foot_at(const strike& subject, double along)
	{
		return world_point{std::lerp(subject.attacker.foot.x, subject.target.foot.x, along),
		                   std::lerp(subject.attacker.foot.y, subject.target.foot.y, along)};
	}

	world_point critical_static::body_point(const body& subject) const
	{
		return world_point{subject.foot.x, subject.foot.y - subject.height * m_tuning.arcs.root_center};
	}

	void critical_static::gather_lights(light_controller& lights)
	{
		if (!m_tuning.enabled || !m_tuning.light_enabled || m_tuning.light_strength <= 0.0)
		{
			return;
		}
		constexpr double tile = static_cast<double>(hb::shared::game::tile_pixels);
		for (const strike& subject : m_strikes)
		{
			if (subject.delay_seconds > 0.0)
			{
				continue;
			}
			// brightness from the fade alone: GO shows as the lit stretch growing toward the target
			const double strength =
				m_tuning.light_strength * (1.0 - std::pow(fade_progress(subject), m_tuning.fade_curve));
			field_line line;
			if (strength <= 0.0 || !field_line_of(subject, line))
			{
				continue;
			}
			// THE LIT STRETCH (HB-0397): from the fading front to the travelling one, clamped to the field
			const field_fronts fronts = fronts_of(subject, line.field_tiles);
			const double lit_from =
				std::clamp(fronts.sweep_front + fronts.sweep_width * front_centre_share, 0.0, 1.0);
			const double lit_to =
				std::clamp(fronts.grow_front - fronts.grow_width * front_centre_share, lit_from, 1.0);
			const double along_from = line.start + (1.0 - line.start) * lit_from;
			const double along_to = line.start + (1.0 - line.start) * lit_to;
			const world_point ground_from = foot_at(subject, along_from);
			const world_point ground_to = foot_at(subject, along_to);
			// the line's height over its ground at the stretch's middle grows the row like any lifted pool
			const double along_mid = std::midpoint(along_from, along_to);
			const double air_mid_y = std::lerp(line.from_point.y, line.to_point.y, along_mid);
			const double lift = std::max(0.0, foot_at(subject, along_mid).y - air_mid_y);
			const double half_width = m_tuning.light_half_width + lifted_pool_reach(lift);
			const double half_depth = half_width * light_ground_iso_ratio;
			const double brightness = strength * lifted_pool_share(lift) / lifted_pool_underlay_share;
			// A ROW OF SOFT POOLS, each no further than half its own radius along the row from the next, so the
			// strip is even and its ends are round; their light shares the stretch plus one pool's own length.
			const double run_x = ground_to.x - ground_from.x;
			const double run_y = ground_to.y - ground_from.y;
			const double run = std::hypot(run_x, run_y);
			double radius_along = half_width;
			if (run > 0.0)
			{
				const double across_x = run_x / run / half_width;
				const double across_y = run_y / run / half_depth;
				radius_along = 1.0 / std::sqrt(across_x * across_x + across_y * across_y);
			}
			const double pool_length = radius_along * ground_pool_axis_length_radii;
			const int gaps = std::clamp(static_cast<int>(std::ceil(run / pool_length)), 0, max_light_pools - 1);
			const int count = gaps + 1;
			const double each = brightness * (run + pool_length) / (count * pool_length);
			// BRIGHTNESS ONLY, stepped with the arcs' own dwell so the strip crackles with them as one
			const double dwell = std::max(m_tuning.arcs.flicker_seconds, min_light_dwell_seconds);
			std::mt19937 dip(subject.seed ^ static_cast<std::uint32_t>(std::floor(subject.age_seconds / dwell)));
			const auto flicker_scale = static_cast<float>(
				1.0 - m_tuning.light_flicker * std::uniform_real_distribution<double>(0.0, 1.0)(dip));
			for (int pool = 0; pool < count; ++pool)
			{
				const double t = gaps > 0 ? static_cast<double>(pool) / gaps : 0.0;
				const world_point ground{std::lerp(ground_from.x, ground_to.x, t),
				                         std::lerp(ground_from.y, ground_to.y, t)};
				// soft, unshadowed and untouched by an overcast, like a treated body's light (gather_status_lights)
				light_emitter emitter;
				emitter.world_x = ground.x;
				emitter.world_y = ground.y;
				emitter.depth_tile_x = static_cast<int>(std::floor(ground.x / tile));
				emitter.depth_tile_y = static_cast<int>(std::floor(ground.y / tile));
				emitter.shape = light_shape::radial;
				emitter.radius = half_width;
				emitter.radius_y = half_depth;
				emitter.tint = m_tuning.light_color;
				emitter.intensity = static_cast<float>(each);
				emitter.flicker_scale = flicker_scale;
				emitter.produces_shadows = false;
				emitter.occludable = true;
				emitter.weather_dimmed = false;
				emitter.hard_edged = false;
				lights.push(emitter);
				++m_lights_declared;
			}
		}
	}

	void critical_static::draw(renderer& target, const camera& view, strike& subject,
	                           const static_depth* depth)
	{
		if (!m_tuning.enabled || subject.delay_seconds > 0.0)
		{
			return;
		}
		constexpr double tile = static_cast<double>(hb::shared::game::tile_pixels);
		// the field closes on the target where its lightning-hit static would sit
		field_line line;
		if (!field_line_of(subject, line))
		{
			return;
		}
		const double start = line.start;
		const double field_tiles = line.field_tiles;
		const world_point& to = line.to_point;
		const world_point from{std::lerp(line.from_point.x, to.x, start), std::lerp(line.from_point.y, to.y, start)};
		// the stamp rows at the field's ends: rows run linearly with the ground y, so the feet's rows interpolate
		static_depth trimmed{};
		if (depth != nullptr)
		{
			trimmed.row_from = std::lerp(depth->row_from, depth->row_to, static_cast<float>(start));
			trimmed.row_to = depth->row_to;
			trimmed.softness = depth->softness;
		}
		const static_depth* tested = depth != nullptr ? &trimmed : nullptr;
		static_roots field = static_roots::along(from, to, tile, tested);
		field.impact_bias = m_tuning.impact_bias;
		field.taper = std::min(m_tuning.taper_tiles / field_tiles, 1.0);
		// a conveyor heading in across the whole life: fed from a drift's length behind the start, every spark
		// slides on toward the target and the ones it carries past the target are absorbed
		const double lead = m_tuning.drift_tiles / field_tiles;
		const double life = std::clamp(subject.age_seconds / lifetime_seconds(subject), 0.0, 1.0);
		field.lead = lead;
		field.pull = lead * life;
		// GO lights the field from the start; FADE puts it out from the start, the target last
		const field_fronts fronts = fronts_of(subject, field_tiles);
		field.growing = true;
		field.grow_width = fronts.grow_width;
		field.grow_front = fronts.grow_front;
		field.sweeping = true;
		field.sweep_width = fronts.sweep_width;
		field.sweep_front = fronts.sweep_front;
		// as dense on a long strike as on a short one: a per-tile count, seeded over the lead too so the share the
		// conveyor holds off the field is made up
		const double seeded_share = 1.0 + lead;
		static_spec sparks = m_tuning.arcs;
		sparks.arcs = static_cast<int>(
			std::ceil(arcs_for(m_tuning.spark_density, field_tiles, m_tuning.arcs.arcs) * seeded_share));
		field.spread = m_tuning.arc_spread_tiles * tile;
		m_arcs_drawn += m_arcs.draw(target, view, sparks, field, subject.seed, subject.age_seconds, full_strength,
		                            &subject.sparks_words);
		static_spec specks = m_tuning.specks;
		specks.arcs = static_cast<int>(
			std::ceil(arcs_for(m_tuning.speck_density, field_tiles, m_tuning.specks.arcs) * seeded_share));
		field.spread = m_tuning.speck_spread_tiles * tile;
		m_specks_drawn += m_arcs.draw(target, view, specks, field, subject.seed ^ speck_salt, subject.age_seconds,
		                              full_strength, &subject.specks_words);
	}

} // namespace hb::client
