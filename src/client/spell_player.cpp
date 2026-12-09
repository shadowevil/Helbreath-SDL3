#include "spell_player.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "angles.h"
#include "asset_archives.h"
#include "camera.h"
#include "client_config.h"
#include "renderer.h"
#include "sound_bindings.h" // which sound a spell phase / an effect raises

#include "shared/game/animation.h" // direction_count
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <utility>

namespace hb::client
{
	namespace units = hb::shared::units;

	// The JSON readers stay file-local so nlohmann/json.hpp stays out of spell_player.h.
	namespace
	{

		// `tiles` as [[dx, dy], ...] plus the `space` it is read in ("facing" rotates with the cast). One
		// reader for the emitter pattern and the volley spread, which share tile_step_offset too.
		void parse_tile_pattern(const nlohmann::json& block, std::vector<std::pair<int, int>>& tiles,
		                        bool& facing_space)
		{
			if (const auto ts = block.find("tiles"); ts != block.end() && ts->is_array())
			{
				for (const nlohmann::json& step : *ts)
				{
					if (step.is_array() && step.size() >= spell_player::json_pair_size)
					{
						tiles.emplace_back(step[0].get<int>(), step[1].get<int>());
					}
				}
			}
			if (const auto space = block.find("space"); space != block.end() && space->is_string())
			{
				facing_space = space->get<std::string>() == "facing";
			}
		}

		// An authored [r, g, b]; `out` is left alone when the key is absent or malformed, so seed it first.
		void parse_rgb(const nlohmann::json& block, std::string_view key, color& out)
		{
			const auto c = block.find(key);
			if (c == block.end() || !c->is_array() || c->size() < effect_player::rgb_channel_count)
			{
				return;
			}
			const auto channel = [](const nlohmann::json& value)
			{
				return static_cast<std::uint8_t>(
					std::clamp(value.get<int>(), 0, static_cast<int>(effect_player::channel_max)));
			};
			out = color{channel((*c)[0]), channel((*c)[1]), channel((*c)[2]), effect_player::opaque_alpha};
		}

		// An OPTIONAL blend override: "add" | "alpha" | "none" (effects.json's "blend" == alpha). Absent or
		// unknown -> nullopt, the effect's own default.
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

		// The tiles around a beat's tile, as [dx, dy] whole-tile steps: where a `splash` lands.
		constexpr std::size_t neighbour_tile_count = 8; // the ring of a 3x3 around its centre
		constexpr std::array<std::pair<int, int>, neighbour_tile_count> neighbour_tile_steps{{
			{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1},
		}};

	} // namespace

	void spell_player::ground_ring_offset(std::mt19937& rng, double inner, double outer, double& dx, double& dy)
	{
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		const double r = std::sqrt(unit(rng) * (outer * outer - inner * inner) + inner * inner);
		const double angle = unit(rng) * two_pi;
		dx = r * std::cos(angle);
		dy = r * std::sin(angle) * ground_ellipse_squash;
	}

	double spell_player::jitter_spec::delay_of(int index, std::mt19937& rng) const
	{
		if (!enabled || index < 0)
		{
			return 0.0;
		}
		if (even)
		{
			return step * index; // deterministic: item 0 fires immediately, each next one a step later
		}
		// the FIRST item fires at the window's start (an authored min is a deliberate lead-in)
		if (index == 0)
		{
			return min;
		}
		return std::uniform_real_distribution<double>(min, max)(rng);
	}

	double spell_player::jitter_spec::span(int count) const
	{
		if (!enabled || count <= 0)
		{
			return 0.0;
		}
		if (even)
		{
			return step * (count - 1); // the LAST item sets the span (a lone item fires at 0)
		}
		// item 0 is pinned to `min`, so a lone item never reaches `max` - reporting it would over-lock
		return count <= 1 ? min : max;
	}

	double spell_player::jitter_total_span(const spell_def& def)
	{
		// only layers a cast can reach: 'single' plays layers[0] alone, and an empty layer spawns nothing
		double widest_emitter = 0.0;
		for (const layer_group* group : {&def.projectile, &def.impact})
		{
			const std::size_t reachable = group->mode == layer_mode::single
			                                  ? std::min<std::size_t>(1, group->layers.size())
			                                  : group->layers.size();
			for (std::size_t i = 0; i < reachable; ++i)
			{
				const effect_layer& layer = group->layers[i];
				if (!layer_spawns(layer))
				{
					continue; // spawn_layer_instances skips these, so their jitter never plays
				}
				widest_emitter = std::max(widest_emitter, layer.position.jitter.span(layer_instance_count(layer)));
			}
		}
		return def.jitter.span(def.count) + widest_emitter;
	}

	bool spell_player::load(asset_archives& archives, catalog& shared)
	{
		if (!shared.parsed)
		{
			shared.parsed = true;
			shared.usable = parse_manifest(archives, shared);
		}
		// the screen keeps its own copy: live instances point into it and order-mode layers advance it
		m_defs = shared.defs;
		m_splash_looks = shared.splash_looks;
		m_list = shared.list;
		return shared.usable;
	}

