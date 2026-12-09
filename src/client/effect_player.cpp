#include "effect_player.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "asset_archives.h"
#include "camera.h"
#include "light_source.h" // light_ground_iso_ratio + the lifted-pool rule a ground pool follows
#include "client_config.h"
#include "renderer.h"
#include "world_colors.h" // silhouette_black - an effect drop shadow's ink

#include "shared/game/tile_geometry.h" // tile_pixels
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	namespace units = hb::shared::units;

	// One effects.json `puff_trail` block, every value type-guarded and clamped: a bad number degrades the
	// puff and says which effect, it never escapes load().
	static puff_trail_spec parse_puff_trail(const std::string& id, const nlohmann::json& block)
	{
		puff_trail_spec spec;
		const auto number = [&](const char* key, double& out)
		{
			if (const auto found = block.find(key); found != block.end() && found->is_number())
			{
				out = found->get<double>();
			}
		};
		if (const auto found = block.find("size"); found != block.end() && found->is_string())
		{
			const std::string mode = found->get<std::string>();
			if (mode == "art")
			{
				spec.size = puff_trail_spec::size_mode::art;
			}
			else if (mode != "host")
			{
				log::warning("effect '{}' puff_trail size '{}' is not host or art - host used", id, mode);
			}
		}
		number("size_scale", spec.size_scale);
		number("rise_px", spec.rise_px);
		number("rise_host_share", spec.rise_host_share);
		number("scale_start", spec.scale_start);
		number("scale_end", spec.scale_end);
		if (const auto found = block.find("anchor"); found != block.end() && found->is_string())
		{
			const std::string mode = found->get<std::string>();
			if (mode == "feet")
			{
				spec.anchor = puff_trail_spec::anchor_mode::feet;
			}
			else if (mode != "centre")
			{
				log::warning("effect '{}' puff_trail anchor '{}' is not feet or centre - centre used", id, mode);
			}
		}
		if (const auto found = block.find("anchor_to"); found != block.end() && found->is_string())
		{
			const std::string mode = found->get<std::string>();
			if (mode == "tile")
			{
				spec.anchor_to = puff_trail_spec::anchor_to_mode::tile;
			}
			else if (mode != "position")
			{
				log::warning("effect '{}' puff_trail anchor_to '{}' is not position or tile - position used", id,
				             mode);
			}
		}
		spec.rise_px = std::clamp(spec.rise_px, 0.0, puff_trail_spec::max_rise_px);
		spec.rise_host_share = std::clamp(spec.rise_host_share, 0.0, puff_trail_spec::max_rise_host_share);
		spec.scale_start = std::clamp(spec.scale_start, 0.0, puff_trail_spec::max_size_scale);
		spec.scale_end = std::clamp(spec.scale_end, 0.0, puff_trail_spec::max_size_scale);
		number("fade_in_ms", spec.fade_in_ms);
		number("hold_ms", spec.hold_ms);
		number("fade_out_ms", spec.fade_out_ms);
		if (const auto found = block.find("spawn_ms"); found != block.end() && found->is_array() &&
		                                                found->size() >= 2 && (*found)[0].is_number() &&
		                                                (*found)[1].is_number())
		{
			spec.spawn_min_ms = (*found)[0].get<double>();
			spec.spawn_max_ms = (*found)[1].get<double>();
		}
		else if (found != block.end() && found->is_number())
		{
			spec.spawn_min_ms = found->get<double>();
			spec.spawn_max_ms = spec.spawn_min_ms;
		}
		if (const auto found = block.find("alpha"); found != block.end() && found->is_number())
		{
			spec.alpha = static_cast<std::uint8_t>(std::clamp(found->get<int>(), 0, static_cast<int>(puff_trail_spec::opaque)));
		}
		if (const auto found = block.find("tint");
		    found != block.end() && found->is_array() && found->size() >= effect_player::rgb_channel_count)
		{
			spec.tint = color{(*found)[0].get<std::uint8_t>(), (*found)[1].get<std::uint8_t>(),
			                  (*found)[2].get<std::uint8_t>(), effect_player::opaque_alpha};
		}
		if (const auto found = block.find("layer"); found != block.end() && found->is_string())
		{
			const std::string mode = found->get<std::string>();
			if (mode == "ground")
			{
				spec.layer = puff_trail_spec::layer_mode::ground;
			}
			else if (mode == "over")
			{
				spec.layer = puff_trail_spec::layer_mode::over;
			}
			else if (mode != "air")
			{
				log::warning("effect '{}' puff_trail layer '{}' is not ground, air or over - air used", id, mode);
			}
		}
		const double scale = std::clamp(spec.size_scale, 0.0, puff_trail_spec::max_size_scale);
		if (scale != spec.size_scale || scale <= 0.0)
		{
			log::warning("effect '{}' puff_trail size_scale {} is outside (0, {}] - clamped", id, spec.size_scale,
			             puff_trail_spec::max_size_scale);
			spec.size_scale = scale > 0.0 ? scale : puff_trail_spec{}.size_scale; // zero would draw nothing
		}
		return spec;
	}

	// One effects.json `flash` block (HB-0438): every key optional, type-guarded and clamped, defaults from flash_spec.
	static flash_spec parse_flash(const std::string& id, const nlohmann::json& block)
	{
		flash_spec spec;
		const auto number = [](const nlohmann::json& from, const char* key, double& out)
		{
			if (const auto found = from.find(key); found != from.end() && found->is_number())
			{
				out = std::max(0.0, found->get<double>());
			}
		};
		// true when the block names a fixed colour; omitted or "subject" leaves the subject's colour in charge
		const auto rgb = [](const nlohmann::json& from, color& out)
		{
			if (const auto found = from.find("tint");
			    found != from.end() && found->is_array() && found->size() >= effect_player::rgb_channel_count)
			{
				out = color{(*found)[0].get<std::uint8_t>(), (*found)[1].get<std::uint8_t>(),
				            (*found)[2].get<std::uint8_t>(), effect_player::opaque_alpha};
				return true;
			}
			return false;
		};
		number(block, "rise_ms", spec.rise_ms);
		number(block, "fade_ms", spec.fade_ms);
		if (const auto core = block.find("core"); core != block.end() && core->is_object())
		{
			rgb(*core, spec.core_tint);
			number(*core, "radius", spec.core_radius);
			number(*core, "growth", spec.core_growth);
			if (const auto passes = core->find("passes"); passes != core->end() && passes->is_number_integer())
			{
				spec.core_passes = std::clamp(passes->get<int>(), 0, flash_spec::max_core_passes);
			}
		}
		if (const auto bloom = block.find("bloom"); bloom != block.end() && bloom->is_object())
		{
			spec.bloom_subject_tint = !rgb(*bloom, spec.bloom_tint);
			number(*bloom, "night", spec.bloom_night);
			number(*bloom, "day_cap", spec.bloom_day_cap);
			number(*bloom, "radius", spec.bloom_radius);
			spec.bloom_night = std::min(spec.bloom_night, 1.0);
			spec.bloom_day_cap = std::min(spec.bloom_day_cap, 1.0);
		}
		if (const auto light = block.find("light"); light != block.end())
		{
			if (light->is_boolean())
			{
				spec.light = light->get<bool>();
			}
			else if (light->is_object())
			{
				spec.light_subject_tint = !rgb(*light, spec.light_tint);
				number(*light, "radius", spec.light_radius);
				number(*light, "intensity", spec.light_intensity);
				number(*light, "height", spec.light_height);
			}
		}
		if (spec.rise_ms + spec.fade_ms <= 0.0)
		{
			log::warning("effect '{}' flash has no rise and no fade - it never shows", id);
		}
		return spec;
	}

	std::string_view effect_player::binding(std::string_view role)
	{
		const auto found = m_bindings.find(std::string(role));
		if (found != m_bindings.end())
		{
			return found->second;
		}
		if (m_missing_bindings.emplace(role).second)
		{
			log::warning("effects: no binding for role '{}' - it draws nothing", role);
		}
		return {};
	}

	bool effect_player::load(asset_archives& archives)
	{
		const std::vector<std::uint8_t> bytes = archives.read_data(manifest_path);
		if (bytes.empty())
		{
			log::warning("effects: {} not found (no effects to preview)", manifest_path);
			return false;
		}
		nlohmann::json doc;
		try
		{
			// ignore_comments, as spells.json: one // in the hand-authored manifest would fail the WHOLE parse
			doc = client_config::parse_with_comments(bytes);
		}
		catch (const nlohmann::json::exception& error)
		{
			log::error("effects: cannot parse {}: {}", manifest_path, error.what());
			return false;
		}

		for (const nlohmann::json& record : doc.value("effects", nlohmann::json::array()))
		{
			effect_def def;
			const std::string id = record.value("id", std::string{});
			if (id.empty())
			{
				continue;
			}
			def.sheet = record.value("sheet", std::string{});
			def.frame_start = std::max(0, record.value("frame_start", 0));
			def.frame_count = std::max(1, record.value("frames", 1));
			def.frame_ms = std::max(min_frame_ms, record.value("frame_ms", default_frame_ms));
			def.frames_per_direction = std::max(0, record.value("frames_per_direction", 0));
			def.casts_shadow = record.value("shadow", false);
			if (const auto tint = record.find("tint");
			    tint != record.end() && tint->is_array() && tint->size() >= rgb_channel_count)
			{
				def.tint = color{(*tint)[0].get<std::uint8_t>(), (*tint)[1].get<std::uint8_t>(),
				                 (*tint)[2].get<std::uint8_t>(), opaque_alpha};
			}
			if (const auto opt = record.find("one_per_tile"); opt != record.end() && opt->is_boolean())
			{
				def.one_per_tile = opt->get<bool>();
			}
			// THE PUFF TRAIL: a display kind - a status naming this effect leaves fading puffs of its art.
			if (const auto trail = record.find("puff_trail"); trail != record.end() && trail->is_object())
			{
				def.puff_trail = parse_puff_trail(id, *trail);
			}
			// THE FLASH: an overexposed burst with no sheet (HB-0438), read by whoever names this effect.
			if (const auto flash = record.find("flash"); flash != record.end() && flash->is_object())
			{
				def.flash = parse_flash(id, *flash);
			}
			// THE LIGHT BLOCK (.claude/design/effects/effect-light.md): a bare threshold, an object, or false.
			if (const auto light = record.find("light"); light != record.end())
			{
				if (light->is_number())
				{
					def.light.present = true;
					def.light.threshold = light->get<double>();
				}
				else if (light->is_object())
				{
					def.light.present = true;
					if (const auto v = light->find("threshold"); v != light->end() && v->is_number())
					{
						def.light.threshold = v->get<double>();
					}
					if (const auto v = light->find("gain"); v != light->end() && v->is_number())
					{
						// Bounded at the parse (see effect_light::max_gain) and warned, naming the effect: a
						// value silently ignored gets typed again, larger.
						const double authored = v->get<double>();
						const double bounded = std::clamp(authored, 0.0, effect_light::max_gain);
						if (bounded != authored)
						{
							log::warning("effect '{}' authors a light gain of {} - clamped to {}", id, authored,
							             bounded);
						}
						def.light.gain = bounded;
					}
					if (const auto v = light->find("height"); v != light->end() && v->is_number())
					{
						def.light.height = v->get<double>();
					}
					if (const auto v = light->find("tint");
					    v != light->end() && v->is_array() && v->size() >= rgb_channel_count)
					{
						def.light.tint = color{(*v)[0].get<std::uint8_t>(), (*v)[1].get<std::uint8_t>(),
						                       (*v)[2].get<std::uint8_t>(), opaque_alpha};
					}
					// "casts_shadow" is the pre-rename spelling, still read so old data keeps working
					if (const auto v = light->find("produces_shadows"); v != light->end() && v->is_boolean())
					{
						def.light.produces_shadows = v->get<bool>();
					}
					else if (const auto old = light->find("casts_shadow");
					         old != light->end() && old->is_boolean())
					{
						def.light.produces_shadows = old->get<bool>();
					}
				}
				else if (light->is_boolean())
				{
					def.light.present = light->get<bool>();
				}
				if (def.light.present && (def.light.threshold <= 0.0 || def.light.threshold >= 1.0))
				{
					log::warning("effect '{}' light threshold {} is outside (0,1) - clamped", id,
					             def.light.threshold);
					def.light.threshold = std::clamp(def.light.threshold, min_light_threshold, max_light_threshold);
				}
			}
			// A THING THAT GLOWS IS NOT AN OBSTRUCTION: resolved here at load, not in the draw, so every reader
			// of casts_shadow gets the same answer the draw acts on.
			if (def.light.present)
			{
				if (def.casts_shadow)
				{
					log::warning("effect '{}' authors both a light and shadow:true - an effect that emits light "
					             "casts no sprite shadow, so shadow is ignored",
					             id);
				}
				def.casts_shadow = false;
			}
			// Every stage read is type-guarded rather than value(): a type mismatch throws, and a bad record
			// must be skipped, not escape load().
			if (const auto stages = record.find("stages"); stages != record.end() && stages->is_array())
			{
				for (const nlohmann::json& entry : *stages)
				{
					if (!entry.is_object())
					{
						continue;
					}
					stage_def stage;
					if (const auto id_it = entry.find("id"); id_it != entry.end() && id_it->is_string())
					{
						stage.id = id_it->get<std::string>();
					}
					if (stage.id.empty())
					{
						log::warning("effect '{}' has a stage with no id - skipped", id);
						continue;
					}
					if (const auto it = entry.find("frame_start"); it != entry.end() && it->is_number())
					{
						stage.frame_start = std::max(0, it->get<int>());
					}
					if (const auto it = entry.find("frames"); it != entry.end() && it->is_number())
					{
						stage.frame_count = std::max(1, it->get<int>());
					}
					if (const auto it = entry.find("repeat"); it != entry.end() && it->is_boolean())
					{
						stage.repeat = it->get<bool>();
					}
					def.stages.push_back(std::move(stage));
				}
			}
			const std::string blend_name = record.value("blend", std::string("add"));
			def.default_blend = blend_name == "none"    ? blend_mode::none
			                    : blend_name == "blend" ? blend_mode::alpha
			                                            : blend_mode::additive;
			// Stage diagnostics, once at load and never fatal (.claude/design/effects/staged.md 10). Overlaps
			// are flagged, gaps are not - skipping a frame can be intentional.
			for (std::size_t a = 0; a < def.stages.size(); ++a)
			{
				const stage_def& first = def.stages[a];
				// past the effect's own frames the draw's sheet clamp would show a NEIGHBOURING effect
				if (first.frame_start < def.frame_start
				    || first.frame_start + first.frame_count > def.frame_start + def.frame_count)
				{
					log::warning("effect '{}' stage '{}' runs outside the effect's own frames", id, first.id);
				}
				for (std::size_t b = a + 1; b < def.stages.size(); ++b)
				{
					const stage_def& second = def.stages[b];
					if (first.frame_start < second.frame_start + second.frame_count
					    && second.frame_start < first.frame_start + first.frame_count)
					{
						log::warning("effect '{}' has overlapping stage frames - needs a second look", id);
						a = def.stages.size(); // one warning per effect is enough to send someone looking
						break;
					}
				}
			}
			m_ids.push_back(id);
			m_defs.emplace(id, std::move(def));
		}
		m_bindings.clear();
		m_missing_bindings.clear();
		if (const auto bindings = doc.find("bindings"); bindings != doc.end() && bindings->is_object())
		{
			for (const auto& [role, target] : bindings->items())
			{
				if (!target.is_string())
				{
					log::warning("effects: binding '{}' is not a string - ignored", role);
					continue;
				}
				const std::string target_id = target.get<std::string>();
				if (m_defs.find(target_id) == m_defs.end())
				{
					log::warning("effects: binding '{}' names unknown effect '{}' - ignored", role, target_id);
					continue;
				}
				m_bindings.emplace(role, target_id);
			}
		}
		std::sort(m_ids.begin(), m_ids.end());
		log::info("effects: loaded {} effect(s) from {}", m_ids.size(), manifest_path);
		return !m_ids.empty();
	}

	std::uint8_t effect_player::to_channel(double value)
	{
		return static_cast<std::uint8_t>(
			std::clamp<std::int32_t>(std::lround(value), 0, static_cast<std::int32_t>(channel_max)));
	}

	// THE BAKE (.claude/design/effects/effect-light.md). Same arithmetic as the authoring tool
	// (working/effects/effect_light_authoring.html) - change one, change both.
	effect_player::derived_light effect_player::derive_light(const loaded_sprite& sheet,
	                                                         const effect_light& light,
	                                                         std::vector<std::uint8_t>& map_out)
	{
		derived_light out;
		// the lightmap mirrors the SHEET, so it can be blitted through the sprite's own frame rects
		map_out.assign(static_cast<std::size_t>(sheet.width) * sheet.height * rgba_bytes_per_pixel, 0);
		const double threshold = std::clamp(light.threshold, min_light_threshold, max_light_threshold);
		const double span = 1.0 - threshold;
		std::vector<light_frame_stats> stats;
		stats.reserve(sheet.frames.size());
		double peak = 0.0;
		for (const auto& f : sheet.frames)
		{
			light_frame_stats pf;
			double cx = 0.0;
			double cy = 0.0;
			std::vector<std::pair<double, double>> pts; // (dx, dy) of counted pixels, for the spread
			std::vector<double> wts;
			// this frame's weight field, which becomes its patch of the lightmap
			std::vector<float> field(static_cast<std::size_t>(f.width) * f.height, 0.0f);
			for (int y = 0; y < f.height; ++y)
			{
				for (int x = 0; x < f.width; ++x)
				{
					const std::size_t i = (static_cast<std::size_t>(f.y + y) * sheet.width + f.x + x) * rgba_bytes_per_pixel;
					const double a = sheet.rgba[i + alpha_offset] / channel_max;
					if (a <= 0.0)
					{
						continue;
					}
					// BRIGHTNESS IS VALUE x ALPHA: the art carries its intensity in alpha
					const double v =
						std::max({sheet.rgba[i], sheet.rgba[i + 1], sheet.rgba[i + 2]}) / channel_max * a;
					if (v < threshold)
					{
						continue;
					}
					const double w = std::clamp((v - threshold) / span, 0.0, 1.0);
					pf.mass += w;
					pf.r += sheet.rgba[i] * w;
					pf.g += sheet.rgba[i + 1] * w;
					pf.b += sheet.rgba[i + 2] * w;
					cx += x * w;
					cy += y * w;
					pts.emplace_back(x, y);
					wts.push_back(w);
					field[static_cast<std::size_t>(y) * f.width + x] = static_cast<float>(w);
				}
			}
			if (pf.mass > 0.0)
			{
				cx /= pf.mass;
				cy /= pf.mass;
				double sq = 0.0;
				for (std::size_t k = 0; k < pts.size(); ++k)
				{
					const double dx = pts[k].first - cx;
					const double dy = pts[k].second - cy;
					sq += (dx * dx + dy * dy) * wts[k];
				}
				pf.spread = std::sqrt(sq / pf.mass);
				// the art's top-left lands at anchor + pivot, so row cy sits (pivot_y + cy) below the anchor
				pf.height = std::max(0.0, -(static_cast<double>(f.pivot_y) + cy));
				// THE BAKE STOPS AT THE WEIGHT MAP, unblurred (user, 2026-07-30): the glow spreads at draw time
				// (draw_light_frame). Stored GREYSCALE so the draw's tint x level x gain needs no re-bake.
				float top = 0.0f;
				for (const float v : field)
				{
					top = std::max(top, v);
				}
				if (top > 0.0f)
				{
					for (int y = 0; y < f.height; ++y)
					{
						for (int x = 0; x < f.width; ++x)
						{
							const std::uint8_t level =
								to_channel(field[static_cast<std::size_t>(y) * f.width + x] / top * channel_max);
							const std::size_t o =
								(static_cast<std::size_t>(f.y + y) * sheet.width + f.x + x) * rgba_bytes_per_pixel;
							map_out[o + 0] = level;
							map_out[o + 1] = level;
							map_out[o + 2] = level;
							map_out[o + alpha_offset] = opaque_alpha;
						}
					}
				}
			}
			peak = std::max(peak, pf.mass);
			stats.push_back(pf);
		}

		out.frame_level.reserve(stats.size());
		// ONE TINT FOR THE WHOLE SHEET, pooled and level-weighted: a light does not change colour as it flickers.
		constexpr double tint_pool_floor = 0.15; // frames dimmer than this carry no useful colour
		double tr = 0.0;
		double tg = 0.0;
		double tb = 0.0;
		double weight_sum = 0.0;
		double spread_sum = 0.0;
		double height_sum = 0.0;
		for (const light_frame_stats& pf : stats)
		{
			const float level = peak > 0.0 ? static_cast<float>(pf.mass / peak) : 0.0f;
			out.frame_level.push_back(level);
			if (level <= tint_pool_floor || pf.mass <= 0.0)
			{
				continue;
			}
			tr += pf.r / pf.mass * level;
			tg += pf.g / pf.mass * level;
			tb += pf.b / pf.mass * level;
			spread_sum += pf.spread * level;
			height_sum += pf.height * level;
			weight_sum += level;
		}
		if (weight_sum > 0.0)
		{
			const double top = std::max({tr, tg, tb}) / weight_sum;
			const auto chan = [&](double c)
			{
				return to_channel(top > 0.0 ? c / weight_sum / top * channel_max : channel_max);
			};
			out.tint = color{chan(tr), chan(tg), chan(tb), opaque_alpha};
			// the reach is the counted core's own spread plus how far the blur carries it
			out.radius_pixels = spread_sum / weight_sum + light_blur_passes * light_blur_radius;
			out.height_pixels = height_sum / weight_sum;
		}
		return out;
	}

	const effect_player::loaded_effect* effect_player::ensure_loaded(const std::string& id, const effect_def& def,
	                                                                 renderer& target, asset_archives& archives)
	{
		if (const auto found = m_art.find(id); found != m_art.end())
		{
			return &found->second;
		}
		const loaded_sprite sheet = archives.load_sprite(def.sheet);
		if (sheet.empty() || sheet.frames.empty())
		{
			log::warning("effects: sheet {} missing/empty", def.sheet);
			return nullptr;
		}
		loaded_effect art;
		art.tex = target.create_texture(sheet.rgba.data(), sheet.width, sheet.height);
		art.frames = sheet.frames;
		art.tint = def.tint;
		if (def.light.present)
		{
			std::vector<std::uint8_t> map;
			art.light = derive_light(sheet, def.light, map);
			if (!map.empty())
			{
				// SMOOTH, unlike the sprite: a stretched light field sampled nearest bands into steps
				art.light_map = target.create_texture(map.data(), sheet.width, sheet.height, true);
			}
		}
		const auto [inserted, ok] = m_art.emplace(id, std::move(art));
		return ok ? &inserted->second : nullptr;
	}

	void effect_player::spawn(std::string_view id, double world_x, double world_y,
	                          std::optional<blend_mode> override_blend, renderer& target, asset_archives& archives)
	{
		const auto def_it = m_defs.find(std::string(id));
		if (def_it == m_defs.end())
		{
			return; // unknown id - harmless no-op
		}
		const loaded_effect* art = ensure_loaded(def_it->first, def_it->second, target, archives);
		if (art == nullptr)
		{
			return;
		}
		const blend_mode blend = override_blend.value_or(def_it->second.default_blend);
		m_instances.push_back(instance{&def_it->second, art, def_it->first, world_x, world_y, 0.0, blend, false});
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "effect_start", [&](journal_fields& fields)
		{
			fields.add("id", def_it->first).add("x", world_x).add("y", world_y).add("one_shot", false);
		});
