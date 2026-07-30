#include "effect_player.h"

#include "asset_archives.h"
#include "camera.h"
#include "light_source.h" // light_ground_iso_ratio - a pool on the ground foreshortens with it
#include "renderer.h"

#include "shared/game/tile_registry.h" // tile_pixels

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace hb::client
{
namespace
{

// How long a previewed effect plays at the click spot before it retires: it LOOPS its animation for this
// long so a short burst repeats and can be inspected (the spell-book harness spec: "plays for ~5 seconds").
constexpr double preview_seconds = 5.0;

// The manifest packed inside effects.hba (data/effects.json) - one record per effect sheet.
constexpr std::string_view manifest_path = "data/effects.json";

} // namespace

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
		// ignore_comments, matching spells.json - the catalogue is hand-authored and wants explaining.
		// Without this a single // in the manifest fails the WHOLE parse, and every effect goes missing.
		doc = nlohmann::json::parse(bytes, nullptr, true, true);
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
		def.frame_ms = std::max(1.0, record.value("frame_ms", 70.0));
		def.frames_per_direction = std::max(0, record.value("frames_per_direction", 0));
		def.casts_shadow = record.value("shadow", false);
		// optional sprite colour multiply (a green poison recolour of a shared sheet, no re-bake); white default
		if (const auto tint = record.find("tint"); tint != record.end() && tint->is_array() && tint->size() >= 3)
		{
			def.tint = color{(*tint)[0].get<std::uint8_t>(), (*tint)[1].get<std::uint8_t>(),
			                 (*tint)[2].get<std::uint8_t>(), 255};
		}
		if (const auto opt = record.find("one_per_tile"); opt != record.end() && opt->is_boolean())
		{
			def.one_per_tile = opt->get<bool>();
		}
		// THE LIGHT BLOCK (design/effects.md 10c). Two forms, because one knob deserves the short one:
		//   "light": 0.5                        - lit at that threshold, everything else derived
		//   "light": {"threshold":.., "gain":.., "tint":[r,g,b], "height":.., "casts_shadow":..}
		//   "light": false / absent             - lights nothing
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
					def.light.gain = v->get<double>();
				}
				if (const auto v = light->find("height"); v != light->end() && v->is_number())
				{
					def.light.height = v->get<double>();
				}
				if (const auto v = light->find("tint");
				    v != light->end() && v->is_array() && v->size() >= 3)
				{
					def.light.tint = color{(*v)[0].get<std::uint8_t>(), (*v)[1].get<std::uint8_t>(),
					                       (*v)[2].get<std::uint8_t>(), 255};
				}
				if (const auto v = light->find("casts_shadow"); v != light->end() && v->is_boolean())
				{
					def.light.casts_shadow = v->get<bool>();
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
				def.light.threshold = std::clamp(def.light.threshold, 0.05, 0.98);
			}
		}
		// Optional named stages. Every read is type-guarded rather than using value(): this manifest will
		// eventually be refreshed from the server's content cache, and nlohmann throws on a type mismatch
		// - which would escape load() and take the client down instead of skipping one bad record.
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
		// Authoring diagnostics, run ONCE here rather than per spawn. None is fatal: a mis-authored effect
		// should degrade visibly and say why, not refuse to load.
		//
		// Overlapping stages are the expensive slip - an ignite ending on the frame a burn starts plays it
		// twice on entry and again every cycle, a stutter that is easy to see and hard to trace back.
		// GAPS are deliberately not flagged; skipping a frame can be intentional.
		for (std::size_t a = 0; a < def.stages.size(); ++a)
		{
			const stage_def& first = def.stages[a];
			// a range past the sheet would otherwise be absorbed silently by the draw's clamp - and the
			// clamp is to the whole SHEET, so on a shared sheet it would draw a NEIGHBOURING effect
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
	std::sort(m_ids.begin(), m_ids.end());
	log::info("effects: loaded {} effect(s) from {}", m_ids.size(), manifest_path);
	return !m_ids.empty();
}