	bool spell_player::parse_manifest(asset_archives& archives, catalog& out)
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
			doc = client_config::parse_with_comments(bytes); // ignore_comments = true
		}
		catch (const nlohmann::json::exception& error)
		{
			log::error("spells: cannot parse {}: {}", manifest_path, error.what());
			return false;
		}

		// --- parsing helpers (lambdas so they can build the private layer types) -----------------------
		const auto parse_mode = [](const std::string& name)
		{
			if (name == "single")
			{
				return layer_mode::single;
			}
			if (name == "order")
			{
				return layer_mode::order;
			}
			if (name == "random")
			{
				return layer_mode::random;
			}
			if (name == "random_cast")
			{
				return layer_mode::random_cast;
			}
			return layer_mode::all;
		};
		// An OPTIONAL time-spread, authored in ms and held in seconds. Absent / malformed / non-positive
		// leaves it disabled (every item at once).
		const auto parse_jitter = [](const nlohmann::json& block, std::string_view key)
		{
			jitter_spec spec;
			const auto it = block.find(key);
			if (it == block.end())
			{
				return spec;
			}
			if (it->is_number())
			{
				spec.step = std::clamp(it->get<double>(), 0.0, max_jitter_ms) / units::milliseconds_per_second;
				spec.even = true;
				spec.enabled = spec.step > 0.0;
				return spec;
			}
			if (it->is_object())
			{
				const double min_ms = std::clamp(it->value("min", 0.0), 0.0, max_jitter_ms);
				spec.min = min_ms / units::milliseconds_per_second;
				spec.max = std::clamp(it->value("max", 0.0), min_ms, max_jitter_ms) / units::milliseconds_per_second;
				spec.even = false;
				spec.enabled = spec.max > 0.0;
			}
			return spec;
		};
		const auto parse_position = [&parse_jitter](const nlohmann::json& block, emitter_position& pos)
		{
			// legacy single "spawn_offset": [x, y] -> one anchor
			if (const auto off = block.find("spawn_offset");
			    off != block.end() && off->is_array() && off->size() >= json_pair_size)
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
					if (o.is_array() && o.size() >= json_pair_size)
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
			parse_tile_pattern(*p, pos.tiles, pos.facing_space);
			pos.along_path = p->value("along_path", false);
			pos.start_tiles = std::max(0.0, p->value("start_tiles", 0.0));
			if (pos.along_path && !pos.tiles.empty())
			{
				log::warning("an emitter asks for both a tile pattern and a path run - the path wins");
				pos.tiles.clear();
			}
			if (pos.facing_space && pos.offsets.size() > 1)
			{
				// the basis rotates `tiles` only, so several pixel anchors would give a half-rotated pattern
				log::warning("an emitter mixes facing-space tiles with explicit pixel offsets - only the tiles "
				             "rotate with the cast");
			}
			pos.jitter = parse_jitter(*p, "jitter_ms");
		};
		// An OPTIONAL procedural bolt; both ends name an anchor ("caster" or "target") plus a pixel offset.
		const auto parse_beam = [](const nlohmann::json& block, beam_spec& spec)
		{
			const auto b = block.find("beam");
			if (b == block.end() || !b->is_object())
			{
				return;
			}
			const auto read_end = [](const nlohmann::json& block2, std::string_view key, beam_end& end)
			{
				const auto e = block2.find(key);
				if (e == block2.end() || !e->is_object())
				{
					return;
				}
				end.anchor = e->value("anchor", std::string("target")) == "caster" ? cast_anchor::caster
				                                                                   : cast_anchor::target;
				if (const auto off = e->find("offset"); off != e->end() && off->is_array() && off->size() >= json_pair_size)
				{
					end.offset_x = (*off)[0].get<double>();
					end.offset_y = (*off)[1].get<double>();
				}
			};
			read_end(*b, "from", spec.from);
			read_end(*b, "to", spec.to);
			spec.splits = std::clamp(b->value("splits", spec.splits), 1, bolt_max_splits);
			spec.wander = std::max(0.0, b->value("wander", spec.wander));
			spec.roughness = std::clamp(b->value("roughness", spec.roughness), min_beam_roughness, max_beam_roughness);
			spec.forks = std::clamp(b->value("forks", spec.forks), 0, max_bolt_forks);
			spec.look.core_width = std::max(min_beam_width, b->value("core_width", spec.look.core_width));
			spec.look.glow_width = std::max(min_beam_width, b->value("glow_width", spec.look.glow_width));
			spec.flicker_seconds = std::clamp(b->value("flicker_ms", spec.flicker_seconds * units::milliseconds_per_second),
			                                  min_beam_flicker_ms, max_beam_flicker_ms) / units::milliseconds_per_second;
			spec.flashes = std::clamp(b->value("flashes", spec.flashes), 1, max_beam_flashes);
			spec.look.leader_alpha = std::clamp(b->value("leader_alpha", spec.look.leader_alpha), 0.0, 1.0);
			spec.surge_seconds = std::clamp(b->value("surge_ms", spec.surge_seconds * units::milliseconds_per_second), 0.0,
			                                max_beam_surge_ms) / units::milliseconds_per_second;
			spec.hold_seconds = std::clamp(b->value("hold_ms", spec.hold_seconds * units::milliseconds_per_second), 0.0,
			                               max_beam_hold_ms) / units::milliseconds_per_second;
			spec.fade_seconds = std::clamp(b->value("fade_ms", spec.fade_seconds * units::milliseconds_per_second), 0.0,
			                               max_beam_fade_ms) / units::milliseconds_per_second;
			// Clamped, though the product is what max_beam_light_intensity bounds. `peak_light` is no longer
			// read: the strike's impact layer carries its own light.
			spec.path_light = std::clamp(b->value("path_light", spec.path_light), 0.0, max_beam_path_light);
			parse_rgb(*b, "core", spec.look.core);
			parse_rgb(*b, "glow", spec.look.glow);
			parse_rgb(*b, "hot", spec.look.hot);
			spec.look.hot_mix = std::clamp(b->value("hot_mix", spec.look.hot_mix), 0.0, 1.0);
			spec.look.hot_width_gain = std::clamp(b->value("hot_width_gain", spec.look.hot_width_gain),
			                                      min_beam_hot_width_gain, max_beam_hot_width_gain);
			spec.enabled = true;
		};
		// Which spell is being parsed, for the diagnostics a couple of lambdas deep.
		std::string current_spell;
		// Turn a layer's stage SELECTION into its playback plan (.claude/design/effects/staged.md 10). No
		// selection leaves the plan empty: the layer plays as it always has.
		const auto resolve_plan = [&](const nlohmann::json& block, effect_layer& layer, bool is_projectile)
		{
			const auto selection = block.find("stages");
			if (selection == block.end())
			{
				return;
			}
			if (!selection->is_array() || layer.effect.empty())
			{
				log::warning("spell '{}' has a malformed stage selection - ignored", current_spell);
				return;
			}
			// a projectile's life is its flight and a beam runs its own phases, so stages would do nothing
			if (is_projectile || layer.beam.enabled)
			{
				log::warning("spell '{}' declares stages on a {} layer - stages are impact-only, ignored",
				             current_spell, is_projectile ? "projectile" : "beam");
				return;
			}
			const std::span<const effect_player::stage_def> published = m_effects.stages_of(layer.effect);
			if (published.empty())
			{
				log::warning("spell '{}' selects stages but effect '{}' publishes none - ignored", current_spell,
				             layer.effect);
				return;
			}
			const double frame_ms = layer.frame_ms_resolved; // already resolved against the effect by parse_layer
			bool held_one = false;
			for (const nlohmann::json& entry : *selection)
			{
				// a bare string selects a stage as-is; an object carries its parameters
				std::string wanted;
				double duration_ms = 0.0;
				bool has_duration = false;
				if (entry.is_string())
				{
					wanted = entry.get<std::string>();
				}
				else if (entry.is_object())
				{
					if (const auto it = entry.find("id"); it != entry.end() && it->is_string())
					{
						wanted = it->get<std::string>();
					}
					if (const auto it = entry.find("duration_ms"); it != entry.end() && it->is_number())
					{
						duration_ms = std::clamp(it->get<double>(), 0.0, max_stage_duration_ms);
						has_duration = true;
					}
				}
				const auto found = std::find_if(published.begin(), published.end(),
				                                [&wanted](const effect_player::stage_def& s)
				                                { return s.id == wanted; });
				if (found == published.end())
				{
					log::warning("spell '{}' selects stage '{}', which effect '{}' does not publish - skipped",
					             current_spell, wanted, layer.effect);
					continue;
				}
				playback_stage stage;
				stage.frame_start = found->frame_start;
				stage.frame_count = found->frame_count;
				// only the FIRST repeating stage is held; a second would be a competing sequencer
				stage.repeat = found->repeat && !held_one;
				if (found->repeat && held_one)
				{
					log::warning("spell '{}' holds more than one repeating stage of '{}' - only the first is "
					             "held, '{}' plays once",
					             current_spell, layer.effect, wanted);
				}
				if (stage.repeat)
				{
					held_one = true;
					// rounded UP to whole cycles, so the closing stage takes over from the top of a loop
					const double cycle = stage.frame_count * frame_ms;
					const double cycles = cycle > 0.0 ? std::ceil(duration_ms / cycle) : 0.0;
					stage.seconds = cycles * cycle / units::milliseconds_per_second;
				}
				else
				{
					stage.seconds = stage.frame_count * frame_ms / units::milliseconds_per_second;
					if (has_duration)
					{
						log::debug("spell '{}' gives stage '{}' a duration, but it does not repeat - ignored",
						           current_spell, wanted);
					}
				}
				layer.plan.push_back(stage);
			}
			if (layer.plan.empty())
			{
				log::warning("spell '{}' resolved no usable stages for '{}' - it plays the whole effect once",
				             current_spell, layer.effect);
				// the EFFECT's own window, not `frames` = 1, so the failure plays the whole thing
				m_effects.window_of(layer.effect, layer.frame_start, layer.frames);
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
				layer.frame_ms = std::max(effect_player::min_frame_ms, block.at("frame_ms").get<double>());
			}
			layer.blend = parse_blend(block);
			if (block.contains("tint"))
			{
				color tint = effect_player::untinted;
				parse_rgb(block, "tint", tint);
				layer.tint = tint;
			}
			layer.spawn_height = std::max(0.0, block.value("spawn_height", 0.0));
			layer.fall_seconds = std::clamp(block.value("fall_ms", 0.0), 0.0, max_fall_ms) / units::milliseconds_per_second;
			layer.hold_last_seconds =
				std::clamp(block.value("hold_last_ms", 0.0), 0.0, max_hold_last_ms) / units::milliseconds_per_second;
			if (const auto sp = block.find("spawn_point"); sp != block.end() && sp->is_string())
			{
				const bool overhead = sp->get<std::string>() == "target";
				// left at `caster` on an impact, so no reader has to remember the value means nothing there
				if (overhead && !is_projectile)
				{
					log::warning("spell '{}' sets a spawn point on an impact layer - an impact already plays "
					             "at the target, so it is ignored",
					             current_spell);
				}
				else if (overhead)
				{
					layer.spawn_from = cast_anchor::target;
				}
			}
			if (layer.fall_seconds > 0.0 && layer.spawn_height <= 0.0)
			{
				log::warning("spell '{}' authors a fall with no spawn_height - there is no height to fall from",
				             current_spell);
			}
			// Effect properties cached so the per-frame path never does a string-hashing lookup. A branch, not
			// value_or, whose argument would pay for the lookup eagerly.
			layer.one_per_tile = m_effects.one_per_tile(layer.effect);
			layer.frames_per_direction = m_effects.frames_per_direction(layer.effect);
			// read by a ray beam only (cast_ray); anywhere else it is inert
			layer.stretch_length_px = std::max(0.0, block.value("length_px", 0.0));
			layer.frame_ms_resolved =
				layer.frame_ms.has_value() ? *layer.frame_ms : m_effects.frame_ms(layer.effect);
			// THE LIGHT: the effect's own block is the default (user, 2026-07-29); this spell overrides only
			// what it names. A threshold override re-derives from other pixels, so that bake is not shared.
			if (const effect_player::effect_light* base = m_effects.light_for(layer.effect); base != nullptr)
			{
				layer.light_resolved = *base;
			}
			if (const auto light = block.find("light"); light != block.end())
			{
				if (light->is_boolean() || light->is_null())
				{
					// "light": false - this spell's use of the effect emits nothing, whatever the effect says
					layer.light_resolved.present = light->is_boolean() && light->get<bool>();
				}
				else if (light->is_number())
				{
					layer.light_resolved.present = true;
					layer.light_resolved.threshold = light->get<double>();
				}
				else if (light->is_object())
				{
					layer.light_resolved.present = true;
					if (const auto v = light->find("threshold"); v != light->end() && v->is_number())
					{
						layer.light_resolved.threshold = v->get<double>();
					}
					if (const auto v = light->find("gain"); v != light->end() && v->is_number())
					{
						// the override door of effect_light::max_gain; warned, since a value silently
						// ignored gets typed again, larger
						const double authored = v->get<double>();
						if (authored < 0.0 || authored > effect_player::effect_light::max_gain)
						{
							log::warning("spell '{}' authors a light gain of {} - clamped to {}", current_spell,
							             authored, effect_player::effect_light::max_gain);
						}
						layer.light_resolved.gain = std::clamp(authored, 0.0, effect_player::effect_light::max_gain);
					}
					if (const auto v = light->find("height"); v != light->end() && v->is_number())
					{
						layer.light_resolved.height = v->get<double>();
					}
					if (const auto v = light->find("tint");
					    v != light->end() && v->is_array() && v->size() >= effect_player::rgb_channel_count)
					{
						layer.light_resolved.tint = color{(*v)[0].get<std::uint8_t>(),
						                                  (*v)[1].get<std::uint8_t>(),
						                                  (*v)[2].get<std::uint8_t>(), effect_player::opaque_alpha};
					}
					// as in effect_player: the new key wins, the old spelling still reads
					if (const auto v = light->find("produces_shadows"); v != light->end() && v->is_boolean())
					{
						layer.light_resolved.produces_shadows = v->get<bool>();
					}
					else if (const auto old = light->find("casts_shadow");
					         old != light->end() && old->is_boolean())
					{
						layer.light_resolved.produces_shadows = old->get<bool>();
					}
				}
			}
			if (is_projectile && block.contains("repeat")) // accept true/false, or 1/0 for forgiveness
			{
				const nlohmann::json& repeat = block.at("repeat");
				layer.repeat = repeat.is_number() ? repeat.get<double>() != 0.0 : repeat.get<bool>();
			}
			parse_position(block, layer.position);
			parse_beam(block, layer.beam);
			// A BOLT LIGHTS BY DEFAULT: it names no effect, so the catalogue gives it none. This must stay
			// AFTER parse_beam - above it, beam.enabled was never yet set and no bolt ever lit.
			if (layer.beam.enabled && !layer.light_resolved.present)
			{
				layer.light_resolved.present = true;
				layer.light_resolved.gain = beam_default_light_gain;
			}
			resolve_plan(block, layer, is_projectile);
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
			current_spell = def.id; // parse_layer reads this for its diagnostics
			// the older schema kept the flight/volley keys on the projectile object; fall back to them there
			const nlohmann::json& proj = record.contains("projectile") ? record.at("projectile")
			                                                           : nlohmann::json::object();
			const bool proj_obj = proj.is_object();
			const double legacy_speed = proj_obj ? proj.value("speed_tiles", default_speed_tiles) : default_speed_tiles;
			def.speed_tiles = std::max(min_speed_tiles, record.value("speed_tiles", legacy_speed));
			def.count = std::max(1, record.value("count", proj_obj ? proj.value("count", 1) : 1));
			def.jitter = parse_jitter(record, "jitter_ms");
			// guarded like parse_jitter: a non-numeric value would throw out of load()
			if (const auto cs = record.find("cast_ms"); cs != record.end() && cs->is_number())
			{
				def.cast_seconds = std::clamp(cs->get<double>(), 0.0, max_cast_ms) / units::milliseconds_per_second;
			}
			// One `spread` reader for the spell's volley and an `end_burst`'s cluster.
			const auto parse_spread = [&](const nlohmann::json& sp, spread_spec& out)
			{
				out.enabled = sp.value("enabled", true); // presence turns it on unless explicitly false
				out.path_width_tiles = std::max(0.0, sp.value("path_width", 0.0));
				out.radius_tiles = std::max(0.0, sp.value("radius", 0.0));
				out.width_tiles = std::max(0.0, sp.value("width", 0.0));
				out.height_tiles = std::max(0.0, sp.value("height", 0.0));
				parse_tile_pattern(sp, out.tiles, out.facing_space);
				if (out.facing_space && out.tiles.empty())
				{
					log::warning("spell '{}' asks for a facing-space spread but authors no tiles - the random "
					             "shapes are world-space, so the facing is ignored",
					             def.id);
				}
			};
			if (const auto sp = record.find("spread"); sp != record.end() && sp->is_object())
			{
				parse_spread(*sp, def.spread);
				// one shot per aim tile unless the spell states a count, as an emitter pattern does
				if (!def.spread.tiles.empty() && !record.contains("count"))
				{
					def.count = static_cast<int>(def.spread.tiles.size());
				}
			}
			// THE CLIMAX, parsed as a small spell of its own; it borrows the spell's layers
			if (const auto eb = record.find("end_burst"); eb != record.end() && eb->is_object())
			{
				def.end_burst.enabled = eb->value("enabled", true);
				def.end_burst.count = std::max(1, eb->value("count", 1));
				def.end_burst.jitter = parse_jitter(*eb, "jitter_ms");
				if (const auto sp = eb->find("spread"); sp != eb->end() && sp->is_object())
				{
					parse_spread(*sp, def.end_burst.spread);
					if (def.end_burst.spread.path_width_tiles > 0.0)
					{
						log::warning("spell '{}' authors path_width inside end_burst - a burst is a cluster at "
						             "one point, not a band along the cast, so it is ignored",
						             def.id);
						def.end_burst.spread.path_width_tiles = 0.0;
					}
				}
			}
			// THE SPLASH: its own layers, kept as a small spell beside the def so spawn_shot can lay them
			if (const auto sp = record.find("splash"); sp != record.end() && sp->is_object())
			{
				def.splash.enabled = sp->value("enabled", true);
				def.splash.count = std::clamp(sp->value("count", 1), 1, max_splash_shards_per_tile);
				def.splash.tiles = std::clamp(sp->value("tiles", splash_neighbour_tiles), 1, splash_neighbour_tiles);
				def.splash.jitter = parse_jitter(*sp, "jitter_ms");
				spell_def look;
				look.id = def.id;
				look.speed_tiles = std::max(min_speed_tiles, sp->value("speed_tiles", def.speed_tiles));
				if (sp->contains("projectile"))
				{
					look.projectile = parse_group(sp->at("projectile"), true);
				}
				if (sp->contains("impact"))
				{
					look.impact = parse_group(sp->at("impact"), false);
				}
				out.splash_looks.emplace(def.id, std::move(look)); // first wins, as for defs below
			}
			// THE RAY (God's Hand): four groups of impact-style layers, timed by cast_ray from the aim beat
			if (const auto ray = record.find("ray"); ray != record.end() && ray->is_object())
			{
				def.ray.enabled = ray->value("enabled", true);
				def.ray.start_tiles = std::clamp(ray->value("start_tiles", def.ray.start_tiles), 0.0, max_ray_start_tiles);
				def.ray.seconds_per_tile =
					std::clamp(ray->value("ms_per_tile", default_ray_ms_per_tile), 0.0, max_ray_ms_per_tile)
					/ units::milliseconds_per_second;
				def.ray.linger_seconds =
					std::clamp(ray->value("linger_ms", 0.0), 0.0, max_hold_last_ms) / units::milliseconds_per_second;
				const auto ray_group = [&](std::string_view key, layer_group& out_group)
				{
					if (const auto it = ray->find(key); it != ray->end())
					{
						out_group = parse_group(*it, false);
					}
				};
				ray_group("crown", def.ray.crown);
				ray_group("beam", def.ray.beam);
				ray_group("contact", def.ray.contact);
				ray_group("impact", def.ray.impact);
				for (const effect_layer& layer : def.ray.beam.layers)
				{
					if (layer.stretch_length_px <= 0.0)
					{
						log::warning("spell '{}' ray beam '{}' authors no length_px - it cannot be stretched and "
						             "draws nothing",
						             def.id, layer.effect);
					}
				}
			}
			if (record.contains("projectile"))
			{
				def.projectile = parse_group(record.at("projectile"), true);
			}
			if (record.contains("impact"))
			{
				def.impact = parse_group(record.at("impact"), false);
			}
			out.list.push_back(spell_entry{def.id});
			out.defs.emplace(def.id, std::move(def));
		}
		log::info("spells: loaded {} spell(s) from {}", out.list.size(), manifest_path);
		return !out.list.empty();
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
		for (const auto* defs : {&m_defs, &m_splash_looks})
		{
			for (const auto& [id, def] : *defs)
			{
				preload_group(def.projectile);
				preload_group(def.impact);
				for (const layer_group* ray_group : {&def.ray.crown, &def.ray.beam, &def.ray.contact, &def.ray.impact})
				{
					preload_group(*ray_group);
				}
			}
		}
	}

	double spell_player::layer_total_seconds(const effect_layer& layer, double hold_override) const
	{
		if (layer.beam.enabled)
		{
			return beam_total_seconds(layer.beam); // a bolt lives for its own four phases, not a frame window
		}
		double total = 0.0;
		if (layer.plan.empty())
		{
			total = layer.frames * layer.frame_ms_resolved / units::milliseconds_per_second;
		}
		else
		{
			for (const playback_stage& stage : layer.plan)
			{
				// a ground field's hold is the wire's - substituted exactly as layer_frame_at does
				total += stage.repeat && hold_override >= 0.0 ? hold_override : stage.seconds;
			}
		}
		// the authored tail comes AFTER the window, and before the fall floor so a drop cannot swallow it
		total += layer.hold_last_seconds;
		// a falling impact lives at least as long as its drop
		return std::max(total, layer.fall_seconds);
	}

	double spell_player::flight_fraction(const live_fx& fx, double life)
	{
		if (fx.flight_seconds <= 0.0)
		{
			return 1.0; // nothing to be part-way through
		}
		return std::clamp(life / fx.flight_seconds, 0.0, 1.0);
	}

	double spell_player::instance_elevation(const live_fx& fx, double life) const
	{
		if (fx.layer == nullptr || fx.elevation <= 0.0)
		{
			return 0.0;
		}
		if (fx.layer->fall_seconds <= 0.0)
		{
			// no fall authored: a projectile's lift tapers away across its flight, an impact holds it
			return fx.is_projectile ? fx.elevation * (1.0 - flight_fraction(fx, life)) : fx.elevation;
		}
		if (life >= fx.layer->fall_seconds)
		{
			return 0.0; // landed, and it stays landed for whatever is left of its window
		}
		const double t = life > 0.0 ? life / fx.layer->fall_seconds : 0.0;
		// constant acceleration: a brief hang that turns into a plummet, as the 1999 shard fell
		return fx.elevation * (1.0 - t * t);
	}

	std::optional<int> spell_player::layer_frame_at(const effect_layer& layer, double life,
	                                                double hold_override) const
	{
		if (life < 0.0)
		{
			return std::nullopt; // not begun (its start_delay has not elapsed)
		}
		const double frame_ms = layer.frame_ms_resolved;
		if (layer.plan.empty())
		{
			const int step = static_cast<int>(life * units::milliseconds_per_second / frame_ms);
			if (step >= layer.frames)
			{
				// past the window, the last pose is still owed to a drop in the air or an authored tail
				// (measured from the window's end) - clamped, never cycled
				const double window_seconds = layer.frames * frame_ms / units::milliseconds_per_second;
				if (life < layer.fall_seconds || life < window_seconds + layer.hold_last_seconds)
				{
					return layer.frame_start + layer.frames - 1;
				}
				return std::nullopt; // finished - retired this frame by update
			}
			return layer.frame_start + step;
		}
		// walk the plan in order; `into` is how far this stage has got when we land inside one
		double into = life;
		for (const playback_stage& stage : layer.plan)
		{
			// the repeating stage runs for the wire's hold when a ground field supplied one
			const double seconds = stage.repeat && hold_override >= 0.0 ? hold_override : stage.seconds;
			if (into >= seconds)
			{
				into -= seconds;
				continue;
			}
			const int step = static_cast<int>(into * units::milliseconds_per_second / frame_ms);
			// a repeating stage cycles its window; a plain one runs it once (the clamp guards a rounding edge)
			const int offset = stage.repeat ? step % std::max(1, stage.frame_count)
			                                : std::min(step, stage.frame_count - 1);
			return stage.frame_start + offset;
		}
		// past the plan: `into` is now how far past the end, so it compares against the hold directly
		if (life < layer.fall_seconds || into < layer.hold_last_seconds)
		{
			const playback_stage& last = layer.plan.back();
			return last.frame_start + last.frame_count - 1;
		}
		return std::nullopt; // past the end of the plan
	}

	bool spell_player::repeating_cycle(const effect_layer& layer, double& stage_start, double& cycle) const
	{
		stage_start = 0.0;
		cycle = 0.0;
		for (const playback_stage& stage : layer.plan)
		{
			if (stage.repeat)
			{
				cycle = stage.frame_count * layer.frame_ms_resolved / units::milliseconds_per_second;
				return cycle > 0.0;
			}
			stage_start += stage.seconds;
		}
		return false;
	}

	double spell_player::burn_cycle_offset(const effect_layer& layer, double life) const
	{
		// measured against whichever layer drives the instance, so it survives an adoption
		double stage_start = 0.0;
		double cycle = 0.0;
		if (!repeating_cycle(layer, stage_start, cycle) || life <= stage_start)
		{
			return 0.0;
		}
		return std::fmod(life - stage_start, cycle);
	}

	double spell_player::round_up_to_cycles(double seconds, double cycle)
	{
		if (cycle <= 0.0)
		{
			return std::max(0.0, seconds);
		}
		return std::ceil(std::max(0.0, seconds) / cycle) * cycle;
	}

	spell_player::live_fx* spell_player::find_tile_instance(const effect_layer& layer, double world_x,
	                                                        double world_y)
	{
		const auto tile_of = [](double v) { return static_cast<int>(std::floor(v / tile_pixels)); };
		const int tile_x = tile_of(world_x);
		const int tile_y = tile_of(world_y);
		for (live_fx& fx : m_live)
		{
			// matched on the EFFECT, not the layer: what shares a tile is the fire, whichever spell laid it
			if (fx.is_projectile || fx.layer == nullptr || fx.layer->effect != layer.effect)
			{
				continue;
			}
			if (tile_of(fx.to_x + fx.off_x) != tile_x || tile_of(fx.to_y + fx.off_y) != tile_y)
			{
				continue;
			}
			return &fx;
		}
		return nullptr;
	}

	double spell_player::adopt_instance(live_fx& fx, const effect_layer& layer, int layer_order) const
	{
		// where the burning flame sits in its loop, measured against the layer that lit it
		const double life = fx.elapsed - fx.start_delay;
		const double was_into = life < 0.0 ? 0.0 : burn_cycle_offset(*fx.layer, life);
		// the tile's fire belongs to whoever placed it LAST: it takes that spell's duration, tint and order
		fx.layer = &layer;
		fx.layer_order = layer_order;
		fx.start_delay = 0.0; // it is already alight; its life restarts from now
		// resume at the SAME loop point - rewinding would replay the ignition, visibly shrinking and re-growing
		double stage_start = 0.0;
		double cycle = 0.0;
		if (!repeating_cycle(layer, stage_start, cycle))
		{
			fx.elapsed = 0.0; // no repeat: play it again from the top
			return 0.0;
		}
		const double phase = std::fmod(was_into, cycle);
		fx.elapsed = stage_start + phase;
		return phase;
	}

	bool spell_player::refresh_tile_instance(const effect_layer& layer, int layer_order, double world_x,
	                                         double world_y)
	{
		live_fx* burning = find_tile_instance(layer, world_x, world_y);
		if (burning == nullptr)
		{
			return false;
		}
		(void)adopt_instance(*burning, layer, layer_order);
		// a LOCAL cast hands back the authored plan: the adopted cell's wire hold and key belong to a hazard
		// that no longer owns this tile, and a later vanish must not cut this flame short
		burning->hold_override = no_hold_override;
		burning->field_cell_id = 0;
		burning->field_id = 0;
		return true;
	}

	void spell_player::ensure_beam_texture(renderer& target) const
	{
		if (m_beam_texture == nullptr)
		{
			m_beam_texture = make_bolt_strip(target);
		}
	}

	world_point spell_player::beam_point(const beam_end& end, const live_fx& fx)
	{
		// the target end carries the emitter offset, as every draw path does, so a patterned emitter fans its
		// bolts across the tiles; the caster end is the launch point, which a projectile never mutates
		const bool from_caster = end.anchor == cast_anchor::caster;
		return world_point{(from_caster ? fx.from_x : fx.to_x + fx.off_x) + end.offset_x,
		                   (from_caster ? fx.from_y : fx.to_y + fx.off_y) + end.offset_y};
	}

	double spell_player::beam_total_seconds(const beam_spec& spec)
	{
		return spec.flicker_seconds * spec.flashes + spec.surge_seconds + spec.hold_seconds
		       + spec.fade_seconds;
	}

	spell_player::beam_phase spell_player::beam_phase_at(const beam_spec& spec, double life)
	{
		beam_phase out;
		const double leader = spec.flicker_seconds * spec.flashes;
		if (life < 0.0 || life >= beam_total_seconds(spec))
		{
			return out;
		}
		out.alive = true;
		if (life < leader)
		{
			// groping downward: a fresh shape every flicker, dim, nothing lit yet
			out.alpha = spec.look.leader_alpha;
			out.shape_step = static_cast<int>(life / std::max(min_phase_seconds, spec.flicker_seconds));
			return out;
		}
		out.locked = true; // contact - the shape freezes for the rest of the strike
		const double after = life - leader;
		if (after < spec.surge_seconds)
		{
			// the return stroke climbs the channel; brightness rises with how much of it is lit
			out.lit_fraction = after / std::max(min_phase_seconds, spec.surge_seconds);
			out.alpha = spec.look.leader_alpha + (1.0 - spec.look.leader_alpha) * out.lit_fraction;
			return out;
		}
		out.lit_fraction = 1.0;
		const double held = after - spec.surge_seconds;
		if (held < spec.hold_seconds)
		{
			out.alpha = 1.0; // solid, at peak
			return out;
		}
		const double fading = (held - spec.hold_seconds) / std::max(min_phase_seconds, spec.fade_seconds);
		out.alpha = std::max(0.0, 1.0 - fading);
		return out;
	}

	// ONE BUILD PER FRAME, kept on the instance, so the light (declared before the draw) can follow it.
	void spell_player::rebuild_bolt_geometry(live_fx& fx, double life)
	{
		fx.bolt_path.clear();
		fx.bolt_forks.clear();
		if (fx.layer == nullptr || !fx.layer->beam.enabled)
		{
			return;
		}
		const beam_spec& spec = fx.layer->beam;
		const beam_phase phase = beam_phase_at(spec, life);
		if (!phase.alive)
		{
			return;
		}
		// the shape re-rolls each leader flicker, then LOCKS on contact for the surge, hold and fade
		const std::uint32_t shape_seed =
			fx.seed
			^ (phase.locked ? locked_shape_salt : static_cast<std::uint32_t>(phase.shape_step) * shape_step_hash);
		std::mt19937 rng(shape_seed);
		const world_point a = beam_point(spec.from, fx);
		const world_point b = beam_point(spec.to, fx);
		build_bolt_path(fx.bolt_path, a, b, spec.splits, spec.wander, spec.roughness, rng);
		if (fx.bolt_path.size() < min_fork_path_points)
		{
			return; // too short to hang a fork off
		}

		// forks peel off the channel and die short of the ground, from the SAME rng in the same order
		std::uniform_real_distribution<double> unit01(0.0, 1.0);
		for (int f = 0; f < std::clamp(spec.forks, 0, max_bolt_forks); ++f)
		{
			const std::size_t at = static_cast<std::size_t>(unit01(rng) * (fx.bolt_path.size() - bolt_path_endpoints)) + 1;
			const world_point root = fx.bolt_path[at];
			// head off at an angle, covering a fraction of the remaining drop
			const double remain_x = b.x - root.x;
			const double remain_y = b.y - root.y;
			const double spread = (unit01(rng) * 2.0 - 1.0) * fork_spread;
			const world_point tip{root.x + remain_x * fork_reach + spread, root.y + remain_y * fork_reach};
			std::vector<world_point> branch;
			build_bolt_path(branch, root, tip, spec.splits - fork_split_reduction, spec.wander * fork_wander_scale,
			                spec.roughness, rng);
			fx.bolt_forks.push_back(std::move(branch));
		}
	}

	void spell_player::draw_beam(const live_fx& fx, renderer& target, const camera& view, double life) const
	{
		const beam_spec& spec = fx.layer->beam;
		const beam_phase phase = beam_phase_at(spec, life);
		if (!phase.alive || phase.alpha <= 0.0 || fx.bolt_path.empty())
		{
			return;
		}
		ensure_beam_texture(target);
		if (m_beam_texture == nullptr)
		{
			return;
		}
		draw_bolt_path(target, *m_beam_texture, view, fx.bolt_path, spec.look, phase.alpha, phase.lit_fraction);
		for (const std::vector<world_point>& branch : fx.bolt_forks)
		{
			draw_bolt_path(target, *m_beam_texture, view, branch, spec.look, phase.alpha * fork_alpha,
			               phase.lit_fraction);
		}
	}

	double spell_player::cast_length(std::string_view spell_id) const
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			return 0.0;
		}
		// an authored cast time wins outright (0 = free to move); a branch, since value_or's eager argument
		// would run the whole layer walk for nothing
		if (it->second.cast_seconds)
		{
			return *it->second.cast_seconds;
		}
		return jitter_total_span(it->second);
	}

	int spell_player::projectile_frame(const effect_layer& layer, int dir, double life) const
	{
		const int per_dir = m_effects.frames_per_direction(layer.effect);
		// a plain layer animates its own window, so an overlay riding the missile does not freeze on frame 0
		const int window = per_dir > 0 ? per_dir : std::max(1, layer.frames);
		const int base = per_dir > 0 ? dir * per_dir : layer.frame_start;
		int step = static_cast<int>(life * units::milliseconds_per_second / layer.frame_ms_resolved);
		if (!layer.repeat)
		{
			step = std::min(step, window - 1); // play once then hold the last frame
		}
		return base + step % window;
	}

	std::vector<const spell_player::effect_layer*> spell_player::all_layers(const layer_group& group)
	{
		std::vector<const effect_layer*> all;
		all.reserve(group.layers.size());
		for (const effect_layer& l : group.layers)
		{
			all.push_back(&l);
		}
		return all;
	}

	std::vector<const spell_player::effect_layer*> spell_player::active_layers(const layer_group& group,
	                                                                          int cast_pick) const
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
			return all_layers(group);
		}
	}

	bool spell_player::layer_spawns(const effect_layer& layer)
	{
		return !layer.effect.empty() || layer.beam.enabled;
	}

	bool spell_player::travels_from_caster(const spell_def& def)
	{
		for (const effect_layer& layer : def.projectile.layers)
		{
			if (layer_spawns(layer) && layer.spawn_from == cast_anchor::caster)
			{
				return true; // something leaves the caster's hand, so there is a flight to fit to a deadline
			}
		}
		return false;
	}

	double spell_player::shot_flight_seconds(const spell_def& def, double distance)
	{
		return std::max(min_flight_seconds, distance / (def.speed_tiles * tile_pixels));
	}

	double spell_player::airborne_seconds(std::span<const effect_layer* const> flying, double shot_flight)
	{
		// NOTHING IN THE AIR, NOTHING TO WAIT FOR (spells.md 4.51); a falling shot arrives when it LANDS
		double arrival = flying.empty() ? 0.0 : shot_flight;
		for (const effect_layer* layer : flying)
		{
			arrival = std::max(arrival, layer->fall_seconds);
		}
		return arrival;
	}

	int spell_player::layer_instance_count(const effect_layer& layer, bool server_owns_footprint)
	{
		// one per anchor, or per TILE of a pattern, so a pattern covers itself without restating its length
		const std::size_t anchors = std::max<std::size_t>(1, layer.position.offsets.size());
		if (server_owns_footprint && layer_states_footprint(layer))
		{
			// the count belongs to the pattern: kept without it, the whole run would stack on one point (a
			// strobe, not a wave). The pixel anchors survive.
			return std::min(static_cast<int>(anchors), max_emitter_instances);
		}
		const int pattern = static_cast<int>(std::max(anchors, layer.position.tiles.size()));
		return std::min(layer.position.count > 0 ? layer.position.count : pattern, max_emitter_instances);
	}

	void spell_player::tile_step_offset(const std::pair<int, int>& step, hb::shared::game::direction dir,
	                                    bool facing_space, double& off_x, double& off_y)
	{
		int tile_dx = step.first;
		int tile_dy = step.second;
		if (facing_space)
		{
			// a = forward, b = right, where right is two enum steps on - which reproduces the 1999 wall table
			using hb::shared::game::direction;
			const auto quarter_turn = static_cast<direction>(
				(static_cast<int>(dir) + facing_quarter_turn_steps)
				% static_cast<int>(hb::shared::game::direction_count));
			const hb::shared::game::tile_delta forward = hb::shared::game::direction_delta(dir);
			const hb::shared::game::tile_delta right = hb::shared::game::direction_delta(quarter_turn);
			tile_dx = step.first * forward.dx + step.second * right.dx;
			tile_dy = step.first * forward.dy + step.second * right.dy;
		}
		off_x = tile_dx * tile_pixels;
		off_y = tile_dy * tile_pixels;
	}

	void spell_player::spawn_layer_instances(const effect_layer& layer, int layer_order, bool is_projectile,
	                                         hb::shared::game::direction dir, double from_x, double from_y,
	                                         double to_x, double to_y, double flight, double start_delay,
	                                         double cast_launch_height, std::string_view sound_on_first,
	                                         bool server_owns_footprint, std::uint64_t cast_key)
	{
		if (!layer_spawns(layer))
		{
			return; // an empty layer is a no-op (an absent projectile is just a travel timer for the impact)
		}
		const double radius = layer.position.scatter.enabled ? m_effects.sprite_radius(layer.effect) : 0.0;
		const std::size_t anchors = std::max<std::size_t>(1, layer.position.offsets.size());
		// the tile-space placement, resolved once so the emitter can never be half-suppressed
		const bool replay_pattern = !server_owns_footprint;
		static const std::vector<std::pair<int, int>> no_tiles;
		const std::vector<std::pair<int, int>>& tiles = replay_pattern ? layer.position.tiles : no_tiles;
		const bool run_along_path = layer.position.along_path && replay_pattern;
		const int instances = layer_instance_count(layer, server_owns_footprint);
		// a path run's geometry is the same for every instance it lays
		double run_unit_x = 0.0;
		double run_unit_y = 0.0;
		double run_start = 0.0;
		double run_span = 0.0;
		if (run_along_path)
		{
			double path_x = to_x - from_x;
			double path_y = to_y - from_y;
			double length = std::hypot(path_x, path_y);
			if (length <= 0.0)
			{
				// cast at their own feet: no line to run along, so it runs one step the way they face
				tile_step_offset({1, 0}, dir, true, path_x, path_y);
				length = std::hypot(path_x, path_y);
			}
			if (length > 0.0)
			{
				// hold the first instance clear of the caster, unless they aimed inside the standoff
				const double standoff = layer.position.start_tiles * tile_pixels;
				run_start = standoff < length ? standoff : 0.0;
				run_span = std::max(length - run_start, min_path_run_tiles * tile_pixels);
				run_unit_x = path_x / length;
				run_unit_y = path_y / length;
			}
		}
		for (int k = 0; k < instances; ++k)
		{
			const std::pair<double, double>& anchor = layer.position.offsets[static_cast<std::size_t>(k) % anchors];
			double off_x = anchor.first;
			double off_y = anchor.second;
			if (run_along_path)
			{
				// step k of the run, as an offset from the TARGET
				const double t = instances > 1 ? static_cast<double>(k) / (instances - 1) : 1.0;
				const double along = run_start + run_span * t;
				off_x += from_x + run_unit_x * along - to_x;
				off_y += from_y + run_unit_y * along - to_y;
			}
			else if (!tiles.empty())
			{
				// walk the authored pattern in order, so the covered tiles are identical on every cast
				const std::pair<int, int>& step = tiles[static_cast<std::size_t>(k) % tiles.size()];
				double tile_x = 0.0;
				double tile_y = 0.0;
				tile_step_offset(step, dir, layer.position.facing_space, tile_x, tile_y);
				off_x += tile_x;
				off_y += tile_y;
			}
			if (layer.position.scatter.enabled && radius > 0.0)
			{
				// the authored fractions are of the effect's OWN sprite radius, so a spread scales with it
				double scatter_x = 0.0;
				double scatter_y = 0.0;
				ground_ring_offset(m_rng, layer.position.scatter.min_fraction * radius,
				                   layer.position.scatter.max_fraction * radius, scatter_x, scatter_y);
				off_x += scatter_x;
				off_y += scatter_y;
			}
			// a sustained ground effect is one per tile: top the burning one up rather than laying a second
			if (layer.one_per_tile && !is_projectile
			    && refresh_tile_instance(layer, layer_order, to_x + off_x, to_y + off_y))
			{
				continue;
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
			// a projectile lifts by its spawn_height (or the cast default) and tapers; an impact holds its lift
			fx.elevation = layer.spawn_height > 0.0 ? layer.spawn_height
			                                        : (is_projectile ? cast_launch_height : 0.0);
			fx.flight_seconds = flight;
			fx.layer_order = layer_order; // the world pass's tie-break for co-located layers
			fx.seed = m_rng();            // this instance's own bolt shape
			// this layer's emitter jitter staggers ITS OWN instances only - an impact meant to trail its
			// missile must author a matching EVEN jitter itself
			fx.start_delay = start_delay + layer.position.jitter.delay_of(k, m_rng);
			fx.elapsed = 0.0;
			// ONE impact sound per shot, on the first instance: an emitter's dozen instances are one event
			if (k == 0)
			{
				fx.impact_sound = std::string{sound_on_first};
			}
			fx.cast_key = cast_key;
			m_live.push_back(fx);
		}
	}

	void spell_player::warn_unknown_display_id(std::string_view spell_id) const
	{
		// the EMPTY id is deliberate (hb_world seeds display_id '' for art-less casts) and stays silent
		if (spell_id.empty())
		{
			return;
		}
		if (!m_warned_unknown_ids.insert(std::string(spell_id)).second)
		{
			return; // already reported - one line per id, not one per cast
		}
		hb::log::warning(
			"spell display id '{}' is not in data/spells.json - this cast draws nothing. The server's "
			"spells.display_id and the client display catalog have drifted; the spell still resolves and "
			"still deals its damage, it is only invisible.",
			spell_id);
	}

	void spell_player::cast(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                        double from_y, double to_x, double to_y, double launch_height)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return;
		}
		// a LOCAL cast starts now, composes its own picks and states no footprint: spells.json is the whole
		// specification
		const std::uint64_t cast_key = m_next_local_cast_key++;
		const ray_spec& ray = it->second.ray;
		if (ray.enabled)
		{
			// no beats locally: the ray takes the authored pace by Chebyshev reach, as the server ramps its own
			const double reach_tiles =
				std::max(std::abs(to_x - from_x), std::abs(to_y - from_y)) / static_cast<double>(tile_pixels);
			cast_ray(spell_id, from_x, from_y, to_x, to_y, reach_tiles * ray.seconds_per_tile, cast_key);
		}
		play_volley(it->second, it->first, spell_id, dir, from_x, from_y, to_x, to_y, launch_height, 0.0,
		            volley_variant_compose, false, !ray.enabled, 0.0, 0.0, cast_key);
	}

	void spell_player::cast_volley_beat(std::string_view spell_id, hb::shared::game::direction dir,
	                                    double from_x, double from_y, double to_x, double to_y,
	                                    double launch_height, double delay_seconds, int variant,
	                                    bool play_launch_sound, double block_width_tiles,
	                                    double block_height_tiles, std::uint32_t cast_id)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return;
		}
		play_volley(it->second, it->first, spell_id, dir, from_x, from_y, to_x, to_y, launch_height,
		            std::max(0.0, delay_seconds), variant, true, play_launch_sound, block_width_tiles,
		            block_height_tiles, cast_id);
	}

	void spell_player::play_volley(const spell_def& def, const std::string& journal_id,
	                               std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                               double from_y, double to_x, double to_y, double launch_height,
	                               double base_delay, int variant, bool delay_is_arrival,
	                               bool play_launch_sound, double block_width_tiles,
	                               double block_height_tiles, std::uint64_t cast_key)
	{
		// The art says WHETHER a spell scatters, the server's row says how far (spells.md 4.33). A spell with
		// no spread (one meteor, one gust) is left on the aimed tile.
		const spread_spec spread =
			def.spread.enabled ? with_stated_footprint(def.spread, block_width_tiles, block_height_tiles)
			                   : def.spread;
#ifdef DEF_CLAUDE_TESTING
		// one event for the whole cast, at the caster - a volley is one throw, not one per shot
		journal_record(journal_channel::visual_effect, "spell_start", [&](journal_fields& fields)
		{
			fields.add("id", journal_id)
				.add("from_x", from_x)
				.add("from_y", from_y)
				.add("to_x", to_x)
				.add("to_y", to_y)
				.add("shots", def.count)
				.add("area_w", spread.width_tiles)
				.add("area_h", spread.height_tiles)
				.add("arrival", delay_is_arrival);
		});
#else
		(void)journal_id;
#endif
		// `launch` sounds ONCE per cast at the caster; a spell voiced per shot binds `shot_launch` instead,
		// and the impact rides the instances until its burst begins (spells.md 4.82)
		if (play_launch_sound)
		{
			emit_sound(sound_bindings::spell_launch(spell_id), from_x, from_y);
		}
		const std::string_view impact_sound = sound_bindings::spell_impact(spell_id);
		const std::string_view shot_launch_sound = sound_bindings::spell_shot_launch(spell_id);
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
		// a beat's NAMED variant overrides the pick; compose (and a 0) composes it here, as the dev page does
		const bool named_variant = variant != volley_variant_compose && variant != 0;
		const int proj_pick = named_variant ? variant : cast_pick(def.projectile);
		const int impact_pick = named_variant ? variant : cast_pick(def.impact);
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		// a path spread's band is the same for every shot, so it resolves once
		const double band = spread.path_width_tiles * tile_pixels;
		const double path_x = to_x - from_x;
		const double path_y = to_y - from_y;
		const double path_length = std::hypot(path_x, path_y);
		// the band stands off the caster's tile unless aimed inside the risk radius, and always spans at least
		// its own width
		const double band_near =
			path_length > self_risk_radius_tiles * tile_pixels ? self_standoff_tiles * tile_pixels : 0.0;
		const double band_far = std::max(path_length, band_near + band);
		const double band_unit_x = path_length > 0.0 ? path_x / path_length : 0.0;
		const double band_unit_y = path_length > 0.0 ? path_y / path_length : 0.0;
		// A FALLING volley on an arrival is held back to one fall, so spawn_shot's clamp to "now" never
		// flattens its jitter rhythm into one landing (the shots still land base + jitter).
		const double arrival_floor =
			delay_is_arrival && !travels_from_caster(def)
				? airborne_seconds(all_layers(def.projectile), shot_flight_seconds(def, path_length))
				: 0.0;
		const double volley_arrival = std::max(base_delay, arrival_floor);
		for (int i = 0; i < def.count; ++i)
		{
			// a spread volley aims each shot at its OWN ground point; a plain spell keeps the aim point
			double shot_to_x = to_x;
			double shot_to_y = to_y;
			if (spread.enabled)
			{
				if (!spread.tiles.empty())
				{
					// deterministic: shot k lands on entry k, resolved against the CAST direction so a fan
					// stays a fan
					const std::pair<int, int>& step =
						spread.tiles[static_cast<std::size_t>(i) % spread.tiles.size()];
					double tile_x = 0.0;
					double tile_y = 0.0;
					tile_step_offset(step, dir, spread.facing_space, tile_x, tile_y);
					shot_to_x += tile_x;
					shot_to_y += tile_y;
				}
				else if (spread.path_width_tiles > 0.0)
				{
					if (path_length <= 0.0)
					{
						// aimed at their own feet: no line to run along, so the patch becomes a disk
						double disk_x = 0.0;
						double disk_y = 0.0;
						ground_ring_offset(m_rng, 0.0, 0.5 * band, disk_x, disk_y);
						shot_to_x = from_x + disk_x;
						shot_to_y = from_y + disk_y;
					}
					else
					{
						// a point along the cast line, pushed sideways along the path's own perpendicular
						const double along = band_near + unit(m_rng) * (band_far - band_near);
						const double offset = (unit(m_rng) * 2.0 - 1.0) * 0.5 * band;
						shot_to_x = from_x + band_unit_x * along - band_unit_y * offset;
						shot_to_y = from_y + band_unit_y * along + band_unit_x * offset * ground_ellipse_squash;
					}
				}
				else if (spread.width_tiles > 0.0 && spread.height_tiles > 0.0)
				{
					// ONE reading of width x height, shared with the climax - which is also what lets a stated
					// footprint (with_stated_footprint) place both by one piece of code
					double rect_x = 0.0;
					double rect_y = 0.0;
					cluster_offset(spread, i, dir, rect_x, rect_y);
					shot_to_x += rect_x;
					shot_to_y += rect_y;
				}
				else if (spread.radius_tiles > 0.0)
				{
					double disk_x = 0.0;
					double disk_y = 0.0;
					ground_ring_offset(m_rng, 0.0, spread.radius_tiles * tile_pixels, disk_x, disk_y);
					shot_to_x += disk_x;
					shot_to_y += disk_y;
				}
			}
#ifdef DEF_CLAUDE_TESTING
			// where each shot lands, in tiles from the beat's tile: a falling shot spawns far above its
			// impact, so a screenshot cannot measure the footprint
			journal_record(journal_channel::visual_effect, "spell_shot", [&](journal_fields& fields)
			{
				fields.add("id", journal_id)
					.add("shot", i)
					.add("dx_tiles", (shot_to_x - to_x) / tile_pixels)
					.add("dy_tiles", (shot_to_y - to_y) / tile_pixels);
			});
#endif
			// base_delay is 0 locally; on the wire it is the ARRIVAL and the jitter rides on top (spells.md 4.44)
			spawn_shot(def, i, dir, from_x, from_y, shot_to_x, shot_to_y, spread.enabled,
			           volley_arrival + def.jitter.delay_of(i, m_rng), launch_height, proj_pick, impact_pick,
			           impact_sound, shot_launch_sound, cast_key, delay_is_arrival);
		}
	}

	std::vector<double> spell_player::beat_delays(std::string_view spell_id,
	                                              const std::vector<int>& offsets_ms) const
	{
		std::vector<double> delays(offsets_ms.size(), 0.0);
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end() || offsets_ms.empty())
		{
			return delays; // unknown display id, or nothing to time - every beat plays at the resolve
		}
		const spell_def& def = it->second;
		if (travels_from_caster(def))
		{
			// THE SERVER'S DEADLINE, UNTOUCHED: spawn_shot fits the flight to it, so no scale and no dither
			// (spells.md 4.44)
			for (std::size_t index = 0; index < offsets_ms.size(); ++index)
			{
				delays[index] = std::max(0.0, offsets_ms[index] / units::milliseconds_per_second);
			}
			return delays;
		}
		const auto [low, high] = std::minmax_element(offsets_ms.begin(), offsets_ms.end());
		const double wire_span = (*high - *low) / units::milliseconds_per_second;
		// NON-TRAVELLING ONLY: the storm takes the authored volley's span, not the wire's footprint-sized
		// one. Compress only, scale only - no shift but the fall floor below - so every spacing survives.
		const double authored_span = def.jitter.span(def.count);
		const double scale =
			authored_span > 0.0 && wire_span > authored_span ? authored_span / wire_span : 1.0;
		// a dither of one jitter step breaks a rank of simultaneous tiles without reordering the sweep
		const double dither = def.jitter.enabled ? (def.jitter.even ? def.jitter.step
		                                                            : def.jitter.max - def.jitter.min)
		                                         : 0.0;
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		for (std::size_t index = 0; index < offsets_ms.size(); ++index)
		{
			const double placed = offsets_ms[index] / units::milliseconds_per_second * scale;
			delays[index] = std::max(0.0, placed + unit(m_rng) * dither);
		}
		// A FALLING storm lands each beat on its delay only from one fall out (spawn_shot); an earlier set is
		// held back WHOLE by the shortfall, the one shift allowed, so its first beats do not land as one rank.
		const double fall_floor = airborne_seconds(all_layers(def.projectile), shot_flight_seconds(def, 0.0));
		const double earliest = *std::min_element(delays.begin(), delays.end());
		if (earliest < fall_floor)
		{
			for (double& delay : delays)
			{
				delay += fall_floor - earliest;
			}
		}
		return delays;
	}

	void spell_player::cast_beat(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                             double from_y, double to_x, double to_y, double launch_height,
	                             double delay_seconds, int variant, bool play_launch_sound, std::uint32_t cast_id)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return;
		}
		const spell_def& def = it->second;
		if (play_launch_sound)
		{
			// ONE `launch` voice per resolve (the caller marks the first beat); per-strike spells bind
			// `shot_launch` (spells.md 4.82)
			emit_sound(sound_bindings::spell_launch(spell_id), from_x, from_y);
		}
		// THE SERVER OWNS THE FOOTPRINT, spell level and layer level (user, 2026-09-08); the entry owns the
		// look, so a spread spell still scatters WITHIN the named tile rather than stamping a grid.
		double shot_to_x = to_x;
		double shot_to_y = to_y;
		if (def.spread.enabled)
		{
			std::uniform_real_distribution<double> centred(-0.5, 0.5);
			shot_to_x += centred(m_rng) * tile_pixels;
			shot_to_y += centred(m_rng) * tile_pixels;
		}
