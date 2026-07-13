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
#include <numbers>

namespace hb::client
{
namespace
{

using hb::shared::game::tile_pixels;

// data/spells.json - the client-side spell construction manifest (embedded in effects.hba via the recipe).
constexpr std::string_view manifest_path = "data/spells.json";

constexpr double min_flight_seconds = 0.05; // a same-tile cast still shows a brief travel
constexpr double ground_ellipse_squash = 0.5; // scatter y-range vs x-range: 2:1 so it lands on the floor

// The seconds a jitter level spreads a volley's `count` shots over (each shot launches at a random time in
// [0, window]) - also the spell's cast_length, the stationary hold. Named levels, not a raw authored number.
constexpr double jitter_window_small = 0.30;
constexpr double jitter_window_medium = 0.70;
constexpr double jitter_window_large = 1.30;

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
// block on a layer. Absent keys leave the effect's own value (nullopt).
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

	// --- parsing helpers (lambdas so they can build the private layer types) -----------------------
	const auto parse_mode = [](const std::string& name)
	{
		if (name == "single") return layer_mode::single;
		if (name == "order") return layer_mode::order;
		if (name == "random") return layer_mode::random;
		if (name == "random_cast") return layer_mode::random_cast;
		return layer_mode::all;
	};
	const auto parse_position = [](const nlohmann::json& block, emitter_position& pos)
	{
		// legacy single "spawn_offset": [x, y] -> one anchor
		if (const auto off = block.find("spawn_offset");
		    off != block.end() && off->is_array() && off->size() >= 2)
		{
			pos.offsets = {{(*off)[0].get<double>(), (*off)[1].get<double>()}};
		}
		const auto p = block.find("position");
		if (p == block.end())
		{
			return;
		}
		if (const auto offs = p->find("offsets"); offs != p->end() && offs->is_array() && !offs->empty())
		{
			pos.offsets.clear();
			for (const nlohmann::json& o : *offs)
			{
				if (o.is_array() && o.size() >= 2)
				{
					pos.offsets.emplace_back(o[0].get<double>(), o[1].get<double>());
				}
			}
			if (pos.offsets.empty())
			{
				pos.offsets = {{0.0, 0.0}};
			}
		}
		pos.count = std::max(0, p->value("count", 0));
		if (const auto s = p->find("scatter"); s != p->end())
		{
			pos.scatter.enabled = s->value("enabled", false);
			pos.scatter.min_fraction = std::max(0.0, s->value("min", 0.0));
			pos.scatter.max_fraction = std::max(pos.scatter.min_fraction, s->value("max", 0.0));
		}
	};
	const auto parse_layer = [&](const nlohmann::json& block, bool is_projectile)
	{
		effect_layer layer;
		layer.effect = block.value("effect", std::string{});
		layer.frame_start = std::max(0, block.value("frame_start", 0));
		layer.frames = std::max(1, block.value("frames", 1));
		if (block.contains("frame_ms"))
		{
			layer.frame_ms = std::max(1.0, block.at("frame_ms").get<double>());
		}
		layer.blend = parse_blend(block);
		layer.spawn_height = std::max(0.0, block.value("spawn_height", 0.0));
		if (is_projectile && block.contains("repeat")) // accept true/false, or 1/0 for forgiveness
		{
			const nlohmann::json& repeat = block.at("repeat");
			layer.repeat = repeat.is_number() ? repeat.get<double>() != 0.0 : repeat.get<bool>();
		}
		parse_position(block, layer.position);
		parse_light_override(block, layer.light_tint, layer.light_intensity);
		return layer;
	};
	const auto parse_group = [&](const nlohmann::json& value, bool is_projectile)
	{
		layer_group group;
		if (value.is_array()) // a bare array of layers -> mode all
		{
			for (const nlohmann::json& l : value)
			{
				group.layers.push_back(parse_layer(l, is_projectile));
			}
		}
		else if (value.is_object() && value.contains("layers") && value.at("layers").is_array())
		{
			group.mode = parse_mode(value.value("mode", std::string("all")));
			for (const nlohmann::json& l : value.at("layers"))
			{
				group.layers.push_back(parse_layer(l, is_projectile));
			}
		}
		else if (value.is_object()) // a single-layer object (has "effect", or is an empty timing layer)
		{
			group.layers.push_back(parse_layer(value, is_projectile));
		}
		return group;
	};

