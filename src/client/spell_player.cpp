#include "spell_player.h"

#include "asset_archives.h"
#include "camera.h"
#include "renderer.h"

#include "shared/game/tile_registry.h" // tile_pixels
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace hb::client
{
namespace
{

using hb::shared::game::tile_pixels;

// data/spells.json - the client-side spell construction manifest (interim: a loose file under data/, read
// through the archive VFS's loose fallback so it can be iterated without a re-pack).
constexpr std::string_view manifest_path = "data/spells.json";

constexpr double min_flight_seconds = 0.05; // a same-tile cast still shows a brief travel

// An OPTIONAL per-block blend override: "add" | "alpha" | "none". Absent/unknown -> nullopt (the effect's
// own default blend is used). Mirrors the effects.json blend vocabulary ("blend" == alpha).
std::optional<effect_player::blend_mode> parse_blend(const nlohmann::json& block)
{
	if (!block.contains("blend"))
	{
		return std::nullopt;
	}
	const std::string name = block.value("blend", std::string{});
	if (name == "none")
	{
		return effect_player::blend_mode::none;
	}
	if (name == "alpha" || name == "blend")
	{
		return effect_player::blend_mode::alpha;
	}
	if (name == "add" || name == "additive")
	{
		return effect_player::blend_mode::additive;
	}
	return std::nullopt; // unknown -> fall back to the effect default
}

// A spell's OPTIONAL override of an effect's light, from a "light": { "tint": [r,g,b], "intensity": x }
// block on the projectile/impact. Absent keys leave the effect's own value (nullopt).
void parse_light_override(const nlohmann::json& block, std::optional<color>& tint, std::optional<float>& intensity)
{
	const auto light = block.find("light");
	if (light == block.end())
	{
		return;
	}
	if (const auto t = light->find("tint"); t != light->end() && t->is_array() && t->size() >= 3)
	{
		tint = color{static_cast<std::uint8_t>((*t)[0].get<int>()), static_cast<std::uint8_t>((*t)[1].get<int>()),
		             static_cast<std::uint8_t>((*t)[2].get<int>()), 255};
	}
	if (light->contains("intensity"))
	{
		intensity = light->at("intensity").get<float>();
	}
}

} // namespace

bool spell_player::load(asset_archives& archives)
{
	const std::vector<std::uint8_t> bytes = archives.read_data(manifest_path);
	if (bytes.empty())
	{
		log::warning("spells: {} not found (no spells)", manifest_path);
		return false;
	}
	nlohmann::json doc;
	try
	{
		doc = nlohmann::json::parse(bytes, nullptr, true, true); // ignore_comments = true
	}
	catch (const nlohmann::json::exception& error)
	{
		log::error("spells: cannot parse {}: {}", manifest_path, error.what());
		return false;
	}

	for (const nlohmann::json& record : doc.value("spells", nlohmann::json::array()))
	{
		spell_def def;
		def.id = record.value("id", std::string{});
		if (def.id.empty())
		{
			continue;
		}
		def.name = record.value("name", def.id);
		const nlohmann::json projectile = record.value("projectile", nlohmann::json::object());
		def.projectile_effect = projectile.value("effect", std::string{});
		def.speed_tiles = std::max(0.1, projectile.value("speed_tiles", 9.0));
		if (projectile.contains("repeat")) // accept true/false, or 1/0 for forgiveness
		{
			const nlohmann::json& repeat = projectile.at("repeat");
			def.projectile_repeat = repeat.is_number() ? repeat.get<double>() != 0.0 : repeat.get<bool>();
		}
		def.projectile_blend = parse_blend(projectile);
		parse_light_override(projectile, def.projectile_light_tint, def.projectile_light_intensity);
		def.count = std::max(1, projectile.value("count", 1));
		def.spawn_interval = std::max(0.0, projectile.value("spawn_interval", 0.08));
		if (projectile.contains("spawn_offset")) // [x, y] px offset from the caster tile centre
		{
			const nlohmann::json& offset = projectile.at("spawn_offset");
			if (offset.is_array() && offset.size() >= 2)
			{
				def.spawn_x = offset[0].get<double>();
				def.spawn_y = offset[1].get<double>();
			}
		}
		const nlohmann::json impact = record.value("impact", nlohmann::json::object());
		def.impact_effect = impact.value("effect", std::string{});
		def.impact_start = std::max(0, impact.value("frame_start", 0));
		def.impact_count = std::max(1, impact.value("frames", 1));
		def.impact_blend = parse_blend(impact);
		parse_light_override(impact, def.impact_light_tint, def.impact_light_intensity);
		m_list.push_back(spell_entry{def.id, def.name});
		m_defs.emplace(def.id, std::move(def));
	}
	log::info("spells: loaded {} spell(s) from {}", m_list.size(), manifest_path);
	return !m_list.empty();
}

void spell_player::preload(renderer& target, asset_archives& archives)
{
	for (const auto& [id, def] : m_defs)
	{
		if (!def.projectile_effect.empty())
		{
			m_effects.preload(def.projectile_effect, target, archives);
		}
		if (!def.impact_effect.empty())
		{
			m_effects.preload(def.impact_effect, target, archives);
		}
	}
}

double spell_player::impact_seconds(const spell_def& def) const
{
	return def.impact_count * m_effects.frame_ms(def.impact_effect) / 1000.0; // one pass through the window
}

void spell_player::cast(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
                        double from_y, double to_x, double to_y, double launch_height)
{
	const auto it = m_defs.find(std::string(spell_id));
	if (it == m_defs.end())
	{
		return; // unknown spell - harmless no-op
	}
	const spell_def& def = it->second;
	// from/to are the GROUND tile centres (they drive direction, depth, and impact). launch_height and the
	// per-spell spawn_offset only shift the DRAW position, so the depth path stays on the ground.
	const double dist = std::hypot(to_x - from_x, to_y - from_y);
	const double flight = std::max(min_flight_seconds, dist / (def.speed_tiles * tile_pixels));
	for (int i = 0; i < def.count; ++i)
	{
		missile shot;
		shot.def = &def;
		shot.dir = static_cast<int>(dir);
		shot.from_x = from_x;
		shot.from_y = from_y;
		shot.to_x = to_x;
		shot.to_y = to_y;
		shot.flight_seconds = flight;
		shot.delay = i * def.spawn_interval; // stagger a volley (0 for a single shot)
		shot.launch_height = launch_height;
		m_missiles.push_back(shot);
	}
}

void spell_player::update(double step_seconds)
{
	for (missile& shot : m_missiles)
	{
		shot.elapsed += step_seconds;
	}
	std::erase_if(m_missiles, [this](const missile& shot)
	              { return shot.def == nullptr
	                       || shot.elapsed >= shot.delay + shot.flight_seconds + impact_seconds(*shot.def); });
}

void spell_player::world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
{
	const missile& shot = m_missiles[index];
	const double life = shot.elapsed - shot.delay;
	if (life < shot.flight_seconds)
	{
		// in flight (or not yet launched): the interpolated position (clamped to the launch point)
		const double t = life > 0.0 ? life / shot.flight_seconds : 0.0;
		world_x = shot.from_x + (shot.to_x - shot.from_x) * t;
		world_y = shot.from_y + (shot.to_y - shot.from_y) * t;
	}
	else
	{
		world_x = shot.to_x; // impacting at the target
		world_y = shot.to_y;
	}
}

void spell_player::draw_world_sprite(std::size_t index, renderer& target, const camera& view) const
{
	const missile& shot = m_missiles[index];
	if (shot.def == nullptr)
	{
		return;
	}
	const double life = shot.elapsed - shot.delay; // seconds since THIS shot launched (volley stagger)
	if (life < 0.0)
	{
		return; // queued behind an earlier shot in the volley; not launched yet
	}
	const spell_def& def = *shot.def;
	if (life < shot.flight_seconds)
	{
		// flying: interpolate the position tile-to-tile and loop the frames for this facing. How many frames
		// per facing is a property of the EFFECT (effects.json), not the spell; 0 = the effect is not
		// directional, so play it as a single looping strip regardless of travel direction.
		const double t = life / shot.flight_seconds;
		// the ground path plus the DRAW offsets. BOTH the spawn nudge and the launch height taper from full at
		// the origin to 0 at the target, so the bolt spawns nudged high on the caster yet lands EXACTLY on the
		// target tile centre (matching the impact). spawn_offset positions the spawn, not the endpoint.
		const double taper = 1.0 - t;
		const double x = shot.from_x + (shot.to_x - shot.from_x) * t + def.spawn_x * taper;
		const double y = shot.from_y + (shot.to_y - shot.from_y) * t + (def.spawn_y - shot.launch_height) * taper;
		const double fm = m_effects.frame_ms(def.projectile_effect); // EFFECT owns animation speed
		const int per_dir = m_effects.frames_per_direction(def.projectile_effect);
		const int window = per_dir > 0 ? per_dir : 1; // 1 keeps a non-directional sheet on frame 0
		const int base = per_dir > 0 ? shot.dir * per_dir : 0;
		int elapsed_frames = static_cast<int>(life * 1000.0 / fm); // frames at native speed
		if (!def.projectile_repeat)
		{
			// no loop: play the window once, then hold the last frame for the rest of the flight
			elapsed_frames = std::min(elapsed_frames, window - 1);
		}
		const int step = elapsed_frames % window;
		const effect_player::blend_mode blend =
			def.projectile_blend.value_or(m_effects.default_blend(def.projectile_effect));
		m_effects.draw_frame(target, view, def.projectile_effect, base + step, x, y, blend);
	}
	else
	{
		// arrived: play the impact burst ONCE at the target (its window front to back, then done)
		const double since = life - shot.flight_seconds;
		const double fm = m_effects.frame_ms(def.impact_effect);
		const int step = static_cast<int>(since * 1000.0 / fm);
		if (step >= def.impact_count)
		{
			return; // burst finished (retired this frame by update)
		}
		const int frame = def.impact_start + step;
		const effect_player::blend_mode blend =
			def.impact_blend.value_or(m_effects.default_blend(def.impact_effect));
		// the impact centres on the target TILE (to_x/to_y are the tile centre). spawn_offset is a
		// PROJECTILE-only draw nudge (it positions the flying bolt on the caster); applying it here shoved
		// the burst off-centre toward the tile's bottom edge, so the impact ignores it - matching the impact
		// shadow, which already draws at to_x/to_y.
		m_effects.draw_frame(target, view, def.impact_effect, frame, shot.to_x, shot.to_y, blend);
	}
}

void spell_player::draw_world_shadow(std::size_t index, renderer& target, const camera& view,
                                     const shadow_projection& projection) const
{
	const missile& shot = m_missiles[index];
	if (shot.def == nullptr)
	{
		return;
	}
	const spell_def& def = *shot.def;
	const double life = shot.elapsed - shot.delay;
	if (life < 0.0)
	{
		return;
	}
	if (life < shot.flight_seconds)
	{
		// the flying bolt: ground path (no draw nudge) + the tapering launch height as its elevation
		const double t = life / shot.flight_seconds;
		const double gx = shot.from_x + (shot.to_x - shot.from_x) * t;
		const double gy = shot.from_y + (shot.to_y - shot.from_y) * t;
		const double fm = m_effects.frame_ms(def.projectile_effect);
		const int per_dir = m_effects.frames_per_direction(def.projectile_effect);
		const int window = per_dir > 0 ? per_dir : 1;
		const int base = per_dir > 0 ? shot.dir * per_dir : 0;
		int elapsed_frames = static_cast<int>(life * 1000.0 / fm);
		if (!def.projectile_repeat)
		{
			elapsed_frames = std::min(elapsed_frames, window - 1);
		}
		m_effects.draw_effect_shadow(def.projectile_effect, base + elapsed_frames % window, gx, gy,
		                             shot.launch_height * (1.0 - t), target, view, projection);
	}
	else
	{
		// the impact: on the ground at the target (no elevation)
		const double since = life - shot.flight_seconds;
		const int step = static_cast<int>(since * 1000.0 / m_effects.frame_ms(def.impact_effect));
		if (step >= def.impact_count)
		{
			return;
		}
		m_effects.draw_effect_shadow(def.impact_effect, def.impact_start + step, shot.to_x, shot.to_y, 0.0,
		                             target, view, projection);
	}
}

void spell_player::collect_lights(std::vector<effect_player::live_light>& out) const
{
	// build one live_light from an effect's light_spec at a ground point + elevation, with the spell's
	// tint/intensity overrides and a life fade folded in
	const auto emit = [&](const effect_player::light_spec& spec, const std::optional<color>& tint_override,
	                      const std::optional<float>& intensity_override, double ground_x, double ground_y,
	                      double lift, double fade)
	{
		if (!spec.enabled)
		{
			return;
		}
		effect_player::live_light light;
		light.emit_x = ground_x;
		light.emit_y = ground_y - lift; // the source rides at the effect's draw height
		light.ground_y = ground_y;
		light.altitude = lift;
		light.radius_x_tiles = spec.radius_x_tiles;
		light.radius_y_tiles = spec.radius_y_tiles;
		light.intensity = static_cast<float>(intensity_override.value_or(spec.intensity) * fade);
		light.tint = tint_override.value_or(spec.tint);
		light.flicker = spec.flicker;
		out.push_back(light);
	};

	for (const missile& shot : m_missiles)
	{
		if (shot.def == nullptr)
		{
			continue;
		}
		const spell_def& def = *shot.def;
		const double life = shot.elapsed - shot.delay;
		if (life < 0.0)
		{
			continue; // not launched yet
		}
		if (life < shot.flight_seconds)
		{
			// the projectile's light travels with the bolt, steady while it flies (fade = 1); its spawn nudge
			// tapers to 0 at the target the same way the bolt's does, so the light ends on the target tile
			// centre and hands off cleanly to the impact flash there.
			const double t = life / shot.flight_seconds;
			const double gx = shot.from_x + (shot.to_x - shot.from_x) * t + def.spawn_x * (1.0 - t);
			const double gy = shot.from_y + (shot.to_y - shot.from_y) * t + def.spawn_y * (1.0 - t);
			emit(m_effects.light_of(def.projectile_effect), def.projectile_light_tint,
			     def.projectile_light_intensity, gx, gy, shot.launch_height * (1.0 - t), 1.0);
		}
		else
		{
			// the impact's light flares at the target and fades as the burst plays out (follow the effect).
			// Centre it on the target TILE (to_x/to_y), matching the impact sprite - NOT the projectile's
			// spawn_offset, which would push the flash off-centre toward the tile's bottom edge.
			const double since = life - shot.flight_seconds;
			const double duration = def.impact_count * m_effects.frame_ms(def.impact_effect) / 1000.0;
			if (since >= duration)
			{
				continue;
			}
			emit(m_effects.light_of(def.impact_effect), def.impact_light_tint, def.impact_light_intensity,
			     shot.to_x, shot.to_y, 0.0, 1.0 - since / duration);
		}
	}
}

} // namespace hb::client