#ifdef DEF_CLAUDE_TESTING
		const std::size_t live_before = m_live.size();
#endif
		// `variant` maps onto the groups' cast pick; a `random` group still re-rolls per shot. The last two
		// arguments are the whole difference from cast(): an ARRIVAL, and the server's footprint.
		spawn_shot(def, 0, dir, from_x, from_y, shot_to_x, shot_to_y, true, std::max(0.0, delay_seconds),
		           launch_height, variant, variant, sound_bindings::spell_impact(spell_id),
		           sound_bindings::spell_shot_launch(spell_id), cast_id, true, true);
#ifdef DEF_CLAUDE_TESTING
		// ONE ROW PER BEAT, after the spawn so `instances` (the SPRITE count, beats x layers when right) is
		// counted; a one_per_tile top-up counts 0. dx/dy match spell_shot; arrival_ms is the deadline.
		journal_record(journal_channel::visual_effect, "cast_beat", [&](journal_fields& fields)
		{
			fields.add("id", it->first)
				.add("to_x", to_x)
				.add("to_y", to_y)
				.add("dx_tiles", (shot_to_x - to_x) / tile_pixels)
				.add("dy_tiles", (shot_to_y - to_y) / tile_pixels)
				.add("arrival_ms", delay_seconds * units::milliseconds_per_second)
				.add("variant", variant)
				.add("instances", static_cast<int>(m_live.size() - live_before));
		});
