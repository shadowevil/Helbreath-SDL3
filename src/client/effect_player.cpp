#include "effect_player.h"

#include "asset_archives.h"
#include "camera.h"
#include "renderer.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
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

// A follow_brightest_pixel light tracks the centre of a frame's bright CORE, not one stray hot pixel: the
// brightness-weighted centroid of every pixel at or above this fraction of the frame's peak brightness.
constexpr float bright_core_share = 0.80f;

// Frame-local pixel position of a frame's bright core (see bright_core).
struct core_point
{
	double x;
	double y;
};

// The brightness-weighted centroid of frame `f`'s brightest cluster, in FRAME-LOCAL pixels. Brightness is
// luminance folded with alpha (a transparent pixel emits no light). Falls back to the frame centre for a
// frame with no lit pixels. Scanned once per frame at load, so the render-time lookup is a plain index.
core_point bright_core(const std::vector<std::uint8_t>& rgba, int sheet_w,
                       const hb::shared::sprite_sheet::sprite_frame& f)
{
	const auto lum_at = [&](int x, int y)
	{
		const std::size_t p = (static_cast<std::size_t>(f.y + y) * sheet_w + (f.x + x)) * 4;
		const float alpha = rgba[p + 3] / 255.0f;
		return (0.299f * rgba[p] + 0.587f * rgba[p + 1] + 0.114f * rgba[p + 2]) * alpha;
	};
	float peak = 0.0f;
	for (int y = 0; y < f.height; ++y)
	{
		for (int x = 0; x < f.width; ++x)
		{
			peak = std::max(peak, lum_at(x, y));
		}
	}
	if (peak <= 0.0f)
	{
		return {f.width / 2.0, f.height / 2.0}; // empty frame - ride the light on its centre
	}
	const float floor = peak * bright_core_share;
	double weight = 0.0;
	double sum_x = 0.0;
	double sum_y = 0.0;
	for (int y = 0; y < f.height; ++y)
	{
		for (int x = 0; x < f.width; ++x)
		{
			const float lum = lum_at(x, y);
			if (lum < floor)
			{
				continue;
			}
			weight += lum;
			sum_x += lum * x;
			sum_y += lum * y;
		}
	}
	return weight > 0.0 ? core_point{sum_x / weight, sum_y / weight}
	                    : core_point{f.width / 2.0, f.height / 2.0};
}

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
		if (record.contains("light")) // an elliptical ground pool the effect emits while it plays
		{
			const nlohmann::json& light = record.at("light");
			def.light.enabled = true;
			def.light.radius_x_tiles = light.value("radius_x", 4.0f);
			def.light.radius_y_tiles = light.value("radius_y", 2.0f);
			def.light.intensity = light.value("intensity", 1.0f);
			def.light.flicker = light.value("flicker", 0.0f);
			def.light.follow_brightest_pixel = light.value("follow_brightest_pixel", false);
			if (const auto tint = light.find("tint"); tint != light.end() && tint->is_array() && tint->size() >= 3)
			{
				def.light.tint = color{(*tint)[0].get<std::uint8_t>(), (*tint)[1].get<std::uint8_t>(),
				                       (*tint)[2].get<std::uint8_t>(), 255};
			}
		}
		if (const auto opt = record.find("one_per_tile"); opt != record.end() && opt->is_boolean())
		{
			def.one_per_tile = opt->get<bool>();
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
		// A light source does not occlude light: fire brightens the ground under it rather than darkening
		// it. The combination is almost always a mistake, so say so.
		if (def.light.enabled && def.casts_shadow)
		{
			log::warning("effect '{}' both emits light and casts a shadow - a light source should not "
			             "occlude light", id);
		}
		m_ids.push_back(id);
		m_defs.emplace(id, std::move(def));
	}
	std::sort(m_ids.begin(), m_ids.end());
	log::info("effects: loaded {} effect(s) from {}", m_ids.size(), manifest_path);
	return !m_ids.empty();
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
	// a follow_brightest_pixel light needs each frame's bright-core offset; scan the pixels once here, only
	// when the effect opts in - so most effects (and any big sheet that never follows) pay nothing.
	if (def.light.enabled && def.light.follow_brightest_pixel)
	{
		art.brightest_offsets.reserve(sheet.frames.size());
		for (const hb::shared::sprite_sheet::sprite_frame& f : sheet.frames)
		{
			const core_point core = bright_core(sheet.rgba, sheet.width, f);
			art.brightest_offsets.push_back(frame_offset{f.pivot_x + core.x, f.pivot_y + core.y});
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
	if (def_it == m_defs.end() || !def_it->second.casts_shadow || def_it->second.light.enabled)
	{
		return; // not a shadow-casting effect (or it emits light - it makes light, not a shadow)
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
	// the sprite silhouette lands on the ground, shifted by the light's per-height displacement times the
	// effect's elevation - so a higher effect throws its shadow further along the sun/moon direction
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

const effect_player::light_spec& effect_player::light_of(std::string_view id) const
{
	static const light_spec none;
	const auto it = m_defs.find(std::string(id));
	return it == m_defs.end() ? none : it->second.light;
}

bool effect_player::light_follow_offset(std::string_view id, int frame_index, double& dx, double& dy) const
{
	const auto it = m_art.find(std::string(id));
	if (it == m_art.end() || it->second.brightest_offsets.empty())
	{
		return false; // not loaded, or this effect's light does not follow the core
	}
	const std::vector<frame_offset>& offsets = it->second.brightest_offsets;
	const int last = static_cast<int>(offsets.size()) - 1;
	const frame_offset& off = offsets[static_cast<std::size_t>(std::clamp(frame_index, 0, last))];
	dx = off.x;
	dy = off.y;
	return true;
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

void effect_player::collect_lights(std::vector<live_light>& out) const
{
	for (const instance& live : m_instances)
	{
		if (live.def == nullptr || !live.def->light.enabled)
		{
			continue;
		}
		const light_spec& spec = live.def->light;
		// by default a preview instance sits on the ground: emitter and pool coincide at the anchor. A
		// follow_brightest_pixel light instead rides the current frame's bright core - the emitter tracks
		// the hotspot (and lifts with it) while the pool stays on the ground directly below.
		double emit_x = live.world_x;
		double emit_y = live.world_y;
		double altitude = 0.0;
		double dx = 0.0;
		double dy = 0.0;
		if (spec.follow_brightest_pixel && live.art != nullptr
		    && light_follow_offset(live.id, current_frame(live), dx, dy))
		{
			emit_x = live.world_x + dx;
			emit_y = live.world_y + dy;
			altitude = -dy; // dy is negative when the core sits above the anchor -> positive height
		}
		out.push_back(live_light{emit_x, emit_y, live.world_y, altitude, spec.radius_x_tiles,
		                         spec.radius_y_tiles, spec.intensity, spec.tint, spec.flicker});
	}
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