#endif
	}

	effect_handle effect_player::spawn_once(std::string_view id, double world_x, double world_y, renderer& target,
	                                        asset_archives& archives, double total_seconds, bool ground_level)
	{
		const auto def_it = m_defs.find(std::string(id));
		if (def_it == m_defs.end())
		{
			return invalid_effect_handle;
		}
		const loaded_effect* art = ensure_loaded(def_it->first, def_it->second, target, archives);
		if (art == nullptr)
		{
			return invalid_effect_handle;
		}
		// spread the whole animation over total_seconds, so the art fills the window rather than holding
		double frame_ms_override = 0.0;
		if (total_seconds > 0.0 && def_it->second.frame_count > 0)
		{
			frame_ms_override = total_seconds * units::milliseconds_per_second / def_it->second.frame_count;
		}
		const effect_handle handle = ++m_next_handle;
		instance live{&def_it->second, art,   def_it->first, world_x,           world_y,     0.0,
		              def_it->second.default_blend, true,    frame_ms_override, ground_level};
		live.handle = handle;
		m_instances.push_back(std::move(live));
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "effect_start", [&](journal_fields& fields)
		{
			fields.add("id", def_it->first)
				.add("x", world_x)
				.add("y", world_y)
				.add("one_shot", true)
				.add("handle", handle);
		});