#endif
		// around the TILE the server named, not the in-tile scattered point the beat's shot took
		if (def.splash.enabled)
		{
			cast_splash(def, dir, from_x, from_y, to_x, to_y, launch_height, std::max(0.0, delay_seconds));
		}
	}

	void spell_player::cast_splash(const spell_def& def, hb::shared::game::direction dir, double from_x,
	                               double from_y, double tile_x, double tile_y, double launch_height,
	                               double beat_delay)
	{
		const auto look_it = m_splash_looks.find(def.id);
		if (look_it == m_splash_looks.end())
		{
			return;
		}
		const spell_def& look = look_it->second;
		// the beat's delay is its arrival; only a falling beat nearer than one fall lands later (spawn_shot)
		const double beat_distance = std::hypot(tile_x - from_x, tile_y - from_y);
		const double beat_lands =
			travels_from_caster(def)
				? beat_delay
				: std::max(beat_delay,
				           airborne_seconds(all_layers(def.projectile), shot_flight_seconds(def, beat_distance)));
		std::uniform_real_distribution<double> centred(-0.5, 0.5);
		const std::size_t first_splash_instance = m_live.size();
		int shot = 0;
		// `tiles` distinct neighbours, drawn afresh per beat
		std::array<std::size_t, neighbour_tile_count> order{};
		std::iota(order.begin(), order.end(), std::size_t{0});
		std::shuffle(order.begin(), order.end(), m_rng);
		for (int pick = 0; pick < def.splash.tiles; ++pick)
		{
			const std::pair<int, int>& step = neighbour_tile_steps[order[static_cast<std::size_t>(pick)]];
			for (int copy = 0; copy < def.splash.count; ++copy, ++shot)
			{
				// anywhere inside the neighbour tile, as a spread beat scatters inside its own
				const double to_x = tile_x + (step.first + centred(m_rng)) * tile_pixels;
				const double to_y = tile_y + (step.second + centred(m_rng)) * tile_pixels;
				// an ARRIVAL, so spawn_shot lands it then; no sound keys, and every instance is silenced below
				spawn_shot(look, shot, dir, from_x, from_y, to_x, to_y, true,
				           beat_lands + def.splash.jitter.delay_of(shot, m_rng), launch_height,
				           volley_variant_compose, volley_variant_compose, {}, {}, 0, true, true);
			}
		}
		for (std::size_t index = first_splash_instance; index < m_live.size(); ++index)
		{
			m_live[index].silent = true;
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "cast_splash", [&](journal_fields& fields)
		{
			fields.add("id", def.id)
				.add("shots", shot)
				.add("beat_lands_ms", beat_lands * units::milliseconds_per_second)
				.add("instances", static_cast<int>(m_live.size() - first_splash_instance));
		});
#endif
	}

	bool spell_player::has_end_burst(std::string_view spell_id) const
	{
		const auto it = m_defs.find(std::string(spell_id));
		return it != m_defs.end() && it->second.end_burst.enabled;
	}

	void spell_player::cluster_offset(const spread_spec& spread, int index, hb::shared::game::direction dir,
	                                  double& off_x, double& off_y)
	{
		off_x = 0.0;
		off_y = 0.0;
		if (!spread.enabled)
		{
			return; // no shape authored: every shot of the cluster lands on the aim point
		}
		if (!spread.tiles.empty())
		{
			// deterministic: shot k always lands on entry k, so the footprint is learnable
			const std::pair<int, int>& step = spread.tiles[static_cast<std::size_t>(index) % spread.tiles.size()];
			tile_step_offset(step, dir, spread.facing_space, off_x, off_y);
			return;
		}
		std::uniform_real_distribution<double> unit(0.0, 1.0);
		if (spread.width_tiles > 0.0 && spread.height_tiles > 0.0)
		{
			// A FOOTPRINT IN TILES: not floor-squashed, and on WORLD AXES like the resolver's own rectangle
			// (world_runtime::collect_outcome_tiles), so it never lies across its own damage on a diagonal.
			off_x = (unit(m_rng) * 2.0 - 1.0) * 0.5 * spread.width_tiles * tile_pixels;
			off_y = (unit(m_rng) * 2.0 - 1.0) * 0.5 * spread.height_tiles * tile_pixels;
			return;
		}
		if (spread.radius_tiles > 0.0)
		{
			ground_ring_offset(m_rng, 0.0, spread.radius_tiles * tile_pixels, off_x, off_y);
		}
	}

	spell_player::spread_spec spell_player::with_stated_footprint(const spread_spec& authored,
	                                                              double block_width_tiles,
	                                                              double block_height_tiles)
	{
		if (block_width_tiles <= 0.0 || block_height_tiles <= 0.0)
		{
			// no server row: the authored numbers ARE the specification (spells.md 4.33a)
			return authored;
		}
		spread_spec block = authored;
		block.enabled = true;
		block.tiles.clear();          // a stated size is a rectangle; it cannot also be a tile pattern
		block.path_width_tiles = 0.0; // ...nor a band, nor a disk - the shape is decided here
		block.radius_tiles = 0.0;
		block.width_tiles = block_width_tiles;
		block.height_tiles = block_height_tiles;
		return block;
	}

	void spell_player::cast_end_burst(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
	                                  double from_y, double to_x, double to_y, double launch_height,
	                                  double delay_seconds, double block_width_tiles, double block_height_tiles)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return;
		}
		if (!it->second.end_burst.enabled)
		{
			return; // no climax is the common, correct state - silent, unlike the unknown id above
		}
		const spell_def& def = it->second;
		// the SERVER'S size when stated (spells.md 4.33), through the same substitution as play_volley
		const spread_spec block =
			with_stated_footprint(def.end_burst.spread, block_width_tiles, block_height_tiles);
		const double start = std::max(0.0, delay_seconds);
		const std::string_view burst_launch_sound = sound_bindings::spell_burst_launch(spell_id);
		const std::size_t first_burst_instance = m_live.size();
		for (int shot = 0; shot < def.end_burst.count; ++shot)
		{
			double off_x = 0.0;
			double off_y = 0.0;
			cluster_offset(block, shot, dir, off_x, off_y);
			// NO impact voice and (below) no effect voice: every beat already sounded its landing (user,
			// 2026-09-10). A shot may still launch under its own key, burst_launch.
			spawn_shot(def, shot, dir, from_x, from_y, to_x + off_x, to_y + off_y, true,
			           start + def.end_burst.jitter.delay_of(shot, m_rng), launch_height, 0, 0, {},
			           burst_launch_sound, 0);
		}
		// silence the begin-edge voices of every instance this climax laid
		for (std::size_t index = first_burst_instance; index < m_live.size(); ++index)
		{
			m_live[index].silent = true;
		}
	}

	bool spell_player::has_ray(std::string_view spell_id) const
	{
		const auto it = m_defs.find(std::string(spell_id));
		return it != m_defs.end() && it->second.ray.enabled;
	}

	void spell_player::cast_ray(std::string_view spell_id, double from_x, double from_y, double to_x, double to_y,
	                            double arrival_seconds, std::uint64_t cast_key)
	{
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			warn_unknown_display_id(spell_id);
			return;
		}
		const ray_spec& ray = it->second.ray;
		if (!ray.enabled)
		{
			return;
		}
		emit_sound(sound_bindings::spell_launch(spell_id), from_x, from_y);
		const double arrival = std::max(0.0, arrival_seconds);
		// The server ramps a beat by CHEBYSHEV reach, so the contact keeps that clock: at start_tiles of the
		// reach it touches down, and it slides on to the aim to land with the zone.
		const double reach_tiles =
			std::max(std::abs(to_x - from_x), std::abs(to_y - from_y)) / static_cast<double>(tile_pixels);
		const double start_share = reach_tiles > ray.start_tiles ? ray.start_tiles / reach_tiles : 1.0;
		const double start_x = from_x + (to_x - from_x) * start_share;
		const double start_y = from_y + (to_y - from_y) * start_share;
		const double touch_down = arrival * start_share;
		const double travel = arrival - touch_down;
		// the contact reads the heading of the whole cast, never a per-beat re-aim that flips along a walk
		const int dir = static_cast<int>(hb::shared::game::direction_to(
			static_cast<int>(from_x), static_cast<int>(from_y), static_cast<int>(to_x), static_cast<int>(to_y)));
		// The repeating stage is held for what the distance needs, NOT rounded up to whole cycles as an authored
		// hold is (staged.md 10g): a whole cycle late would leave the contact sitting on the aim after the zone.
		const auto lead_in = [this](const effect_layer& layer)
		{
			double stage_start = 0.0;
			double cycle = 0.0;
			return repeating_cycle(layer, stage_start, cycle) ? stage_start : 0.0;
		};
		double beam_end = touch_down;
		for (const effect_layer& layer : ray.contact.layers)
		{
			const double hold = std::max(0.0, travel - lead_in(layer));
			spawn_ray_instance(layer, static_cast<int>(&layer - ray.contact.layers.data()), ray_part::contact, dir,
			                   start_x, start_y, to_x, to_y, travel, touch_down, hold, cast_key);
		}
		for (const effect_layer& layer : ray.beam.layers)
		{
			const double hold = std::max(0.0, travel + ray.linger_seconds - lead_in(layer));
			spawn_ray_instance(layer, static_cast<int>(&layer - ray.beam.layers.data()), ray_part::beam, dir, start_x,
			                   start_y, to_x, to_y, travel, touch_down, hold, cast_key);
			m_live.back().origin_x = from_x;
			m_live.back().origin_y = from_y;
			beam_end = std::max(beam_end, touch_down + layer_total_seconds(layer, hold));
		}
		// the crown hangs over the caster from the resolve and closes as the beam does
		for (const effect_layer& layer : ray.crown.layers)
		{
			const double hold = std::max(0.0, beam_end - layer_total_seconds(layer, 0.0));
			spawn_ray_instance(layer, static_cast<int>(&layer - ray.crown.layers.data()), ray_part::none, dir, from_x,
			                   from_y, from_x, from_y, 0.0, 0.0, hold, cast_key);
		}
		for (const effect_layer& layer : ray.impact.layers)
		{
			spawn_layer_instances(layer, static_cast<int>(&layer - ray.impact.layers.data()), false,
			                      static_cast<hb::shared::game::direction>(dir), from_x, from_y, to_x, to_y, 0.0,
			                      arrival, 0.0, {}, true, cast_key);
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "cast_ray", [&](journal_fields& fields)
		{
			fields.add("id", it->first)
				.add("reach_tiles", reach_tiles)
				.add("dir", dir)
				.add("touch_down_ms", touch_down * units::milliseconds_per_second)
				.add("arrival_ms", arrival * units::milliseconds_per_second)
				.add("beam_end_ms", beam_end * units::milliseconds_per_second);
		});
