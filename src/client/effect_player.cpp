#include "effect_player.h"

#include "asset_archives.h"
#include "camera.h"
#include "renderer.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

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
		doc = nlohmann::json::parse(bytes);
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
		if (record.contains("light")) // an elliptical ground pool the effect emits while it plays
		{
			const nlohmann::json& light = record.at("light");
			def.light.enabled = true;
			def.light.radius_x_tiles = light.value("radius_x", 4.0f);
			def.light.radius_y_tiles = light.value("radius_y", 2.0f);
			def.light.intensity = light.value("intensity", 1.0f);
			def.light.flicker = light.value("flicker", 0.0f);
			if (const auto tint = light.find("tint"); tint != light.end() && tint->is_array() && tint->size() >= 3)
			{
				def.light.tint = color{(*tint)[0].get<std::uint8_t>(), (*tint)[1].get<std::uint8_t>(),
				                       (*tint)[2].get<std::uint8_t>(), 255};
			}
		}
		const std::string blend_name = record.value("blend", std::string("add"));
		def.default_blend = blend_name == "none"    ? blend_mode::none
		                    : blend_name == "blend" ? blend_mode::alpha
		                                            : blend_mode::additive;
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
                             double world_x, double world_y, blend_mode blend) const
{
	if (art.tex == nullptr || art.frames.empty())
	{
		return;
	}
	constexpr color full{255, 255, 255, 255};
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
		target.draw(*art.tex, source, dest_x, dest_y); // as-is: the sheet's own RGBA, no change
		break;
	}
}

void effect_player::world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const
{
	world_x = m_instances[index].world_x;
	world_y = m_instances[index].world_y;
}

void effect_player::draw_world_sprite(std::size_t index, renderer& target, const camera& view) const
{
	const instance& live = m_instances[index];
	if (live.art == nullptr || live.art->frames.empty())
	{
		return;
	}
	const int total = static_cast<int>(live.art->frames.size());
	// play [frame_start, frame_start+frame_count) of the sheet. A split effect shares one sheet and only
	// spans its own sub-range; a whole-sheet effect covers all frames. A one-shot plays through once and
	// holds the last frame (it retires at the end); a preview loops.
	const int start = std::clamp(live.def->frame_start, 0, total > 0 ? total - 1 : 0);
	const int count = std::clamp(live.def->frame_count, 1, total - start);
	const int elapsed_frames = static_cast<int>(live.elapsed * 1000.0 / live.def->frame_ms);
	const int frame = start + (live.one_shot ? std::min(elapsed_frames, count - 1) : elapsed_frames % count);
	draw_one(target, view, *live.art, frame, live.world_x, live.world_y, live.blend);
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

void effect_player::collect_lights(std::vector<live_light>& out) const
{
	for (const instance& live : m_instances)
	{
		if (live.def == nullptr || !live.def->light.enabled)
		{
			continue;
		}
		const light_spec& spec = live.def->light;
		// preview instances sit on the ground (no launch height): the emitter and the pool coincide
		out.push_back(live_light{live.world_x, live.world_y, live.world_y, 0.0, spec.radius_x_tiles,
		                         spec.radius_y_tiles, spec.intensity, spec.tint, spec.flicker});
	}
}

void effect_player::draw_frame(renderer& target, const camera& view, std::string_view id, int frame_index,
                               double world_x, double world_y, blend_mode blend) const
{
	const auto it = m_art.find(std::string(id));
	if (it == m_art.end())
	{
		return; // not preloaded - the spell must preload the effects it composes
	}
	draw_one(target, view, it->second, frame_index, world_x, world_y, blend);
}

} // namespace hb::client