// THE BAKE (design/effects.md 10c). One authored threshold; the level curve, the colour and the reach all
// come out of the sheet's own pixels. This is the same arithmetic the authoring tool runs
// (working/effects/effect_light_authoring.html) - the tool is how the numbers get chosen by eye, so if one
// of them changes the other has to change with it or what was authored stops being what ships.
namespace
{

// Separable box blur over one frame's weight field, in place. The same spreading the authoring tool
// runs (working/effects/effect_light_authoring.html) - each pass widens the coverage and thins it, so
// after N passes the counted core has become a soft lobe rather than a stencil of the art.
void blur_field(std::vector<float>& field, int w, int h, int radius, int passes)
{
	std::vector<float> scratch(field.size(), 0.0f);
	const auto clamp_index = [](int v, int hi) { return v < 0 ? 0 : (v > hi ? hi : v); };
	const float span = static_cast<float>(2 * radius + 1);
	for (int pass = 0; pass < passes; ++pass)
	{
		for (int y = 0; y < h; ++y)
		{
			float sum = 0.0f;
			for (int x = -radius; x <= radius; ++x)
			{
				sum += field[static_cast<std::size_t>(y) * w + clamp_index(x, w - 1)];
			}
			for (int x = 0; x < w; ++x)
			{
				scratch[static_cast<std::size_t>(y) * w + x] = sum / span;
				sum -= field[static_cast<std::size_t>(y) * w + clamp_index(x - radius, w - 1)];
				sum += field[static_cast<std::size_t>(y) * w + clamp_index(x + radius + 1, w - 1)];
			}
		}
		for (int x = 0; x < w; ++x)
		{
			float sum = 0.0f;
			for (int y = -radius; y <= radius; ++y)
			{
				sum += scratch[static_cast<std::size_t>(clamp_index(y, h - 1)) * w + x];
			}
			for (int y = 0; y < h; ++y)
			{
				field[static_cast<std::size_t>(y) * w + x] = sum / span;
				sum -= scratch[static_cast<std::size_t>(clamp_index(y - radius, h - 1)) * w + x];
				sum += scratch[static_cast<std::size_t>(clamp_index(y + radius + 1, h - 1)) * w + x];
			}
		}
	}
}

} // namespace