#endif
	}

	void spell_player::spawn_ray_instance(const effect_layer& layer, int layer_order, ray_part part, int dir,
	                                      double from_x, double from_y, double to_x, double to_y,
	                                      double travel_seconds, double start_delay, double hold,
	                                      std::uint64_t cast_key)
	{
		live_fx fx;
		fx.layer = &layer;
		fx.part = part;
		fx.dir = dir;
		fx.from_x = from_x;
		fx.from_y = from_y;
		fx.to_x = to_x;
		fx.to_y = to_y;
		fx.elevation = layer.spawn_height;
		fx.flight_seconds = travel_seconds;
		fx.start_delay = start_delay;
		fx.hold_override = layer.plan.empty() ? no_hold_override : hold;
		fx.layer_order = layer_order;
		fx.seed = m_rng();
		fx.cast_key = cast_key;
		m_live.push_back(fx);
	}

	world_point spell_player::ray_front(const live_fx& fx, double life)
	{
		const double t = flight_fraction(fx, life);
		return world_point{fx.from_x + (fx.to_x - fx.from_x) * t, fx.from_y + (fx.to_y - fx.from_y) * t};
	}

	void spell_player::rebuild_ray_path(live_fx& fx, double life) const
	{
		if (fx.part != ray_part::beam || fx.layer == nullptr || !instance_frame(fx, life))
		{
			return; // not a beam, not begun or finished: no channel to light
		}
		fx.bolt_path.clear();
		fx.bolt_path.push_back(world_point{fx.origin_x, fx.origin_y - fx.elevation});
		fx.bolt_path.push_back(ray_front(fx, life));
	}

	std::optional<int> spell_player::instance_frame(const live_fx& fx, double life) const
	{
		if (fx.is_projectile)
		{
			return projectile_frame(*fx.layer, fx.dir, life);
		}
		const std::optional<int> frame = layer_frame_at(*fx.layer, life, fx.hold_override);
		// a ray contact's plan names the first heading's frames; it plays the same span in its own heading's block
		if (frame && fx.part == ray_part::contact && fx.layer->frames_per_direction > 0)
		{
			return *frame + fx.dir * fx.layer->frames_per_direction;
		}
		return frame;
	}

	bool spell_player::has_field_cell(std::uint32_t cell_id) const
	{
		if (cell_id == 0)
		{
			return false; // 0 is the "not a field cell" marker on every other instance, not a key
		}
		return std::any_of(m_live.begin(), m_live.end(), field_cell_matcher(cell_id));
	}

	void spell_player::place_field_cell(std::uint32_t cell_id, std::uint32_t field_id,
	                                    std::string_view spell_id, double world_x, double world_y,
	                                    std::uint32_t age_ms, std::uint32_t remaining_ms)
	{
		if (cell_id == 0)
		{
			return; // 0 keys nothing; it is what every non-field instance carries
		}
		const auto it = m_defs.find(std::string(spell_id));
		if (it == m_defs.end())
		{
			return; // unknown display id - harmless no-op, exactly as an unknown cast is
		}
		if (has_field_cell(cell_id))
		{
			// a periodic re-send must not restart the fire or double its light
			log::debug("ground field cell {} already live - re-send ignored", cell_id);
			return;
		}
		const spell_def& def = it->second;
		// the wire's hold and age, clamped as an authored hold is: nonsense ends a fire early, never late
		const double age =
			std::clamp(static_cast<double>(age_ms), 0.0, max_stage_duration_ms) / units::milliseconds_per_second;
		const double remaining =
			std::clamp(static_cast<double>(remaining_ms), 0.0, max_stage_duration_ms) / units::milliseconds_per_second;
		const bool placed_now = age_ms == 0;
		// cells of this field already down: the jitter index that gives a placed wall its ignition ripple
		// (the server places in authored tile order, staged.md 10c)
		int placed_before = 0;
		if (field_id != 0)
		{
			placed_before = static_cast<int>(std::count_if(m_live.begin(), m_live.end(),
			                                               [field_id](const live_fx& fx)
			                                               { return fx.field_id == field_id; }));
		}
		// EVERY impact layer composes the cell, whatever the group's mode: a cell is not a shot, and every
		// observer must see the same wall
		int order = 0;
		int laid = 0;
		// the effect the placement's voice comes from - the first layer that laid something
		std::string_view voice_effect;
		// the fields whose tiles this cell took over by adoption; each is re-asked whether it still burns
		std::vector<std::uint32_t> adopted_from;
		for (const effect_layer& layer : def.impact.layers)
		{
			const int layer_order = order++;
			if (!layer_spawns(layer) || layer.beam.enabled)
			{
				continue; // a beam is a strike with no stage to hold, not a hazard on a tile
			}
			// the pixel anchor still nudges the art on its tile; the pattern keys are the server's here
			const std::pair<double, double> anchor =
				layer.position.offsets.empty() ? std::pair<double, double>{0.0, 0.0} : layer.position.offsets[0];
			double stage_start = 0.0;
			double cycle = 0.0;
			const bool holds = repeating_cycle(layer, stage_start, cycle);
			// placed now: the top of the opening stage; already burning: mid-loop (1999's bIsEvent, as a number)
			const double phase = holds && !placed_now ? std::fmod(age, cycle) : 0.0;
			// the hold from here, rounded up to whole cycles; nothing to hold keeps the authored plan
			const double hold = holds ? round_up_to_cycles(phase + remaining, cycle) : no_hold_override;
			live_fx* burning = layer.one_per_tile
				? find_tile_instance(layer, world_x + anchor.first, world_y + anchor.second)
				: nullptr;
			if (burning != nullptr)
			{
				// adopt the fire already there (staged.md 10a), sizing the hold from ITS loop phase
				const double resumed = adopt_instance(*burning, layer, layer_order);
				// the tile passes to THIS field, so the field it came from may have just lost its last cell
				if (burning->field_id != 0 && burning->field_id != field_id)
				{
					adopted_from.push_back(burning->field_id);
				}
				burning->field_cell_id = cell_id;
				burning->field_id = field_id;
				burning->hold_override = holds ? round_up_to_cycles(resumed + remaining, cycle) : no_hold_override;
				burning->silent = true;
				if (voice_effect.empty())
				{
					voice_effect = burning->layer->effect;
				}
				++laid;
				continue;
			}
			live_fx fx;
			fx.layer = &layer;
			fx.is_projectile = false;
			fx.dir = 0; // a cell has no facing: its facing-space pattern is the footprint not replayed here
			fx.from_x = world_x;
			fx.from_y = world_y;
			fx.to_x = world_x;
			fx.to_y = world_y;
			fx.off_x = anchor.first;
			fx.off_y = anchor.second;
			fx.elevation = layer.spawn_height;
			fx.flight_seconds = 0.0; // nothing travels: the server placed it where it is
			fx.layer_order = layer_order;
			fx.seed = m_rng();
			fx.field_cell_id = cell_id;
			fx.field_id = field_id;
			fx.hold_override = hold;
			// silent on the begin edge: the placement below sounds once for the whole field
			fx.silent = true;
			// a placed cell waits out its ripple (start_delay); a streamed one enters at its phase (elapsed)
			fx.start_delay = placed_now ? layer.position.jitter.delay_of(placed_before, m_rng) : 0.0;
			fx.elapsed = holds && !placed_now ? stage_start + phase : 0.0;
			if (voice_effect.empty())
			{
				voice_effect = layer.effect;
			}
			m_live.push_back(fx);
			++laid;
		}
		if (laid == 0)
		{
			log::warning("ground field cell {} of spell '{}' composed nothing - the spell authors no impact "
			             "layer a field can hold", cell_id, spell_id);
			return;
		}
		// ONE sound for the whole placement - a field's cast resolves with no beats, so nothing else voices it
		if (placed_now && placed_before == 0)
		{
			emit_sound(sound_bindings::spell_impact(spell_id), world_x, world_y);
			emit_sound(sound_bindings::effect_voice(voice_effect), world_x, world_y);
		}
		// the field's ONE loop starts with the first cell this client sees and follows the rest (spells.md 4.82)
		if (field_id != 0)
		{
			if (!m_field_loops.contains(field_id) && m_sound_hooks.start_loop)
			{
				const std::string_view loop_sound = sound_bindings::spell_field_loop(spell_id);
				if (!loop_sound.empty())
				{
					const sound_loop loop = m_sound_hooks.start_loop(loop_sound, world_x, world_y);
					if (loop != no_sound_loop)
					{
						m_field_loops.emplace(field_id, loop);
#ifdef DEF_CLAUDE_TESTING
						journal_record(journal_channel::audio_sound, "field_loop", [&](journal_fields& fields)
						{
							fields.add("action", "start")
								.add("field", field_id)
								.add("sound", loop_sound)
								.add("streamed_in", !placed_now);
						});
#endif
					}
				}
			}
			refresh_field_loop(field_id);
		}
		for (const std::uint32_t previous : adopted_from)
		{
			refresh_field_loop(previous);
		}
	}

	void spell_player::retire_field_cell(std::uint32_t cell_id, bool play_outro)
	{
		if (cell_id == 0)
		{
			return;
		}
		// the cell's field, read before the cell stops answering to its key, so its loop is re-asked after
		std::uint32_t field_id = 0;
		for (const live_fx& fx : m_live)
		{
			if (fx.field_cell_id == cell_id)
			{
				field_id = fx.field_id;
				break;
			}
		}
		if (!play_outro)
		{
			// it left our interest area, it did not die: drop it with no closing stage
			std::erase_if(m_live, field_cell_matcher(cell_id));
			refresh_field_loop(field_id);
			return;
		}
		for (live_fx& fx : m_live)
		{
			if (fx.field_cell_id != cell_id || fx.layer == nullptr)
			{
				continue;
			}
			// a dying sprite on its own clock now: it stops answering to the key
			fx.field_cell_id = 0;
			double stage_start = 0.0;
			double cycle = 0.0;
			if (!repeating_cycle(*fx.layer, stage_start, cycle))
			{
				continue; // nothing holds, so it is already playing straight out to its end
			}
			const double life = fx.elapsed - fx.start_delay;
			if (life <= stage_start)
			{
				fx.hold_override = 0.0; // still igniting: it goes straight from the opening stage to the last
				continue;
			}
			// cut at the top of the CURRENT loop, never mid-cycle - at most one cycle of extra, harmless burn
			const double into = life - stage_start;
			const double cut = round_up_to_cycles(into, cycle);
			if (fx.hold_override < 0.0 || cut < fx.hold_override)
			{
				fx.hold_override = cut;
			}
			// (a cell already past its repeating stage is dying and is left as it is)
		}
		refresh_field_loop(field_id);
	}