#endif
		return handle;
	}

	void effect_player::travel_to(effect_handle handle, double to_world_x, double to_world_y)
	{
		if (handle == invalid_effect_handle)
		{
			return;
		}
		for (instance& live : m_instances)
		{
			if (live.handle == handle)
			{
				live.travels = true;
				live.start_x = live.world_x;
				live.start_y = live.world_y;
				live.end_x = to_world_x;
				live.end_y = to_world_y;
				return;
			}
		}
	}

	void effect_player::stop(effect_handle handle)
	{
		if (handle == invalid_effect_handle)
		{
			return;
		}
		const auto match = [handle](const instance& live) { return live.handle == handle; };
#ifdef DEF_CLAUDE_TESTING
		const auto found = std::find_if(m_instances.begin(), m_instances.end(), match);
		if (found != m_instances.end())
		{
			journal_record(journal_channel::visual_effect, "effect_stop", [&](journal_fields& fields)
			{
				fields.add("id", found->id).add("handle", handle);
			});
		}
#endif
		std::erase_if(m_instances, match);
	}

	bool effect_player::world_sprite_ground_level(std::size_t index) const
	{
		return index < m_instances.size() && m_instances[index].ground_level;
	}

	void effect_player::update(double step_seconds)
	{
		for (instance& live : m_instances)
		{
			live.elapsed += step_seconds;
			if (live.travels)
			{
				const double span_x = live.end_x - live.start_x;
				const double span_y = live.end_y - live.start_y;
				const double span = std::hypot(span_x, span_y);
				const double along = span > 0.0 ? std::min(live.elapsed * glide_pixels_per_second / span, 1.0) : 1.0;
				live.world_x = live.start_x + span_x * along;
				live.world_y = live.start_y + span_y * along;
			}
		}
		// a one-shot plays its frames once then retires; a preview loops for the preview window
		std::erase_if(m_instances, [](const instance& live)
		{
			if (live.def == nullptr)
			{
				return true;
			}
			const double lifetime =
				live.one_shot ? live.def->frame_count * instance_frame_ms(live) / units::milliseconds_per_second
				              : preview_seconds;
			return live.elapsed >= lifetime;
		});
	}

	void effect_player::draw_one(renderer& target, const camera& view, const loaded_effect& art, int frame_index,
	                             double world_x, double world_y, blend_mode blend,
	                             const std::optional<color>& tint_override, std::uint8_t alpha) const
	{
		if (art.tex == nullptr || art.frames.empty())
		{
			return;
		}
		const color base = tint_override.value_or(art.tint);
		// the colour-mod's alpha is the CALLER'S fade, never the tint's - a tint authors a hue only
		const color full{base.r, base.g, base.b, alpha};
		const int total = static_cast<int>(art.frames.size());
		const int index = std::clamp(frame_index, 0, total - 1);
		const hb::shared::sprite_sheet::sprite_frame& f = art.frames[static_cast<std::size_t>(index)];
		const rect source{f.x, f.y, f.width, f.height};
		// pivot is the signed draw offset from the anchor to the frame's top-left (world-view space, 1:1)
		const int dest_x = view.to_screen_x(world_x) + f.pivot_x;
		const int dest_y = view.to_screen_y(world_y) + f.pivot_y;
		switch (blend)
		{
		case blend_mode::additive:
			target.draw_tinted_additive(*art.tex, source, dest_x, dest_y, full);
			break;
		case blend_mode::alpha:
			target.draw_tinted(*art.tex, source, dest_x, dest_y, full);
			break;
		case blend_mode::none:
		default:
			// the sheet's own RGBA through the colour-mod (a white tint reproduces draw()'s as-is look exactly)
			target.draw_tinted(*art.tex, source, dest_x, dest_y, full);
			break;
		}
	}

	void effect_player::world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
	{
		world_x = m_instances[index].world_x;
		world_y = m_instances[index].world_y;
	}

	bool effect_player::world_sprite_light(std::size_t index, light_emitter& out) const
	{
		const instance& live = m_instances[index];
		// live.art is checked because current_frame clamps against the sheet it reads through it
		if (live.def == nullptr || live.art == nullptr || live.art->frames.empty() || !live.def->light.present)
		{
			return false;
		}
		// through current_frame, so the level is the frame the art is actually showing
		return light_emitter_for(live.id, live.def->light, current_frame(live), live.world_x, live.world_y, 0.0,
		                         out);
	}

	void effect_player::draw_world_light(std::size_t index, renderer& target, const camera& view,
	                                     light_tier tier) const
	{
		const instance& live = m_instances[index];
		if (live.def == nullptr || live.art == nullptr || live.art->frames.empty() || !live.def->light.present)
		{
			return;
		}
		// through current_frame: the lightmap mirrors the sheet's rects, so a different frame's field would
		// sit off the art
		draw_light_frame(live.id, live.def->light, current_frame(live), live.world_x, live.world_y, target, view,
		                 tier);
	}

	void effect_player::draw_light_frame(std::string_view effect_id, const effect_light& resolved,
	                                     int frame_index, double world_x, double world_y, renderer& target,
	                                     const camera& view, light_tier tier) const
	{
		if (!resolved.present)
		{
			return;
		}
		const auto found = m_art.find(effect_id);
		if (found == m_art.end() || found->second.light_map == nullptr)
		{
			return;
		}
		const loaded_effect& art = found->second;
		if (art.light.frame_level.empty() || art.frames.empty())
		{
			return;
		}
		const int clamped = std::clamp(frame_index, 0, static_cast<int>(art.frames.size()) - 1);
		const float level = art.light.frame_level[static_cast<std::size_t>(
			std::min<std::size_t>(clamped, art.light.frame_level.size() - 1))];
		if (level <= 0.0f)
		{
			return; // a dark frame throws nothing
		}
		const hb::shared::sprite_sheet::sprite_frame& f = art.frames[static_cast<std::size_t>(clamped)];
		// the SAME rect and pivot the sprite blits with, so the light lands exactly where its art does
		const float anchor_x = static_cast<float>(view.to_screen_x(world_x) + f.pivot_x);
		const float anchor_y = static_cast<float>(view.to_screen_y(world_y) + f.pivot_y);
		const rect source{f.x, f.y, f.width, f.height};
		const color base = resolved.tint.value_or(art.light.tint);

		// Spend an amount as whole additive passes plus the remainder, so a light brighter than one 8-bit
		// tint keeps its COLOUR instead of clamping to white.
		const auto spend = [&](double amount, float x, float y, float w, float h)
		{
			if (amount <= 0.0)
			{
				return;
			}
			// Bounded in double BEFORE the cast (an out-of-range int cast is UB), and as ordered comparisons
			// so a NaN falls to one pass.
			const double wanted = std::ceil(amount);
			int passes = 1;
			if (wanted >= static_cast<double>(max_light_passes))
			{
				passes = max_light_passes;
			}
			else if (wanted >= 1.0)
			{
				passes = static_cast<int>(wanted);
			}
			const double share = amount / passes;
			const auto chan = [share](std::uint8_t c) { return to_channel(c * share); };
			const color lit{chan(base.r), chan(base.g), chan(base.b), opaque_alpha};
			for (int pass = 0; pass < passes; ++pass)
			{
				target.draw_tinted_scaled_additive(*art.light_map, source, x, y, w, h, lit);
			}
		};

		// THE DERIVED SPLIT: the multiply layer carries level x gain up to 1.0, the CORE tier only the excess,
		// drawn from the source's own bright pixels at native size. Nothing is authored for it.
		const double total = static_cast<double>(level) * resolved.gain;
		if (tier == light_tier::core)
		{
			spend(total - 1.0, anchor_x, anchor_y, static_cast<float>(f.width), static_cast<float>(f.height));
			return;
		}
		// The spill tier spends at most 1.0 - the SAME min rule in_game_screen applies to a path emitter - so
		// the two tiers partition the light instead of paying for everything past 1.0 twice.
		const double spill_total = std::min(total, 1.0);

		// THE GLOW: the weight map drawn at growing size about its centre, weights 1/(k+1) normalised to
		// spill_total; growth is foreshortened 2:1 on the ground, circular for an airborne source.
		const double base_height = resolved.height > 0.0 ? resolved.height : art.light.height_pixels;
		const double airborne = lifted_pool_airborne(base_height);
		const auto vertical_rate =
			static_cast<float>(light_ground_iso_ratio + (1.0 - light_ground_iso_ratio) * airborne);
		for (int step = 0; step < light_glow_steps; ++step)
		{
			const float grow_x = static_cast<float>(step) * light_glow_spread;
			const float grow_y = grow_x * vertical_rate;
			const float w = static_cast<float>(f.width) + grow_x * 2.0f;
			const float h = static_cast<float>(f.height) + grow_y * 2.0f;
			// grow about the frame's own centre, so the field spreads outward evenly instead of off one corner
			const float x = anchor_x - grow_x;
			const float y = anchor_y - grow_y;
			spend(spill_total * (1.0 / (step + 1)) / light_glow_weight_total, x, y, w, h);
		}
	}

	bool effect_player::world_sprite_emits_light(std::size_t index) const
	{
		const instance& live = m_instances[index];
		return live.def != nullptr && live.def->light.present;
	}

	bool effect_player::world_sprite_casts_shadow(std::size_t index) const
	{
		const instance& live = m_instances[index];
		// the whole answer: load() already folded the light rule into the flag
		return live.def != nullptr && live.def->casts_shadow;
	}

	void effect_player::preload_lights(renderer& target, asset_archives& archives)
	{
		// at the loading screen: a per-pixel scan of every lit sheet must not land mid-fight
		std::size_t baked = 0;
		for (auto& [id, def] : m_defs)
		{
			if (!def.light.present)
			{
				continue;
			}
			if (ensure_loaded(id, def, target, archives) != nullptr)
			{
				++baked;
			}
		}
		log::info("effect lights: baked {} lightmap(s)", baked);
	}

	const effect_player::effect_light* effect_player::light_for(std::string_view id) const
	{
		const auto found = m_defs.find(std::string(id));
		if (found == m_defs.end() || !found->second.light.present)
		{
			return nullptr;
		}
		return &found->second.light;
	}

	bool effect_player::light_emitter_for(std::string_view effect_id, const effect_light& resolved,
	                                      int frame_index, double world_x, double world_y, double elevation,
	                                      light_emitter& out) const
	{
		if (!resolved.present)
		{
			return false;
		}
		const auto art = m_art.find(effect_id);
		if (art == m_art.end() || art->second.light.frame_level.empty() ||
		    art->second.light.radius_pixels <= 0.0)
		{
			return false; // not loaded yet, or its own pixels never cleared the bar
		}
		const derived_light& derived = art->second.light;
		// the frame's own level IS the envelope (retired-lights.md 11a) - nothing fades on a timer
		const int clamped = std::clamp(frame_index, 0, static_cast<int>(derived.frame_level.size()) - 1);
		const float level = derived.frame_level[static_cast<std::size_t>(clamped)];
		if (level <= 0.0f)
		{
			return false; // a dark frame emits nothing rather than a floor
		}
		out = light_emitter{};
		out.world_x = world_x;
		out.world_y = world_y;
		// derived height (authored overrides), plus a projectile's own elevation; a height-less emitter casts
		// no shadow
		const double base_height = resolved.height > 0.0 ? resolved.height : derived.height_pixels;
		out.height = base_height + elevation;
		out.depth_tile_y = static_cast<int>(std::floor(world_y / hb::shared::game::tile_pixels));
		out.depth_tile_x = static_cast<int>(std::floor(world_x / hb::shared::game::tile_pixels));
		// THE POOL IS A SOFT UNDERLAY for AIRBORNE art only: art on the floor already lights it, so the share
		// fades out with the height - the art's own plus the layer's lift, which is where the art is drawn.
		const double lift = std::max(0.0, elevation);
		const double airborne = lifted_pool_airborne(base_height + lift);
		// A lifted source's pool grows in share and reach with the lift (HB-0397); an unlifted one is unchanged.
		const double pool_share = lifted_pool_share(lift);
		out.shape = light_shape::radial;
		out.radius = derived.radius_pixels + lifted_pool_reach(lift);
		out.radius_y = out.radius * light_ground_iso_ratio; // it lies on the ground like any other pool
		out.tint = resolved.tint.value_or(derived.tint);
		out.intensity = static_cast<float>(level * resolved.gain * pool_share * airborne);
		out.hard_edged = false;
		out.produces_shadows = resolved.produces_shadows;
		// no visible source: the effect is drawn additively and already is the flare
		out.visible_source = false;
		return out.intensity > 0.0f;
	}

	int effect_player::current_frame(const instance& live) const
	{
		// [frame_start, +frame_count) of the sheet; a one-shot holds its last frame, a preview loops
		const int total = static_cast<int>(live.art->frames.size());
		const int start = std::clamp(live.def->frame_start, 0, total > 0 ? total - 1 : 0);
		const int count = std::clamp(live.def->frame_count, 1, total - start);
		const int elapsed_frames =
			static_cast<int>(live.elapsed * units::milliseconds_per_second / instance_frame_ms(live));
		return start + (live.one_shot ? std::min(elapsed_frames, count - 1) : elapsed_frames % count);
	}

	void effect_player::draw_world_sprite(std::size_t index, renderer& target, const camera& view) const
	{
		const instance& live = m_instances[index];
		if (live.art == nullptr || live.art->frames.empty())
		{
			return;
		}
		draw_one(target, view, *live.art, current_frame(live), live.world_x, live.world_y, live.blend);
	}

	void effect_player::draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                                      const shadow_projection& projection) const
	{
		const instance& live = m_instances[index];
		if (live.def == nullptr || live.art == nullptr || live.art->frames.empty())
		{
			return;
		}
		// through current_frame so the shadow can never show a different frame from the sprite; preview
		// instances sit on the ground (no elevation)
		draw_effect_shadow(live.id, current_frame(live), live.world_x, live.world_y, 0.0, target, view,
		                   projection);
	}

	void effect_player::draw_effect_shadow(std::string_view id, int frame_index, double ground_x, double ground_y,
	                                       double elevation, renderer& target, const camera& view,
	                                       const shadow_projection& projection) const
	{
		if (projection.strength <= 0.0f)
		{
			return;
		}
		const auto def_it = m_defs.find(std::string(id));
		if (def_it == m_defs.end() || !def_it->second.casts_shadow)
		{
			return; // not a shadow-casting effect (or emits light, which load() made the same answer)
		}
		const auto art_it = m_art.find(id);
		if (art_it == m_art.end() || art_it->second.tex == nullptr || art_it->second.frames.empty())
		{
			return; // not preloaded
		}
		const loaded_effect& art = art_it->second;
		const int frame = std::clamp(frame_index, 0, static_cast<int>(art.frames.size()) - 1);
		const hb::shared::sprite_sheet::sprite_frame& f = art.frames[static_cast<std::size_t>(frame)];
		const rect source{f.x, f.y, f.width, f.height};
		// shifted by the projection's per-height displacement, so a higher effect throws its shadow further
		const int dest_x = view.to_screen_x(ground_x) + f.pivot_x
		    + static_cast<int>(std::lround(elevation * projection.x_per_height));
		const int dest_y = view.to_screen_y(ground_y) + f.pivot_y
		    + static_cast<int>(std::lround(elevation * projection.y_per_height));
		// black at shadow darkness x projection strength: the sprite's alpha becomes the shadow shape
		const auto alpha = static_cast<std::uint8_t>(std::lround(
			std::clamp(projection.strength, 0.0f, 1.0f) * shadow_darkness * static_cast<float>(channel_max)));
		target.draw_tinted(*art.tex, source, dest_x, dest_y, ui_colors::at_alpha(world_colors::silhouette_black, alpha));
	}

	void effect_player::preload(std::string_view id, renderer& target, asset_archives& archives)
	{
		const auto it = m_defs.find(std::string(id));
		if (it == m_defs.end())
		{
			log::warning("effects: preload of unknown effect '{}'", id);
			return;
		}
		ensure_loaded(it->first, it->second, target, archives);
	}

	double effect_player::frame_ms(std::string_view id) const
	{
		const auto it = m_defs.find(std::string(id));
		return it == m_defs.end() ? default_frame_ms : it->second.frame_ms;
	}

	std::span<const effect_player::stage_def> effect_player::stages_of(std::string_view id) const
	{
		const auto it = m_defs.find(std::string(id));
		return it == m_defs.end() ? std::span<const stage_def>{} : std::span<const stage_def>{it->second.stages};
	}

	bool effect_player::one_per_tile(std::string_view id) const
	{
		const auto it = m_defs.find(std::string(id));
		return it != m_defs.end() && it->second.one_per_tile;
	}

	bool effect_player::casts_shadow(std::string_view id) const
	{
		// the id-shaped twin of world_sprite_casts_shadow, for spell_player's layers
		const auto it = m_defs.find(std::string(id));
		return it != m_defs.end() && it->second.casts_shadow;
	}

	void effect_player::window_of(std::string_view id, int& frame_start, int& frame_count) const
	{
		const auto it = m_defs.find(std::string(id));
		if (it == m_defs.end())
		{
			return; // unknown effect: leave the caller's own defaults alone
		}
		frame_start = it->second.frame_start;
		frame_count = it->second.frame_count;
	}

	effect_player::blend_mode effect_player::default_blend(std::string_view id) const
	{
		const auto it = m_defs.find(std::string(id));
		return it == m_defs.end() ? blend_mode::additive : it->second.default_blend;
	}

	int effect_player::frames_per_direction(std::string_view id) const
	{
		const auto it = m_defs.find(std::string(id));
		return it == m_defs.end() ? 0 : it->second.frames_per_direction;
	}

	double effect_player::sprite_radius(std::string_view id) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end() || it->second.frames.empty())
		{
			return 0.0; // not preloaded - no yardstick, so the caller applies no scatter
		}
		int widest = 0;
		for (const hb::shared::sprite_sheet::sprite_frame& f : it->second.frames)
		{
			widest = std::max(widest, static_cast<int>(f.width));
		}
		return widest / 2.0;
	}

	bool effect_player::frame_extent_y(std::string_view id, int frame_start, int frame_count, int& out_top,
	                                   int& out_bottom) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end() || it->second.frames.empty())
		{
			return false; // not preloaded - there is nothing to measure
		}
		// clamped as current_frame clamps, so an over-running window measures the frames it will DRAW
		const auto total = static_cast<int>(it->second.frames.size());
		const int first = std::clamp(frame_start, 0, total - 1);
		const int count = std::clamp(frame_count, 1, total - first);
		const hb::shared::sprite_sheet::sprite_frame& seed = it->second.frames[static_cast<std::size_t>(first)];
		int top = seed.pivot_y;
		int bottom = seed.pivot_y + static_cast<int>(seed.height);
		for (int index = first + 1; index < first + count; ++index)
		{
			const hb::shared::sprite_sheet::sprite_frame& f = it->second.frames[static_cast<std::size_t>(index)];
			top = std::min(top, static_cast<int>(f.pivot_y));
			bottom = std::max(bottom, static_cast<int>(f.pivot_y) + static_cast<int>(f.height));
		}
		out_top = top;
		out_bottom = bottom;
		return true;
	}

	bool effect_player::frame_extent_x(std::string_view id, int frame_start, int frame_count, int& out_left,
	                                   int& out_right) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end() || it->second.frames.empty())
		{
			return false; // not preloaded - there is nothing to measure
		}
		// clamped as current_frame clamps (see frame_extent_y)
		const auto total = static_cast<int>(it->second.frames.size());
		const int first = std::clamp(frame_start, 0, total - 1);
		const int count = std::clamp(frame_count, 1, total - first);
		const hb::shared::sprite_sheet::sprite_frame& seed = it->second.frames[static_cast<std::size_t>(first)];
		int left = seed.pivot_x;
		int right = seed.pivot_x + static_cast<int>(seed.width);
		for (int index = first + 1; index < first + count; ++index)
		{
			const hb::shared::sprite_sheet::sprite_frame& f = it->second.frames[static_cast<std::size_t>(index)];
			left = std::min(left, static_cast<int>(f.pivot_x));
			right = std::max(right, static_cast<int>(f.pivot_x) + static_cast<int>(f.width));
		}
		out_left = left;
		out_right = right;
		return true;
	}

	const flash_spec* effect_player::flash_of(std::string_view id) const
	{
		const auto found = m_defs.find(std::string(id));
		if (found == m_defs.end() || !found->second.flash.has_value())
		{
			return nullptr;
		}
		return &*found->second.flash;
	}

	const puff_trail_spec* effect_player::puff_trail_of(std::string_view id) const
	{
		const auto found = m_defs.find(std::string(id));
		if (found == m_defs.end() || !found->second.puff_trail.has_value())
		{
			return nullptr;
		}
		return &*found->second.puff_trail;
	}

	void effect_player::draw_frame_scaled(renderer& target, const camera& view, std::string_view id,
	                                      int frame_index, double world_x, double world_y, double scale,
	                                      blend_mode blend, const std::optional<color>& tint_override,
	                                      std::uint8_t alpha) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end() || it->second.tex == nullptr || it->second.frames.empty())
		{
			return; // not preloaded
		}
		const loaded_effect& art = it->second;
		const color base = tint_override.value_or(art.tint);
		const color full{base.r, base.g, base.b, alpha};
		const int total = static_cast<int>(art.frames.size());
		const hb::shared::sprite_sheet::sprite_frame& f =
			art.frames[static_cast<std::size_t>(std::clamp(frame_index, 0, total - 1))];
		const rect source{f.x, f.y, f.width, f.height};
		const float dest_w = static_cast<float>(f.width * scale);
		const float dest_h = static_cast<float>(f.height * scale);
		const float dest_x = static_cast<float>(view.to_screen_x(world_x)) - dest_w / 2.0f;
		const float dest_y = static_cast<float>(view.to_screen_y(world_y)) - dest_h / 2.0f;
		if (blend == blend_mode::additive)
		{
			target.draw_tinted_scaled_additive(*art.tex, source, dest_x, dest_y, dest_w, dest_h, full);
		}
		else
		{
			target.draw_tinted_scaled(*art.tex, source, dest_x, dest_y, dest_w, dest_h, full);
		}
	}

	void effect_player::draw_frame(renderer& target, const camera& view, std::string_view id, int frame_index,
	                               double world_x, double world_y, blend_mode blend,
	                               const std::optional<color>& tint_override, std::uint8_t alpha) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end())
		{
			return; // not preloaded - the spell must preload the effects it composes
		}
		draw_one(target, view, it->second, frame_index, world_x, world_y, blend, tint_override, alpha);
	}

	void effect_player::draw_frame_mirrored(renderer& target, const camera& view, std::string_view id,
	                                        int frame_index, double world_x, double world_y, blend_mode blend,
	                                        const std::optional<color>& tint_override, std::uint8_t alpha) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end() || it->second.tex == nullptr || it->second.frames.empty())
		{
			return;
		}
		const loaded_effect& art = it->second;
		const color base = tint_override.value_or(art.tint);
		const color full{base.r, base.g, base.b, alpha};
		const int index = std::clamp(frame_index, 0, static_cast<int>(art.frames.size()) - 1);
		const hb::shared::sprite_sheet::sprite_frame& f = art.frames[static_cast<std::size_t>(index)];
		const rect source{f.x, f.y, f.width, f.height};
		// the frame's left edge mirrors to anchor - pivot - width; the quad's x corners swap to flip the texels
		const float left = static_cast<float>(view.to_screen_x(world_x) - f.pivot_x - f.width);
		const float top = static_cast<float>(view.to_screen_y(world_y) + f.pivot_y);
		const float right = left + static_cast<float>(f.width);
		const float bottom = top + static_cast<float>(f.height);
		const quad_corners xs{right, left, left, right};
		const quad_corners ys{top, top, bottom, bottom};
		if (blend == blend_mode::additive)
		{
			target.draw_quad_additive(*art.tex, source, xs, ys, full);
			return;
		}
		target.draw_quad(*art.tex, source, xs, ys, full);
	}

	void effect_player::draw_frame_stretched(renderer& target, const camera& view, std::string_view id,
	                                         int frame_index, double from_x, double from_y, double to_x,
	                                         double to_y, double native_length, blend_mode blend,
	                                         const std::optional<color>& tint_override, std::uint8_t alpha) const
	{
		const auto it = m_art.find(id);
		if (it == m_art.end() || it->second.tex == nullptr || it->second.frames.empty() || native_length <= 0.0)
		{
			return;
		}
		const double start_x = view.to_screen_x(from_x);
		const double start_y = view.to_screen_y(from_y);
		const double run_x = view.to_screen_x(to_x) - start_x;
		const double run_y = view.to_screen_y(to_y) - start_y;
		const double length = std::hypot(run_x, run_y);
		if (length <= 0.0)
		{
			return; // no direction to lay the art along
		}
		const loaded_effect& art = it->second;
		const color base = tint_override.value_or(art.tint);
		const color full{base.r, base.g, base.b, alpha};
		const int index = std::clamp(frame_index, 0, static_cast<int>(art.frames.size()) - 1);
		const hb::shared::sprite_sheet::sprite_frame& f = art.frames[static_cast<std::size_t>(index)];
		const rect source{f.x, f.y, f.width, f.height};
		// the art's +x runs along the ray, its +y across it (a quarter turn clockwise in screen space)
		const double along_x = run_x / length;
		const double along_y = run_y / length;
		const double across_x = -along_y;
		const double across_y = along_x;
		// scale-ok: God's Hand ray, user-approved stretch exception (2026-12-08). Length only; sampled by the sheet's
		// own nearest filter.
		const double stretch = length / native_length;
		const auto screen_x = [&](double local_x, double local_y)
		{
			return static_cast<float>(start_x + along_x * local_x * stretch + across_x * local_y);
		};
		const auto screen_y = [&](double local_x, double local_y)
		{
			return static_cast<float>(start_y + along_y * local_x * stretch + across_y * local_y);
		};
		const double left = f.pivot_x;
		const double right = f.pivot_x + f.width;
		const double top = f.pivot_y;
		const double bottom = f.pivot_y + f.height;
		// corners TL, TR, BR, BL, as draw_quad takes them
		const quad_corners xs{screen_x(left, top), screen_x(right, top), screen_x(right, bottom),
		                      screen_x(left, bottom)};
		const quad_corners ys{screen_y(left, top), screen_y(right, top), screen_y(right, bottom),
		                      screen_y(left, bottom)};
		if (blend == blend_mode::additive)
		{
			target.draw_quad_additive(*art.tex, source, xs, ys, full);
			return;
		}
		target.draw_quad(*art.tex, source, xs, ys, full);
	}

} // namespace hb::client