effect_player::derived_light effect_player::derive_light(const loaded_sprite& sheet,
                                                         const effect_light& light,
                                                         std::vector<std::uint8_t>& map_out)
{
	derived_light out;
	// the lightmap mirrors the SHEET, so it can be blitted through the sprite's own frame rects
	map_out.assign(static_cast<std::size_t>(sheet.width) * sheet.height * 4, 0);
	const double threshold = std::clamp(light.threshold, 0.05, 0.98);
	const double span = 1.0 - threshold;
	struct per_frame
	{
		double mass = 0.0;
		double r = 0.0, g = 0.0, b = 0.0; // weighted colour sums
		double spread = 0.0;
		double height = 0.0; // the counted centroid's height above this frame's anchor
	};
	std::vector<per_frame> stats;
	stats.reserve(sheet.frames.size());
	double peak = 0.0;
	for (const auto& f : sheet.frames)
	{
		per_frame pf;
		double cx = 0.0;
		double cy = 0.0;
		std::vector<std::pair<double, double>> pts; // (dx, dy) of counted pixels, for the spread
		std::vector<double> wts;
		// this frame's weight field, which becomes its patch of the lightmap once blurred
		std::vector<float> field(static_cast<std::size_t>(f.width) * f.height, 0.0f);
		for (int y = 0; y < f.height; ++y)
		{
			for (int x = 0; x < f.width; ++x)
			{
				const std::size_t i = (static_cast<std::size_t>(f.y + y) * sheet.width + f.x + x) * 4;
				const double a = sheet.rgba[i + 3] / 255.0;
				if (a <= 0.0)
				{
					continue;
				}
				// BRIGHTNESS IS VALUE x ALPHA. The art stores saturated RGB with the intensity in alpha,
				// so a threshold on RGB alone counts every lit pixel at any setting.
				const double v = std::max({sheet.rgba[i], sheet.rgba[i + 1], sheet.rgba[i + 2]}) / 255.0 * a;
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
			// The art's top-left lands at anchor + pivot, so a counted pixel on row cy sits
			// (pivot_y + cy) BELOW the anchor - negative when it is above it. Flip the sign and that is
			// the source's height over the ground point it lights.
			pf.height = std::max(0.0, -(static_cast<double>(f.pivot_y) + cy));
			// THE BAKE STOPS HERE, at the WEIGHT map - counted pixels by how near white they are, and no
			// blur (user, 2026-07-30). Blurring at bake time meant blurring inside the frame's own buffer,
			// so the light was clipped to the sprite's bounding box and stopped dead at the art's edge: a
			// fire column lit itself and left the tree beside it black. Padding the frames would have hidden
			// that rather than fixed it, and cost a second frame table to keep in step.
			// The spreading happens at DRAW time instead, in screen space, where nothing bounds it - see
			// draw_light_frame. The bake stays inside the frame and keeps sharing the sheet's frame rects.
			// Stored GREYSCALE with full alpha, not pre-tinted: the draw applies tint x level x gain as its
			// colour-mod, so one bake serves every brightness and a spell overriding the tint costs no
			// re-bake.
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
						const auto level = static_cast<std::uint8_t>(std::clamp<long>(
							std::lround(field[static_cast<std::size_t>(y) * f.width + x] / top * 255.0),
							0, 255));
						const std::size_t o =
							(static_cast<std::size_t>(f.y + y) * sheet.width + f.x + x) * 4;
						map_out[o + 0] = level;
						map_out[o + 1] = level;
						map_out[o + 2] = level;
						map_out[o + 3] = 255;
					}
				}
			}
		}
		peak = std::max(peak, pf.mass);
		stats.push_back(pf);
	}

	out.frame_level.reserve(stats.size());
	// ONE TINT FOR THE WHOLE SHEET, pooled and level-weighted. Derived per frame it drifts - bluer
	// mid-play, greenish where the art thins - because a handful of stray pixels move the average once
	// the count falls. A light does not change colour as it flickers. Measured drift was 0.22-0.27 at
	// EVERY threshold, so no knob setting fixes this; only pooling does.
	constexpr double tint_pool_floor = 0.15; // frames dimmer than this carry no useful colour
	double tr = 0.0;
	double tg = 0.0;
	double tb = 0.0;
	double weight_sum = 0.0;
	double spread_sum = 0.0;
	double height_sum = 0.0;
	for (const per_frame& pf : stats)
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
			return static_cast<std::uint8_t>(
				std::clamp<long>(std::lround(top > 0.0 ? c / weight_sum / top * 255.0 : 255.0), 0, 255));
		};
		out.tint = color{chan(tr), chan(tg), chan(tb), 255};
		// The blur widens the counted core into the lobe the light actually is, so the reach is the
		// core's own spread plus how far the blur carries it.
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
	art.tint = def.tint; // the sprite colour-mod applied on every draw of this effect
	if (def.light.present)
	{
		std::vector<std::uint8_t> map;
		art.light = derive_light(sheet, def.light, map);
		if (!map.empty())
		{
			// SMOOTH, unlike the sprite: a light field is stretched and sampled off its own grid, and a
			// nearest sample bands a soft lobe into visible steps.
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
	// the JSON blend is the default; the spell-book may force additive/alpha for this cast (testing)
	const blend_mode blend = override_blend.value_or(def_it->second.default_blend);
	m_instances.push_back(instance{&def_it->second, art, def_it->first, world_x, world_y, 0.0, blend, false});
}

void effect_player::spawn_once(std::string_view id, double world_x, double world_y, renderer& target,
                               asset_archives& archives)
{
	const auto def_it = m_defs.find(std::string(id));
	if (def_it == m_defs.end())
	{
		return;
	}
	const loaded_effect* art = ensure_loaded(def_it->first, def_it->second, target, archives);
	if (art == nullptr)
	{
		return;
	}
	// one_shot = true: plays through its frames once (see update's per-instance lifetime), then retires
	m_instances.push_back(instance{&def_it->second, art, def_it->first, world_x, world_y, 0.0,
	                               def_it->second.default_blend, true});
}

void effect_player::update(double step_seconds)
{
	for (instance& live : m_instances)
	{
		live.elapsed += step_seconds;
	}
	// a one-shot plays through its frames once (frame_count * frame_ms) then retires; a preview loops for
	// the fixed preview window
	std::erase_if(m_instances, [](const instance& live)
	{
		if (live.def == nullptr)
		{
			return true;
		}
		const double lifetime =
			live.one_shot ? live.def->frame_count * live.def->frame_ms / 1000.0 : preview_seconds;
		return live.elapsed >= lifetime;
	});
}

void effect_player::draw_one(renderer& target, const camera& view, const loaded_effect& art, int frame_index,
                             double world_x, double world_y, blend_mode blend,
                             const std::optional<color>& tint_override) const
{
	if (art.tex == nullptr || art.frames.empty())
	{
		return;
	}
	// the sprite colour-mod: a caller's per-draw override, else the effect's own (white for almost every
	// effect = unchanged; green for a poison recolour)
	const color base = tint_override.value_or(art.tint);
	const color full{base.r, base.g, base.b, 255};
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
	if (live.def == nullptr || !live.def->light.present)
	{
		return false;
	}
	// the frame it is ACTUALLY showing - the light level is that frame's own, not a timer's guess
	const double per_frame = std::max(1.0, live.def->frame_ms) / 1000.0;
	const int played = static_cast<int>(live.elapsed / per_frame);
	const int frame = live.def->frame_count > 0
	                      ? (live.one_shot ? std::min(played, live.def->frame_count - 1)
	                                       : played % live.def->frame_count)
	                      : 0;
	return light_emitter_for(live.id, live.def->light, live.def->frame_start + frame, live.world_x,
	                         live.world_y, 0.0, out);
}

void effect_player::draw_world_light(std::size_t index, renderer& target, const camera& view) const
{
	const instance& live = m_instances[index];
	if (live.def == nullptr || !live.def->light.present)
	{
		return;
	}
	const double per_frame = std::max(1.0, live.def->frame_ms) / 1000.0;
	const int played = static_cast<int>(live.elapsed / per_frame);
	const int frame = live.def->frame_count > 0
	                      ? (live.one_shot ? std::min(played, live.def->frame_count - 1)
	                                       : played % live.def->frame_count)
	                      : 0;
	draw_light_frame(live.id, live.def->light, live.def->frame_start + frame, live.world_x, live.world_y,
	                 target, view);
}

void effect_player::draw_light_frame(std::string_view effect_id, const effect_light& resolved,
                                     int frame_index, double world_x, double world_y, renderer& target,
                                     const camera& view) const
{
	if (!resolved.present)
	{
		return;
	}
	const auto found = m_art.find(std::string(effect_id));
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
	// the SAME rect and pivot the sprite blits with, which is the whole reason the lightmap mirrors the
	// sheet: the light lands exactly where the art that makes it lands
	const float anchor_x = static_cast<float>(view.to_screen_x(world_x) + f.pivot_x);
	const float anchor_y = static_cast<float>(view.to_screen_y(world_y) + f.pivot_y);
	const rect source{f.x, f.y, f.width, f.height};
	const color base = resolved.tint.value_or(art.light.tint);

	// THE GLOW IS BUILT HERE, not baked. The texture holds the unblurred weight map, and the spread comes
	// from drawing it several times at growing size about its own centre, each step fainter - the sum is a
	// soft lobe that reaches WELL PAST the art, which a baked blur never could because it was confined to
	// the frame. Each step is a bigger quad, so the reach is bounded by nothing but the last step's scale.
	//
	// Each step's weight falls as 1/(k+1): the tight steps carry the core, the wide ones the skirt, so the
	// result has a bright middle fading outward rather than a flat disc. Normalised so the total is
	// level x gain however many steps there are - changing the step count re-shapes the glow without
	// re-tuning every effect's authored gain.
	// HOW THE SPREAD IS SHAPED. Two things it must not do, both found by eye:
	//  - it must not grow by a FRACTION of the frame, or a tall frame spreads tall. circle_berserk's sheet
	//    carries the rune AND the column rising off it, so a proportional grow ran the glow up the screen
	//    instead of out along the ground. Growth is in PIXELS, equal on every side.
	//  - it must FORESHORTEN. Light spreading across the ground is seen at an angle, so it is an ellipse,
	//    twice as wide as it is tall - a circular spread reads as spilling down-screen (user).
	// An AIRBORNE source is the exception and gets a circular spread: its glow is in the air around it, not
	// lying on the floor. The same derived height that decides the underlay decides this, so there is
	// nothing extra to author.
	const double base_height = resolved.height > 0.0 ? resolved.height : art.light.height_pixels;
	const double airborne = std::clamp(base_height / effect_pool_airborne_height, 0.0, 1.0);
	const auto vertical_rate =
		static_cast<float>(light_ground_iso_ratio + (1.0 - light_ground_iso_ratio) * airborne);
	double weight_total = 0.0;
	for (int step = 0; step < light_glow_steps; ++step)
	{
		weight_total += 1.0 / (step + 1);
	}
	for (int step = 0; step < light_glow_steps; ++step)
	{
		const float grow_x = static_cast<float>(step) * light_glow_spread;
		const float grow_y = grow_x * vertical_rate;
		const float w = static_cast<float>(f.width) + grow_x * 2.0f;
		const float h = static_cast<float>(f.height) + grow_y * 2.0f;
		// grow about the frame's own centre, so the field spreads outward evenly instead of off one corner
		const float x = anchor_x - grow_x;
		const float y = anchor_y - grow_y;
		// Spent as whole additive passes when it exceeds one 8-bit tint, so a bright light keeps its
		// COLOUR instead of clamping to white - the same overdrive the pools and lamp cores use.
		const double amount =
			static_cast<double>(level) * resolved.gain * (1.0 / (step + 1)) / weight_total;
		if (amount <= 0.0)
		{
			continue;
		}
		const int passes = std::max(1, static_cast<int>(std::ceil(amount)));
		const double share = amount / passes;
		const auto chan = [share](std::uint8_t c)
		{
			return static_cast<std::uint8_t>(std::clamp<long>(std::lround(c * share), 0, 255));
		};
		const color lit{chan(base.r), chan(base.g), chan(base.b), 255};
		for (int pass = 0; pass < passes; ++pass)
		{
			target.draw_tinted_scaled_additive(*art.light_map, source, x, y, w, h, lit);
		}
	}
}

bool effect_player::world_sprite_emits_light(std::size_t index) const
{
	const instance& live = m_instances[index];
	return live.def != nullptr && live.def->light.present;
}

void effect_player::preload_lights(renderer& target, asset_archives& archives)
{
	// AT THE LOADING SCREEN, not on first cast. The bake is a per-pixel scan plus eight blur passes over
	// every frame of every lit sheet, which is exactly the kind of work that must not land mid-fight the
	// first time a spell is thrown (design/effects.md 10c, lighting plan 10a).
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
	const auto art = m_art.find(std::string(effect_id));
	if (art == m_art.end() || art->second.light.frame_level.empty() ||
	    art->second.light.radius_pixels <= 0.0)
	{
		return false; // not loaded yet, or its own pixels never cleared the bar
	}
	const derived_light& derived = art->second.light;
	// THE FRAME'S OWN LEVEL is the envelope. design/effects.md 11a: a frame's counted mass IS the
	// ignite / burn / die-down curve, with nothing authored - fireball_impact runs 0.18 -> 1.00 -> 0.01.
	// Nothing here fades on a timer; the art says when it is bright.
	const int clamped = std::clamp(frame_index, 0, static_cast<int>(derived.frame_level.size()) - 1);
	const float level = derived.frame_level[static_cast<std::size_t>(clamped)];
	if (level <= 0.0f)
	{
		return false; // a dark frame emits nothing rather than a floor
	}
	out = light_emitter{};
	out.world_x = world_x;
	out.world_y = world_y;
	// HOW HIGH IT LIGHTS FROM. The derived height is where the art actually puts the source; an authored
	// one overrides it. A projectile in flight adds its own elevation on top, so a bolt lights from where
	// it really is. This must not be zero for a light meant to cast: shadow arbitration skips a
	// height-less emitter, so a ground-level light lights but throws nothing.
	const double base_height = resolved.height > 0.0 ? resolved.height : derived.height_pixels;
	out.height = base_height + elevation;
	out.depth_tile_y = static_cast<int>(std::floor(world_y / hb::shared::game::tile_pixels));
	out.depth_tile_x = static_cast<int>(std::floor(world_x / hb::shared::game::tile_pixels));
	out.shape = light_shape::radial;
	out.radius = derived.radius_pixels;
	out.radius_y = out.radius * light_ground_iso_ratio; // it lies on the ground like any other pool
	out.tint = resolved.tint.value_or(derived.tint);
	// GAIN is the one thing the art cannot say. The level is normalised to the sheet's own brightest
	// frame, so it carries shape and relative brightness but not how bright this effect should be
	// against the world - that is authored, and it is the second slider in the tool.
	// THE POOL IS AN UNDERLAY, not the light, AND ONLY AN AIRBORNE EFFECT NEEDS ONE. 11a measured why it
	// exists: a derived shape is upright where the art is, so something burning in the air leaves the
	// ground under it black. A ground-level effect has the opposite problem - a magic circle already lies
	// ON the floor, so its own pixels light it, and a pool underneath is a second light competing with the
	// real one (user, with a capture: "we are using the cone effect for the radial glow similar to the
	// lamps"). So the underlay follows the DERIVED HEIGHT: none at ground level, full once the source is
	// clearly in the air. Nothing to author - the art already said how high it sits.
	// It is also SOFT-EDGED: the beam tier's defined rim is a lamp's idiom, and under a flame it reads as
	// a crisp ring on the grass.
	const double airborne =
		std::clamp(base_height / effect_pool_airborne_height, 0.0, 1.0);
	out.intensity =
		static_cast<float>(level * resolved.gain * effect_pool_underlay_share * airborne);
	out.hard_edged = false;
	out.casts_shadow = resolved.casts_shadow;
	// NO visible source, unlike a lamp. That tier exists because the light layer only MULTIPLIES, so it
	// can never push a lamp's glass past the brightness its art was painted at - an effect is already
	// drawn ADDITIVELY over the composited world and over-exposes itself by construction. Adding a core
	// would paint a second white-hot dot on top of art that is the flare.
	out.visible_source = false;
	return out.intensity > 0.0f;
}

int effect_player::current_frame(const instance& live) const
{
	// play [frame_start, frame_start+frame_count) of the sheet. A split effect shares one sheet and only
	// spans its own sub-range; a whole-sheet effect covers all frames. A one-shot plays through once and
	// holds the last frame (it retires at the end); a preview loops.
	const int total = static_cast<int>(live.art->frames.size());
	const int start = std::clamp(live.def->frame_start, 0, total > 0 ? total - 1 : 0);
	const int count = std::clamp(live.def->frame_count, 1, total - start);
	const int elapsed_frames = static_cast<int>(live.elapsed * 1000.0 / live.def->frame_ms);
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
	const int total = static_cast<int>(live.art->frames.size());
	const int start = std::clamp(live.def->frame_start, 0, total > 0 ? total - 1 : 0);
	const int count = std::clamp(live.def->frame_count, 1, total - start);
	const int frame = start + static_cast<int>(live.elapsed * 1000.0 / live.def->frame_ms) % count;
	// preview instances sit on the ground (no elevation); draw_effect_shadow no-ops for a non-shadow effect
	draw_effect_shadow(live.id, frame, live.world_x, live.world_y, 0.0, target, view, projection);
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
		return; // not a shadow-casting effect
	}
	const auto art_it = m_art.find(std::string(id));
	if (art_it == m_art.end() || art_it->second.tex == nullptr || art_it->second.frames.empty())
	{
		return; // not preloaded
	}
	const loaded_effect& art = art_it->second;
	const int frame = std::clamp(frame_index, 0, static_cast<int>(art.frames.size()) - 1);
	const hb::shared::sprite_sheet::sprite_frame& f = art.frames[static_cast<std::size_t>(frame)];
	const rect source{f.x, f.y, f.width, f.height};
	// the sprite silhouette lands on the ground, shifted by the projection's per-height displacement times
	// the effect's elevation - so a higher effect throws its shadow further along the sun/moon direction
	const int dest_x = view.to_screen_x(ground_x) + f.pivot_x
	    + static_cast<int>(std::lround(elevation * projection.x_per_height));
	const int dest_y = view.to_screen_y(ground_y) + f.pivot_y
	    + static_cast<int>(std::lround(elevation * projection.y_per_height));
	// black tint at shadow darkness * the projection strength: the sprite's alpha becomes the shadow shape
	const auto alpha = static_cast<std::uint8_t>(
		std::lround(std::clamp(projection.strength, 0.0f, 1.0f) * shadow_darkness * 255.0f));
	target.draw_tinted(*art.tex, source, dest_x, dest_y, color{0, 0, 0, alpha});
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
	return it == m_defs.end() ? 70.0 : it->second.frame_ms;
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

bool effect_player::casts_shadow(std::string_view id) const
{
	const auto it = m_defs.find(std::string(id));
	return it != m_defs.end() && it->second.casts_shadow;
}

double effect_player::sprite_radius(std::string_view id) const
{
	const auto it = m_art.find(std::string(id));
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

void effect_player::draw_frame(renderer& target, const camera& view, std::string_view id, int frame_index,
                               double world_x, double world_y, blend_mode blend,
                               const std::optional<color>& tint_override) const
{
	const auto it = m_art.find(std::string(id));
	if (it == m_art.end())
	{
		return; // not preloaded - the spell must preload the effects it composes
	}
	draw_one(target, view, it->second, frame_index, world_x, world_y, blend, tint_override);
}

} // namespace hb::client