#ifdef DEF_CLAUDE_TESTING
	int spell_player::layer_stage_at(const effect_layer& layer, double life, double hold_override,
	                                 bool& repeating) const
	{
		repeating = false;
		if (layer.plan.empty() || life < 0.0)
		{
			return -1;
		}
		double into = life;
		int index = 0;
		for (const playback_stage& stage : layer.plan)
		{
			const double seconds = stage.repeat && hold_override >= 0.0 ? hold_override : stage.seconds;
			if (into >= seconds)
			{
				into -= seconds;
				++index;
				continue;
			}
			repeating = stage.repeat;
			return index;
		}
		return -1; // past the end of the plan
	}

	std::vector<spell_player::field_cell_report> spell_player::field_cells() const
	{
		std::vector<field_cell_report> out;
		for (const live_fx& fx : m_live)
		{
			if (fx.field_cell_id == 0 || fx.layer == nullptr)
			{
				continue;
			}
			const double life = fx.elapsed - fx.start_delay;
			field_cell_report row;
			row.cell_id = fx.field_cell_id;
			row.field_id = fx.field_id;
			row.effect = fx.layer->effect;
			row.tile_x = static_cast<int>(std::floor((fx.to_x + fx.off_x) / tile_pixels));
			row.tile_y = static_cast<int>(std::floor((fx.to_y + fx.off_y) / tile_pixels));
			// the SAME frame the draw picks, from the same walk
			row.frame = layer_frame_at(*fx.layer, life, fx.hold_override).value_or(-1);
			row.stage_index = layer_stage_at(*fx.layer, life, fx.hold_override, row.repeating);
			row.life_seconds = life;
			row.hold_seconds = fx.hold_override;
			out.push_back(std::move(row));
		}
		return out;
	}