	for (const nlohmann::json& record : doc.value("spells", nlohmann::json::array()))
	{
		spell_def def;
		def.id = record.value("id", std::string{});
		if (def.id.empty())
		{
			continue;
		}
		def.name = record.value("name", def.id);
		// flight/volley config is spell-level; for the older schema it lived on the projectile object, so
		// fall back to reading it there when the spell-level key is absent.
		const nlohmann::json& proj = record.contains("projectile") ? record.at("projectile")
		                                                           : nlohmann::json::object();
		const bool proj_obj = proj.is_object();
		def.speed_tiles = std::max(0.1, record.value("speed_tiles", proj_obj ? proj.value("speed_tiles", 9.0)
		                                                                      : 9.0));
		def.count = std::max(1, record.value("count", proj_obj ? proj.value("count", 1) : 1));
		// volley timing: uniform (all at once) or a jitter level that streams the shots (and sets cast_length)
		const std::string jitter_name = record.value("jitter_mode", std::string("uniform"));
		def.jitter = jitter_name == "small_jitter"    ? jitter_mode::small_jitter
		             : jitter_name == "medium_jitter" ? jitter_mode::medium_jitter
		             : jitter_name == "large_jitter"  ? jitter_mode::large_jitter
		                                              : jitter_mode::uniform;
		// area barrage: each of the volley's `count` shots aims at its own scattered ground point
		if (const auto sp = record.find("spread"); sp != record.end() && sp->is_object())
		{
			def.spread.enabled = sp->value("enabled", true); // presence turns it on unless explicitly false
			def.spread.radius_tiles = std::max(0.0, sp->value("radius", 0.0));
			def.spread.width_tiles = std::max(0.0, sp->value("width", 0.0));
			def.spread.height_tiles = std::max(0.0, sp->value("height", 0.0));
		}
		if (record.contains("projectile"))
		{
			def.projectile = parse_group(record.at("projectile"), true);
		}
		if (record.contains("impact"))
		{
			def.impact = parse_group(record.at("impact"), false);
		}
		m_list.push_back(spell_entry{def.id, def.name});
		m_defs.emplace(def.id, std::move(def));
	}
	log::info("spells: loaded {} spell(s) from {}", m_list.size(), manifest_path);
	return !m_list.empty();
}

void spell_player::preload(renderer& target, asset_archives& archives)
{
	const auto preload_group = [&](const layer_group& group)
	{
		for (const effect_layer& layer : group.layers)
		{
			if (!layer.effect.empty())
			{
				m_effects.preload(layer.effect, target, archives);
			}
		}
	};
	for (const auto& [id, def] : m_defs)
	{
		preload_group(def.projectile);
		preload_group(def.impact);
	}
}

double spell_player::resolved_frame_ms(const effect_layer& layer) const
{
	return layer.frame_ms.value_or(m_effects.frame_ms(layer.effect));
}

double spell_player::impact_seconds(const effect_layer& layer) const
{
	return layer.frames * resolved_frame_ms(layer) / 1000.0; // one pass through the window
}

double spell_player::jitter_window(jitter_mode mode)
{
	switch (mode)
	{
	case jitter_mode::small_jitter:
		return jitter_window_small;
	case jitter_mode::medium_jitter:
		return jitter_window_medium;
	case jitter_mode::large_jitter:
		return jitter_window_large;
	case jitter_mode::uniform:
	default:
		return 0.0; // all at once - an instant cast, no stationary hold
	}
}

double spell_player::cast_length(std::string_view spell_id) const
{
	const auto it = m_defs.find(std::string(spell_id));
	return it == m_defs.end() ? 0.0 : jitter_window(it->second.jitter);
}

int spell_player::projectile_frame(const effect_layer& layer, int dir, double life) const
{
	const int per_dir = m_effects.frames_per_direction(layer.effect);
	// directional sheet: walk this facing's block. plain layer: animate its frame_start/frames window, so an
	// overlay (e.g. a glow riding the missile) plays its own frames instead of freezing on frame 0.
	const int window = per_dir > 0 ? per_dir : std::max(1, layer.frames);
	const int base = per_dir > 0 ? dir * per_dir : layer.frame_start;
	int step = static_cast<int>(life * 1000.0 / resolved_frame_ms(layer));
	if (!layer.repeat)
	{
		step = std::min(step, window - 1); // play once then hold the last frame
	}
	return base + step % window;
}

std::vector<const spell_player::effect_layer*> spell_player::active_layers(const layer_group& group,
                                                                          int /*shot_index*/, int cast_pick) const
{
	if (group.layers.empty())
	{
		return {};
	}
	const int n = static_cast<int>(group.layers.size());
	switch (group.mode)
	{
	case layer_mode::single:
		return {&group.layers[0]};
	case layer_mode::order:
	case layer_mode::random_cast:
		return {&group.layers[static_cast<std::size_t>(std::clamp(cast_pick, 0, n - 1))]};
	case layer_mode::random:
	{
		const int pick = static_cast<int>(m_rng() % static_cast<std::uint32_t>(n)); // re-rolled per shot
		return {&group.layers[static_cast<std::size_t>(pick)]};
	}
	case layer_mode::all:
	default:
	{
		std::vector<const effect_layer*> all;
		all.reserve(group.layers.size());
		for (const effect_layer& l : group.layers)
		{
			all.push_back(&l);
		}
		return all;
	}
	}
}

void spell_player::spawn_layer_instances(const effect_layer& layer, bool is_projectile,
                                         hb::shared::game::direction dir, double from_x, double from_y,
                                         double to_x, double to_y, double flight, double start_delay,
                                         double cast_launch_height)
{
	if (layer.effect.empty())
	{
		return; // an empty layer is a no-op (an absent projectile is just a travel timer for the impact)
	}
	const double radius = layer.position.scatter.enabled ? m_effects.sprite_radius(layer.effect) : 0.0;
	const std::size_t anchors = std::max<std::size_t>(1, layer.position.offsets.size());
	const int instances = layer.position.count > 0 ? layer.position.count : static_cast<int>(anchors);
	std::uniform_real_distribution<double> unit(0.0, 1.0);
	for (int k = 0; k < instances; ++k)
	{
		const std::pair<double, double>& anchor = layer.position.offsets[static_cast<std::size_t>(k) % anchors];
		double off_x = anchor.first;
		double off_y = anchor.second;
		if (layer.position.scatter.enabled && radius > 0.0)
		{
			// an area-uniform point in the elliptical annulus [min, max] * radius (2:1, on the ground)
			const double rmin = layer.position.scatter.min_fraction * radius;
			const double rmax = layer.position.scatter.max_fraction * radius;
			const double r = std::sqrt(unit(m_rng) * (rmax * rmax - rmin * rmin) + rmin * rmin);
			const double angle = unit(m_rng) * 2.0 * std::numbers::pi;
			off_x += r * std::cos(angle);
			off_y += r * std::sin(angle) * ground_ellipse_squash;
		}
		live_fx fx;
		fx.layer = &layer;
		fx.is_projectile = is_projectile;
		fx.dir = static_cast<int>(dir);
		fx.from_x = from_x;
		fx.from_y = from_y;
		fx.to_x = to_x;
		fx.to_y = to_y;
		fx.off_x = off_x;
		fx.off_y = off_y;
		// a projectile lifts by its spawn_height (or the cast default) and tapers to the ground; an impact
		// holds a constant lift (e.g. a firework high overhead)
		fx.elevation = layer.spawn_height > 0.0 ? layer.spawn_height
		                                        : (is_projectile ? cast_launch_height : 0.0);
		fx.flight_seconds = flight;
		fx.start_delay = start_delay;
		fx.elapsed = 0.0;
		m_live.push_back(fx);
	}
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
	// resolve the once-per-cast layer pick for order / random_cast (advances the group's round-robin)
	const auto cast_pick = [&](const layer_group& group)
	{
		if (group.layers.empty())
		{
			return 0;
		}
		const int n = static_cast<int>(group.layers.size());
		if (group.mode == layer_mode::order)
		{
			const int pick = group.order_next % n;
			group.order_next = (group.order_next + 1) % n; // mutable: the NEXT cast advances
			return pick;
		}
		if (group.mode == layer_mode::random_cast)
		{
			return static_cast<int>(m_rng() % static_cast<std::uint32_t>(n));
		}
		return 0;
	};
	const int proj_pick = cast_pick(def.projectile);
	const int impact_pick = cast_pick(def.impact);
	std::uniform_real_distribution<double> unit(0.0, 1.0);
	for (int i = 0; i < def.count; ++i)
	{
		// a spread volley aims each shot at its OWN random ground point (a disk of `radius` tiles, or a
		// `width` x `height` rectangle) around the target; the shot's projectile and impact share it, so the
		// missiles fan out and each bursts where it lands. A plain spell keeps the single aim point.
		double shot_to_x = to_x;
		double shot_to_y = to_y;
		if (def.spread.enabled)
		{
			if (def.spread.width_tiles > 0.0 && def.spread.height_tiles > 0.0)
			{
				const double half_w = 0.5 * def.spread.width_tiles * tile_pixels;
				const double half_h = 0.5 * def.spread.height_tiles * tile_pixels * ground_ellipse_squash;
				shot_to_x += (unit(m_rng) * 2.0 - 1.0) * half_w;
				shot_to_y += (unit(m_rng) * 2.0 - 1.0) * half_h;
			}
			else if (def.spread.radius_tiles > 0.0)
			{
				const double r = std::sqrt(unit(m_rng)) * def.spread.radius_tiles * tile_pixels; // area-uniform
				const double angle = unit(m_rng) * 2.0 * std::numbers::pi;
				shot_to_x += r * std::cos(angle);
				shot_to_y += r * std::sin(angle) * ground_ellipse_squash; // 2:1 so it lands across the floor
			}
		}
		// re-time the flight for this shot's scattered distance so the missile speed stays constant, and face
		// each missile along its own path (a wide spread would otherwise fly some missiles sideways)
		const double shot_dist = std::hypot(shot_to_x - from_x, shot_to_y - from_y);
		const double shot_flight = std::max(min_flight_seconds, shot_dist / (def.speed_tiles * tile_pixels));
		const hb::shared::game::direction shot_dir =
			def.spread.enabled ? hb::shared::game::direction_to(static_cast<int>(from_x), static_cast<int>(from_y),
			                                                    static_cast<int>(shot_to_x),
			                                                    static_cast<int>(shot_to_y))
			                   : dir;
		// timing: uniform fires every shot at once; a jitter level gives each shot a random delay within its
		// window so the missiles stream out one after another (that window is also the spell's cast_length).
		const double window = jitter_window(def.jitter);
		const double delay = window > 0.0 ? unit(m_rng) * window : 0.0;
		for (const effect_layer* layer : active_layers(def.projectile, i, proj_pick))
		{
			spawn_layer_instances(*layer, true, shot_dir, from_x, from_y, shot_to_x, shot_to_y, shot_flight,
			                      delay, launch_height);
		}
		// the impact waits out the flight before it plays (a same-tile cast still shows the brief travel)
		for (const effect_layer* layer : active_layers(def.impact, i, impact_pick))
		{
			spawn_layer_instances(*layer, false, shot_dir, from_x, from_y, shot_to_x, shot_to_y, shot_flight,
			                      delay + shot_flight, launch_height);
		}
	}
}

void spell_player::update(double step_seconds)
{
	for (live_fx& fx : m_live)
	{
		fx.elapsed += step_seconds;
	}
	std::erase_if(m_live, [this](const live_fx& fx)
	{
		if (fx.layer == nullptr)
		{
			return true;
		}
		const double life = fx.elapsed - fx.start_delay;
		const double lifetime = fx.is_projectile ? fx.flight_seconds : impact_seconds(*fx.layer);
		return life >= lifetime;
	});
}

void spell_player::world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
{
	const live_fx& fx = m_live[index];
	const double life = fx.elapsed - fx.start_delay;
	if (fx.is_projectile && life < fx.flight_seconds)
	{
		// in flight (or not launched): the interpolated GROUND position (spawn nudge tapers to the target)
		const double t = life > 0.0 ? life / fx.flight_seconds : 0.0;
		world_x = fx.from_x + (fx.to_x - fx.from_x) * t + fx.off_x * (1.0 - t);
		world_y = fx.from_y + (fx.to_y - fx.from_y) * t + fx.off_y * (1.0 - t);
	}
	else
	{
		world_x = fx.to_x + fx.off_x; // at the target (impact), or arrived (depth by the ground point)
		world_y = fx.to_y + fx.off_y;
	}
}

void spell_player::draw_world_sprite(std::size_t index, renderer& target, const camera& view) const
{
	const live_fx& fx = m_live[index];
	if (fx.layer == nullptr || fx.layer->effect.empty())
	{
		return;
	}
	const double life = fx.elapsed - fx.start_delay;
	if (life < 0.0)
	{
		return; // queued behind the flight / an earlier volley shot; not begun yet
	}
	const effect_layer& layer = *fx.layer;
	const effect_player::blend_mode blend = layer.blend.value_or(m_effects.default_blend(layer.effect));
	if (fx.is_projectile)
	{
		if (life >= fx.flight_seconds)
		{
			return; // arrived - the impact instances take over
		}
		const double t = fx.flight_seconds > 0.0 ? life / fx.flight_seconds : 1.0;
		const double taper = 1.0 - t;
		const double gx = fx.from_x + (fx.to_x - fx.from_x) * t + fx.off_x * taper;
		const double gy = fx.from_y + (fx.to_y - fx.from_y) * t + fx.off_y * taper;
		const double elev = fx.elevation * taper; // launch height tapers to the ground at the target
		m_effects.draw_frame(target, view, layer.effect, projectile_frame(layer, fx.dir, life), gx, gy - elev,
		                     blend);
	}
	else
	{
		const double step = life * 1000.0 / resolved_frame_ms(layer);
		const int frame_step = static_cast<int>(step);
		if (frame_step >= layer.frames)
		{
			return; // burst finished (retired this frame by update)
		}
		// the impact plays at its emitter offset from the target, lifted by its spawn_height (0 = ground)
		m_effects.draw_frame(target, view, layer.effect, layer.frame_start + frame_step, fx.to_x + fx.off_x,
		                     fx.to_y + fx.off_y - fx.elevation, blend);
	}
}

void spell_player::draw_world_shadow(std::size_t index, renderer& target, const camera& view,
                                     const shadow_projection& projection) const
{
	const live_fx& fx = m_live[index];
	if (fx.layer == nullptr || fx.layer->effect.empty())
	{
		return;
	}
	const double life = fx.elapsed - fx.start_delay;
	if (life < 0.0)
	{
		return;
	}
	const effect_layer& layer = *fx.layer;
	if (fx.is_projectile)
	{
		if (life >= fx.flight_seconds)
		{
			return;
		}
		const double t = fx.flight_seconds > 0.0 ? life / fx.flight_seconds : 1.0;
		const double gx = fx.from_x + (fx.to_x - fx.from_x) * t + fx.off_x * (1.0 - t);
		const double gy = fx.from_y + (fx.to_y - fx.from_y) * t + fx.off_y * (1.0 - t);
		m_effects.draw_effect_shadow(layer.effect, projectile_frame(layer, fx.dir, life), gx, gy,
		                             fx.elevation * (1.0 - t), target, view, projection);
	}
	else
	{
		const int frame_step = static_cast<int>(life * 1000.0 / resolved_frame_ms(layer));
		if (frame_step >= layer.frames)
		{
			return;
		}
		m_effects.draw_effect_shadow(layer.effect, layer.frame_start + frame_step, fx.to_x + fx.off_x,
		                             fx.to_y + fx.off_y, fx.elevation, target, view, projection);
	}
}

void spell_player::collect_lights(std::vector<effect_player::live_light>& out) const
{
	// build one live_light from an effect's light_spec at a ground point + elevation, with the layer's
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

	for (const live_fx& fx : m_live)
	{
		if (fx.layer == nullptr || fx.layer->effect.empty())
		{
			continue;
		}
		const effect_layer& layer = *fx.layer;
		const double life = fx.elapsed - fx.start_delay;
		if (life < 0.0)
		{
			continue; // not begun yet
		}
		if (fx.is_projectile)
		{
			if (life >= fx.flight_seconds)
			{
				continue;
			}
			const double t = fx.flight_seconds > 0.0 ? life / fx.flight_seconds : 1.0;
			double gx = fx.from_x + (fx.to_x - fx.from_x) * t + fx.off_x * (1.0 - t);
			const double gy = fx.from_y + (fx.to_y - fx.from_y) * t + fx.off_y * (1.0 - t);
			double lift = fx.elevation * (1.0 - t);
			// a follow_brightest_pixel projectile rides its light on the bolt's bright core
			double dx = 0.0;
			double dy = 0.0;
			if (m_effects.light_follow_offset(layer.effect, projectile_frame(layer, fx.dir, life), dx, dy))
			{
				gx += dx;
				lift += -dy;
			}
			emit(m_effects.light_of(layer.effect), layer.light_tint, layer.light_intensity, gx, gy, lift, 1.0);
		}
		else
		{
			const double duration = impact_seconds(layer);
			if (life >= duration)
			{
				continue;
			}
			// a follow_brightest_pixel impact rides its light on the burst's bright core: the pool tracks the
			// hotspot across the ground and the emitter lifts (on top of any spawn_height) as the glow rises.
			double ground_x = fx.to_x + fx.off_x;
			double lift = fx.elevation;
			double dx = 0.0;
			double dy = 0.0;
			const int frame = layer.frame_start + static_cast<int>(life * 1000.0 / resolved_frame_ms(layer));
			if (m_effects.light_follow_offset(layer.effect, frame, dx, dy))
			{
				ground_x += dx;
				lift += -dy; // dy is negative when the core sits above the anchor -> more lift
			}
			emit(m_effects.light_of(layer.effect), layer.light_tint, layer.light_intensity, ground_x,
			     fx.to_y + fx.off_y, lift, 1.0 - life / duration);
		}
	}
}

} // namespace hb::client