#endif

	// shot_index is read only by the testing journal's shot_timing row, so a release build never uses it
	void spell_player::spawn_shot(const spell_def& def, [[maybe_unused]] int shot_index,
	                              hb::shared::game::direction dir, double from_x, double from_y,
	                              double shot_to_x, double shot_to_y, bool reaim, double delay, double launch_height, int proj_pick, int impact_pick,
	                              std::string_view impact_sound, std::string_view launch_sound,
	                              std::uint64_t cast_key, bool delay_is_arrival, bool server_owns_footprint)
	{
		// the flight re-timed for this shot's own distance, so missile speed stays constant
		const double shot_dist = std::hypot(shot_to_x - from_x, shot_to_y - from_y);
		double shot_flight = shot_flight_seconds(def, shot_dist);
		// AN ARRIVAL IS FILLED BY THE FLIGHT (spells.md 4.44): launch now and fly for exactly the offset, at
		// the server's speed, not speed_tiles. Only a shot that crosses the ground can; others start on it.
		const bool fit_flight_to_arrival = delay_is_arrival && travels_from_caster(def);
		if (fit_flight_to_arrival)
		{
			shot_flight = std::max(min_flight_seconds, delay);
		}
		const hb::shared::game::direction shot_dir =
			reaim ? hb::shared::game::direction_to(static_cast<int>(from_x), static_cast<int>(from_y),
			                                       static_cast<int>(shot_to_x), static_cast<int>(shot_to_y))
			      : dir;
		// pointers INTO the group, so the pointer offset is the authored index the world pass orders by
		const std::vector<const effect_layer*> flying = active_layers(def.projectile, proj_pick);
		// the fix the 500 speed_tiles idiom used to dodge in data: the wait is the flight or the fall
		const double arrival = airborne_seconds(flying, shot_flight);
		// ...and a shot that FALLS onto an arrival drops one fall early so it lands on it, never before now
		// (spells.md 4.44); a beat nearer than one fall lands one fall after the resolve
		double launch_delay = delay;
		if (fit_flight_to_arrival)
		{
			launch_delay = 0.0;
		}
		else if (delay_is_arrival)
		{
			launch_delay = std::max(0.0, delay - arrival);
		}
		// this shot's own launch, from the caster, as it leaves (spells.md 4.82)
		emit_sound_after(launch_sound, launch_delay, from_x, from_y);
		// A BEAM (in the impact group - a bolt strikes, it does not fly) arrives at contact, the end of its
		// leader (user: "the impact effect needs to happen during impact").
		double contact_seconds = 0.0;
		bool group_has_beam = false;
		for (const effect_layer* layer : active_layers(def.impact, impact_pick))
		{
			if (layer->beam.enabled)
			{
				contact_seconds = layer->beam.flicker_seconds * layer->beam.flashes;
				group_has_beam = true;
				break;
			}
		}
		// the burst waits for the LAST of its causes: contact alone only when nothing else is in the air
		double impact_wait = arrival;
		if (group_has_beam)
		{
			impact_wait = flying.empty() ? contact_seconds : std::max(contact_seconds, arrival);
		}
#ifdef DEF_CLAUDE_TESTING
		// A SHOT'S WHOLE TIMING IN ONE ROW: on a wire beat impact_at_ms must equal deadline_ms.
		// `deadline_ms`, not `arrival_ms`, which cast_beat already uses for the server's deadline.
		// THE CHECK: a beat at least one flight or fall out (`reachable`) must land on it (`on_deadline`).
		constexpr double timing_tolerance_seconds = 0.0005; // float rounding, not a miss
		const bool reachable = delay_is_arrival && delay >= arrival;
		const bool on_deadline = std::abs(launch_delay + arrival - delay) <= timing_tolerance_seconds;
		journal_record(journal_channel::visual_effect, "shot_timing", [&](journal_fields& fields)
		{
			fields.add("id", def.id)
				.add("shot", shot_index)
				.add("flying", static_cast<int>(flying.size()))
				.add("beat", delay_is_arrival)
				.add("deadline_ms", delay * units::milliseconds_per_second)
				.add("airborne_ms", arrival * units::milliseconds_per_second)
				.add("impact_at_ms", (launch_delay + impact_wait) * units::milliseconds_per_second)
				.add("reachable", reachable)
				.add("on_deadline", reachable && on_deadline);
		});
#endif
		for (const effect_layer* layer : flying)
		{
			const int order = static_cast<int>(layer - def.projectile.layers.data());
			// a layer that spawns over its landing point launches from THERE, not from the caster
			const bool overhead = layer->spawn_from == cast_anchor::target;
			spawn_layer_instances(*layer, order, true, shot_dir, overhead ? shot_to_x : from_x,
			                      overhead ? shot_to_y : from_y, shot_to_x, shot_to_y, arrival, launch_delay,
			                      launch_height, {}, server_owns_footprint);
		}
		// The impact voice rides the first layer that WAITS for its cause (not a beam, which is the cause),
		// picked from the same list the loop walks - a `random` group re-rolls per call (spells.md 4.82).
		const std::vector<const effect_layer*> impact_layers = active_layers(def.impact, impact_pick);
		const auto waits = std::find_if(impact_layers.begin(), impact_layers.end(), [](const effect_layer* layer)
		                                { return !layer->beam.enabled && layer_spawns(*layer); });
		const effect_layer* impact_voice_layer =
			waits != impact_layers.end() ? *waits : (impact_layers.empty() ? nullptr : impact_layers.front());
		for (const effect_layer* layer : impact_layers)
		{
			const int order = static_cast<int>(layer - def.impact.layers.data());
			// the bolt itself starts at once; only what it CAUSES waits for it
			const double layer_wait = layer->beam.enabled ? 0.0 : impact_wait;
			// NO impact carries a flight: the whole wait is the start delay, and a flight too charged it twice
			// (the light used to begin a whole flight late). One voice per shot, on impact_voice_layer.
			const std::string_view shot_sound = layer == impact_voice_layer ? impact_sound : std::string_view{};
			spawn_layer_instances(*layer, order, false, shot_dir, from_x, from_y, shot_to_x, shot_to_y, 0.0,
			                      launch_delay + layer_wait, launch_height, shot_sound,
			                      server_owns_footprint, cast_key);
		}
	}

	void spell_player::update(double step_seconds)
	{
		// the coincidence window's clock, and the landings that have aged out of it (emit_impact_sound)
		m_clock_seconds += step_seconds;
		std::erase_if(m_recent_impact_sounds, [this](const recent_impact_sound& recent)
		              { return m_clock_seconds - recent.at_seconds > coincident_impact_window_seconds; });
		// queued launches first, so a shot is heard leaving on the frame its begin edge lets it appear
		for (pending_sound& pending : m_pending_sounds)
		{
			pending.seconds_left -= step_seconds;
			if (pending.seconds_left <= 0.0)
			{
				emit_sound(pending.sound_id, pending.world_x, pending.world_y);
			}
		}
		std::erase_if(m_pending_sounds, [](const pending_sound& pending) { return pending.seconds_left <= 0.0; });
		for (live_fx& fx : m_live)
		{
			fx.elapsed += step_seconds;
			// A layer BEGINS here, not at cast, so an impact sounds with its burst - once, on the `begun` flag
			// (an edge test missed every instance spawned with no delay, spells.md 4.82).
			if (!fx.begun && fx.elapsed >= fx.start_delay)
			{
				fx.begun = true;
				if (!fx.silent)
				{
					double ground_x = 0.0;
					double ground_y = 0.0;
					instance_ground(fx, 0.0, ground_x, ground_y);
					emit_sound(sound_bindings::effect_voice(fx.layer->effect), ground_x, ground_y);
					if (!fx.is_projectile)
					{
						emit_impact_sound(fx, ground_x, ground_y);
					}
				}
			}
			// the bolt's channel, rebuilt before ANYTHING reads it (the light is declared before the draw)
			rebuild_bolt_geometry(fx, fx.elapsed - fx.start_delay);
			rebuild_ray_path(fx, fx.elapsed - fx.start_delay);
		}
		// a field cell can burn out on its own clock before any vanish names it, so re-ask the loops
		bool field_cell_expired = false;
		std::erase_if(m_live, [this, &field_cell_expired](const live_fx& fx)
		{
			bool finished = true;
			if (fx.layer != nullptr)
			{
				const double life = fx.elapsed - fx.start_delay;
				const double lifetime =
					fx.is_projectile ? fx.flight_seconds : layer_total_seconds(*fx.layer, fx.hold_override);
				finished = life >= lifetime;
			}
			if (finished && fx.field_cell_id != 0)
			{
				field_cell_expired = true;
			}
			return finished;
		});
		if (field_cell_expired)
		{
			std::vector<std::uint32_t> fields;
			fields.reserve(m_field_loops.size());
			for (const auto& entry : m_field_loops)
			{
				fields.push_back(entry.first);
			}
			for (const std::uint32_t field_id : fields)
			{
				refresh_field_loop(field_id);
			}
		}
	}

	void spell_player::clear()
	{
		m_live.clear();
		m_pending_sounds.clear();
		m_recent_impact_sounds.clear();
		if (m_sound_hooks.stop_loop)
		{
			for (const auto& entry : m_field_loops)
			{
				m_sound_hooks.stop_loop(entry.second);
			}
		}
		m_field_loops.clear();
	}

	void spell_player::emit_impact_sound(const live_fx& fx, double world_x, double world_y)
	{
		if (fx.impact_sound.empty())
		{
			return;
		}
		if (fx.cast_key != 0)
		{
			const auto landing = std::find_if(
				m_recent_impact_sounds.begin(), m_recent_impact_sounds.end(), [&](const recent_impact_sound& recent)
				{ return recent.cast_key == fx.cast_key && recent.sound_id == fx.impact_sound; });
			if (landing != m_recent_impact_sounds.end())
			{
				// the same landing to the ear: fold it, and CHAIN the window from here
				landing->at_seconds = m_clock_seconds;
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::audio_sound, "impact_folded", [&](journal_fields& fields)
				{
					fields.add("id", fx.impact_sound).add("cast", fx.cast_key);
				});
#endif
				return;
			}
			m_recent_impact_sounds.push_back(recent_impact_sound{fx.cast_key, fx.impact_sound, m_clock_seconds});
		}
		// a later landing sounds on its own, restarting the oldest copy at the cap as 1999 did
		emit_sound(fx.impact_sound, world_x, world_y, sound_overlap::restart_oldest_at_cap);
	}

	void spell_player::emit_sound_after(std::string_view sound_id, double delay_seconds, double world_x,
	                                    double world_y)
	{
		if (sound_id.empty())
		{
			return;
		}
		if (delay_seconds <= 0.0)
		{
			emit_sound(sound_id, world_x, world_y);
			return;
		}
		m_pending_sounds.push_back(pending_sound{delay_seconds, std::string{sound_id}, world_x, world_y});
	}

	void spell_player::refresh_field_loop(std::uint32_t field_id)
	{
		const auto found = m_field_loops.find(field_id);
		if (found == m_field_loops.end())
		{
			return; // this field never started one (it binds no loop, or the mixer had nothing to give)
		}
		double sum_x = 0.0;
		double sum_y = 0.0;
		int alight = 0;
		for (const live_fx& fx : m_live)
		{
			// a RETIRED cell dropped its key and is only a dying sprite now - its field no longer burns there
			if (fx.field_id == field_id && fx.field_cell_id != 0)
			{
				sum_x += fx.to_x;
				sum_y += fx.to_y;
				++alight;
			}
		}
		if (alight == 0)
		{
			if (m_sound_hooks.stop_loop)
			{
				m_sound_hooks.stop_loop(found->second);
			}
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::audio_sound, "field_loop", [&](journal_fields& fields)
			{
				fields.add("action", "stop").add("field", field_id);
			});
#endif
			m_field_loops.erase(found);
			return;
		}
		if (m_sound_hooks.move_loop)
		{
			m_sound_hooks.move_loop(found->second, sum_x / alight, sum_y / alight);
		}
	}

	int spell_player::world_sprite_order(std::size_t index) const
	{
		return m_live[index].layer_order;
	}

	void spell_player::instance_ground(const live_fx& fx, double life, double& ground_x, double& ground_y) const
	{
		if (fx.part != ray_part::none)
		{
			const world_point front = ray_front(fx, life);
			ground_x = front.x;
			ground_y = front.y;
			// a beam spans caster to contact: it sorts by whichever end is nearer the viewer, so the bodies it
			// passes over do not cover it
			if (fx.part == ray_part::beam && fx.origin_y > front.y)
			{
				ground_x = fx.origin_x;
				ground_y = fx.origin_y;
			}
			return;
		}
		if (fx.is_projectile && life < fx.flight_seconds)
		{
			// in flight: the emitter offset tapers out as it closes on the target. A `spawn_from: target`
			// layer launched from its landing point, so the same formula drops it straight (or slanted) down.
			const double t = flight_fraction(fx, life);
			ground_x = fx.from_x + (fx.to_x - fx.from_x) * t + fx.off_x * (1.0 - t);
			ground_y = fx.from_y + (fx.to_y - fx.from_y) * t + fx.off_y * (1.0 - t);
			return;
		}
		ground_x = fx.to_x + fx.off_x; // at the target (impact), arrived, or dropping straight onto it
		ground_y = fx.to_y + fx.off_y;
	}

	void spell_player::world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
	{
		const live_fx& fx = m_live[index];
		instance_ground(fx, fx.elapsed - fx.start_delay, world_x, world_y);
	}

	std::span<const world_point> spell_player::world_sprite_path(std::size_t index) const
	{
		return m_live[index].bolt_path;
	}

	bool spell_player::world_sprite_light(std::size_t index, light_emitter& out) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || !fx.layer->light_resolved.present)
		{
			return false;
		}
		const double life = fx.elapsed - fx.start_delay;
		// the whole wait is in start_delay, so this one test keeps a waiting impact dark
		if (life < 0.0)
		{
			return false; // queued behind an earlier volley shot, or waiting on its cause; nothing burns yet
		}
		// A PROCEDURAL BOLT emits from its authored colours as a PATH along the channel it drew
		// (.claude/design/effects/effect-light.md)
		if (fx.layer->beam.enabled)
		{
			if (fx.bolt_path.size() < bolt_path_endpoints)
			{
				return false; // no channel this frame (between flickers, or already dead)
			}
			// the bolt's own clock, as its geometry and draw use - a beam has no flight to wait out
			const double beam_life = life;
			// the light rides the strike's four phases and peaks on the RETURN STROKE (user)
			const auto& b = fx.layer->beam;
			const double leader_end = b.flicker_seconds * b.flashes;
			const double surge_end = leader_end + b.surge_seconds;
			const double hold_end = surge_end + b.hold_seconds;
			double fade = 0.0;
			if (beam_life < leader_end)
			{
				fade = b.look.leader_alpha; // the channel gropes downward, dim
			}
			else if (beam_life < surge_end && b.surge_seconds > 0.0)
			{
				// contact: the return stroke climbs the channel and everything it passes snaps to full
				fade = b.look.leader_alpha
				       + (1.0 - b.look.leader_alpha) * ((beam_life - leader_end) / b.surge_seconds);
			}
			else if (beam_life < hold_end)
			{
				fade = 1.0; // the solidified channel burning at peak
			}
			else if (b.fade_seconds > 0.0)
			{
				fade = std::clamp(1.0 - (beam_life - hold_end) / b.fade_seconds, 0.0, 1.0);
			}
			out = light_emitter{};
			// THE LIGHT IS THE CHANNEL (the caller reads bolt_path); the IMPACT anchors the depth row, the
			// shadow height and where the channel is brightest.
			out.world_x = fx.to_x + fx.off_x;
			out.world_y = fx.to_y + fx.off_y;
			out.height = std::max(min_beam_light_height, fx.elevation);
			out.depth_tile_y = static_cast<int>(std::floor(out.world_y / hb::shared::game::tile_pixels));
			out.depth_tile_x = static_cast<int>(std::floor(out.world_x / hb::shared::game::tile_pixels));
			// HALF-WIDTH of the lit channel (a line falls off sideways only), from the drawn width and bounded
			double channel_length = 0.0;
			for (std::size_t seg = 0; seg + 1 < fx.bolt_path.size(); ++seg)
			{
				channel_length += std::hypot(fx.bolt_path[seg + 1].x - fx.bolt_path[seg].x,
				                             fx.bolt_path[seg + 1].y - fx.bolt_path[seg].y);
			}
			// the floor matters most: a pool's radius and a ribbon's half-width are not one quantity
			out.radius = std::max(fx.layer->beam.look.glow_width * beam_light_width_gain, beam_min_channel_half_width);
			// but never wider than the run it lights, or a short fork becomes a blob bigger than its branch
			out.radius = std::min({out.radius, max_beam_light_width,
			                       std::max(channel_length * max_beam_light_width_per_length,
			                                beam_min_channel_half_width)});
			out.radius_y = out.radius;
			out.tint = fx.layer->beam.look.glow; // the channel's own glow colour, not the white-hot core
			// path_light carries the brightness (a bolt has no effects.json gain), clamped on the PRODUCT -
			// the only place the bound holds
			out.intensity = static_cast<float>(std::min(
				fade * fx.layer->beam.path_light * fx.layer->light_resolved.gain, max_beam_light_intensity));
			out.produces_shadows = fx.layer->light_resolved.produces_shadows;
			out.visible_source = false;
			// soft, like every other effect underlay - a defined rim is a lamp's idiom
			out.hard_edged = false;
			return out.intensity > 0.0f;
		}
		// the frame the draw picks decides the level, so light and art agree on how bright this moment is
		const std::optional<int> frame = instance_frame(fx, life);
		if (!frame)
		{
			return false; // its window is over; the sprite is gone and so is its light
		}
		if (fx.part == ray_part::beam)
		{
			// A RAY BEAM lights as a CHANNEL (the caller reads bolt_path), at its frame's own level, anchored on
			// the contact where it meets the ground
			if (fx.bolt_path.size() < bolt_path_endpoints)
			{
				return false;
			}
			const world_point front = ray_front(fx, life);
			if (!m_effects.light_emitter_for(fx.layer->effect, fx.layer->light_resolved, *frame, front.x, front.y,
			                                 0.0, out))
			{
				return false;
			}
			out.radius = ray_light_half_width;
			out.radius_y = ray_light_half_width;
			return true;
		}
		double ground_x = 0.0;
		double ground_y = 0.0;
		instance_ground(fx, life, ground_x, ground_y);
		// it lights from where it actually IS: its ground point plus whatever lift it still carries
		return m_effects.light_emitter_for(fx.layer->effect, fx.layer->light_resolved, *frame, ground_x,
		                                   ground_y, instance_elevation(fx, life), out);
	}

	bool spell_player::world_sprite_emits_light(std::size_t index) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || !fx.layer->light_resolved.present)
		{
			return false;
		}
		// a bolt has geometry instead of an effect id, and it lights
		return fx.layer->beam.enabled || !fx.layer->effect.empty();
	}

	void spell_player::draw_world_light(std::size_t index, renderer& target, const camera& view,
	                                    effect_player::light_tier tier) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr || !fx.layer->light_resolved.present)
		{
			return;
		}
		// A BEAM STOPS HERE in both tiers: its sprite path already carries the bolt into the light layer, so a
		// spill draw would double it, and it has no level curve for a core share.
		if (fx.layer->beam.enabled)
		{
			return;
		}
		if (fx.layer->effect.empty())
		{
			return; // a pure timing layer: no sheet, so no baked lightmap to blit
		}
		// A RAY BEAM is stretched art: an unstretched light map would light the wrong place, and its channel
		// already reaches the light layer as a path (world_sprite_light)
		if (fx.part == ray_part::beam)
		{
			return;
		}
		const double life = fx.elapsed - fx.start_delay;
		// not begun: an impact's whole wait is its start_delay
		if (life < 0.0)
		{
			return; // queued behind an earlier volley shot, or still waiting on what causes it
		}
		const std::optional<int> frame = instance_frame(fx, life);
		if (!frame)
		{
			return;
		}
		double ground_x = 0.0;
		double ground_y = 0.0;
		instance_ground(fx, life, ground_x, ground_y);
		const double elev = instance_elevation(fx, life);
		// the SAME point the sprite draws at, lift included, so the light lands on the art
		m_effects.draw_light_frame(fx.layer->effect, fx.layer->light_resolved, *frame, ground_x,
		                          ground_y - elev, target, view, tier);
	}

	void spell_player::draw_world_sprite(std::size_t index, renderer& target, const camera& view) const
	{
		const live_fx& fx = m_live[index];
		if (fx.layer == nullptr)
		{
			return;
		}
		const double life = fx.elapsed - fx.start_delay;
		if (life < 0.0)
		{
			return; // queued behind the flight / an earlier volley shot; not begun yet
		}
		if (fx.layer->beam.enabled)
		{
			draw_beam(fx, target, view, life); // a procedural bolt, not a sprite
			return;
		}
		if (fx.layer->effect.empty())
		{
			return;
		}
		const effect_layer& layer = *fx.layer;
		const effect_player::blend_mode blend = layer.blend.value_or(m_effects.default_blend(layer.effect));
		if (fx.is_projectile)
		{
			if (life >= fx.flight_seconds)
			{
				return; // arrived - the impact instances take over
			}
			double gx = 0.0;
			double gy = 0.0;
			instance_ground(fx, life, gx, gy);
			const double elev = instance_elevation(fx, life);
			m_effects.draw_frame(target, view, layer.effect, projectile_frame(layer, fx.dir, life), gx, gy - elev,
			                     blend, layer.tint);
		}
		else
		{
			const std::optional<int> frame = instance_frame(fx, life);
			if (!frame)
			{
				return; // burst finished (retired this frame by update)
			}
			if (fx.part == ray_part::beam)
			{
				// from the crown over the caster down to where the contact is now, stretched to span it
				const world_point front = ray_front(fx, life);
				m_effects.draw_frame_stretched(target, view, layer.effect, *frame, fx.origin_x,
				                               fx.origin_y - fx.elevation, front.x, front.y,
				                               layer.stretch_length_px, blend, layer.tint);
				return;
			}
			// the impact plays at its ground point plus emitter offset, lifted by its spawn_height (0 = ground)
			double ground_x = 0.0;
			double ground_y = 0.0;
			instance_ground(fx, life, ground_x, ground_y);
			m_effects.draw_frame(target, view, layer.effect, *frame, ground_x,
			                     ground_y - instance_elevation(fx, life), blend, layer.tint);
		}
	}

	bool spell_player::world_sprite_airborne_unlit(std::size_t index, airborne_body& out) const
	{
		const live_fx& fx = m_live[index];
		// a lit layer gets its light pool instead, and a beam is light; a ray beam spans two points, not one
		if (fx.layer == nullptr || fx.layer->effect.empty() || fx.part == ray_part::beam ||
		    world_sprite_emits_light(index))
		{
			return false;
		}
		const double life = fx.elapsed - fx.start_delay;
		if (life < 0.0)
		{
			return false; // not begun
		}
		if (fx.is_projectile ? life >= fx.flight_seconds : !instance_frame(fx, life))
		{
			return false; // landed, or its window is over
		}
		out.lift = instance_elevation(fx, life);
		if (out.lift <= 0.0)
		{
			return false; // on the ground: nothing hangs over it
		}
		instance_ground(fx, life, out.ground.x, out.ground.y);
		out.half_width = m_effects.sprite_radius(fx.layer->effect);
		return out.half_width > 0.0;
	}

	bool spell_player::world_sprite_casts_shadow(std::size_t index) const
	{
		const live_fx& fx = m_live[index];
		// draw_world_shadow's own first tests in its order (a beam names no effect and falls out, as in the
		// draw); only a sheet that failed to load is invisible to it.
		if (fx.layer == nullptr || fx.layer->effect.empty() || fx.part == ray_part::beam)
		{
			return false;
		}
		return m_effects.casts_shadow(fx.layer->effect);
	}

	void spell_player::draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                                     const shadow_projection& projection) const
	{
		const live_fx& fx = m_live[index];
		// a ray beam is stretched art: a one-point silhouette of it would be wrong, so it casts none
		if (fx.layer == nullptr || fx.layer->effect.empty() || fx.part == ray_part::beam)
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
			double gx = 0.0;
			double gy = 0.0;
			instance_ground(fx, life, gx, gy);
			m_effects.draw_effect_shadow(layer.effect, projectile_frame(layer, fx.dir, life), gx, gy,
			                             instance_elevation(fx, life), target, view, projection);
		}
		else
		{
			const std::optional<int> frame = instance_frame(fx, life);
			if (!frame)
			{
				return;
			}
			double ground_x = 0.0;
			double ground_y = 0.0;
			instance_ground(fx, life, ground_x, ground_y);
			m_effects.draw_effect_shadow(layer.effect, *frame, ground_x, ground_y, instance_elevation(fx, life), target,
			                             view, projection);
		}
	}

} // namespace hb::client
