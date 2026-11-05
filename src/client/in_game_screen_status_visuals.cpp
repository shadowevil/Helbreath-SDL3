#include "in_game_screen.h"
#include "world_colors.h"

#include "ui_math.h" // round_px
#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "renderer.h"
#include "sprite.h"

#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The in-game screen's status visuals: auras, static electricity, body overlays, the key audit and status preview.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace units = hb::shared::units;

	//=============================================================================
	// Status auras (spells.md 4.39, spell_rendering.md D.4): stateless, drawn at the entity's current position
	// from a global frame counter, so they follow, die with the entity and pulse in unison.
	//=============================================================================

	const in_game_screen::status_aura_art* in_game_screen::aura_art_of(const std::string& display_id,
	                                                                   std::string_view& out_key)
	{
		if (const auto found = m_status_aura_art.find(display_id); found != m_status_aura_art.end())
		{
			out_key = found->first;
			// frame_count 0 is the NEGATIVE memo (see below) - a key effects.json does not carry, remembered
			// so the failed lookup and its warning happen once rather than sixty times a second
			return found->second.frame_count > 0 ? &found->second : nullptr;
		}
		// First sight of this aura: its effects.json lookups (string-keyed, allocating) run once.
		status_aura_art art;
		int frame_start = -1;
		int frame_count = -1;
		m_effects.window_of(display_id, frame_start, frame_count);
		if (frame_start < 0 || frame_count <= 0)
		{
			// No such effect: draw nothing, but say so once, since a mis-keyed aura looks like no aura on screen.
			hb::log::warning("status aura: no effect '{}' in effects.json - that status draws no aura",
			                 display_id);
			art.frame_count = 0;
			const auto refused = m_status_aura_art.emplace(display_id, art);
			out_key = refused.first->first;
			return nullptr;
		}
		art.frame_start = frame_start;
		art.frame_count = frame_count;
		art.frame_ms = std::max(1.0, m_effects.frame_ms(display_id));
		art.blend = m_effects.default_blend(display_id);
		art.puff = m_effects.puff_trail_of(display_id);
		// Load the sheet once; draw_frame is a silent no-op for art never loaded.
		m_effects.preload(display_id, m_context.target, m_context.archives);
		// The ground line is a FLOOR: only a sheet whose ink floats entirely above it is pulled down.
		// Derived rather than transcribed; it lands within a few px of 1999's per-sheet offsets (spells.md 4.43).
		int ink_top = 0;
		int ink_bottom = 0;
		if (m_effects.frame_extent_y(display_id, art.frame_start, art.frame_count, ink_top, ink_bottom))
		{
			art.ink_bottom = ink_bottom;
			art.ground_offset_y = std::max(0, aura_ground_line - ink_bottom);
		}
		// The horizontal offset centres the sheet's ink on the anchor; it matches 1999's hand-typed x to 1 px.
		// Truncating division on purpose: it lands 75/100/0 against 1999's 75/101/0.
		int ink_left = 0;
		int ink_right = 0;
		if (m_effects.frame_extent_x(display_id, art.frame_start, art.frame_count, ink_left, ink_right))
		{
			art.center_offset_x = -(ink_left + ink_right) / aura_center_divisor;
		}
		const auto inserted = m_status_aura_art.emplace(display_id, art);
		out_key = inserted.first->first;
		return &inserted.first->second;
	}

	void in_game_screen::push_status_auras(const hb::shared::game::entity& subject, bool is_player,
	                                       std::span<const hb::shared::net::active_status_entry> statuses,
	                                       int band, std::uint8_t fade_alpha, double extra_seconds,
	                                       std::vector<draw_item>& items)
	{
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			// Only the status cache can say what the id is; a miss draws nothing rather than a guess.
			const hb::shared::net::status_effect_cache_row* row = m_context.content.status_effect_of(
				live.status_effect_id);
			if (row == nullptr)
			{
				continue; // unknown to the cache - the resource has not been delivered yet
			}
			// The authored presentation, looked up first because it can choose the sheet as well as place it.
			const status_overlay* authored = m_status_overlays.find(row->internal_name);
			// Static electricity rides the same record but draws after the light layer; a corpse carries none.
			if (authored != nullptr && authored->has_static && band != corpse_draw_band)
			{
				m_status_statics.push_back(status_static_draw{&subject, is_player, &authored->static_charge,
				                                              static_cast<double>(fade_alpha) / entity_opaque_alpha});
			}
			// The server's sheet wins; the authored one only fills a blank column (spells.md 4.53).
			const std::string& sheet_id = !row->display_id.empty() ? row->display_id
			                              : authored != nullptr   ? authored->aura_effect
			                                                      : row->display_id;
			if (sheet_id.empty())
			{
				continue; // a status that authors no aura on either side - still the common case
			}
			std::string_view key;
			const status_aura_art* art = aura_art_of(sheet_id, key);
			if (art == nullptr)
			{
				continue;
			}
			if (art->puff != nullptr)
			{
				// A puff-trail display (HB-0409): the host leaves puffs behind, and no ring is drawn. A corpse
				// leaves none; the puffs already left finish their own fade.
				if (band != corpse_draw_band)
				{
					emit_status_puffs(subject, is_player, key, *art->puff, extra_seconds);
				}
				continue;
			}
			// Ground, overhead or body; no record means ground. Ground and body differ only in the tie.
			const status_aura_anchor anchor = authored != nullptr ? authored->aura_anchor
			                                                     : status_aura_anchor::ground;
			const bool overhead = anchor == status_aura_anchor::overhead;
			const bool over_entity = anchor != status_aura_anchor::ground;
			draw_item d;
			d.draw_band = band; // the body's own plane, so the ring never floats out from under a corpse
			d.tile_y = subject.tile_y();
			d.tile_x = subject.tile_x();
			// A ring is a decal the entity stands in front of; overhead and body take the air tie and draw over it.
			d.tie = over_entity ? air_draw_tie : ground_draw_tie;
			d.aura_index = static_cast<int>(m_status_auras.size());
			items.push_back(d);
			// Overhead hangs the sheet's lowest ink on this entity's silhouette top (1999's per-type height, derived).
			// Body takes the ground branch, so test `overhead`, not `over_entity`.
			const int offset_y = overhead ? m_hitmask.silhouette_top(subject, is_player) - art->ink_bottom
			                              : art->ground_offset_y;
			// AND ITS COLOUR-MOD, from the same authored record. Absent on all but the ward that shares its
			// sheet with another (statuses.json `aura_tint`), so nothing that already drew moves a pixel.
			std::optional<color> tint;
			if (authored != nullptr && authored->has_aura_tint)
			{
				tint = authored->aura_tint;
			}
			m_status_auras.push_back(status_aura_draw{&subject, art, key, offset_y, tint, fade_alpha});
		}
	}

	void in_game_screen::draw_status_aura(renderer& target, const draw_item& item, double extra_seconds)
	{
		const status_aura_draw& aura = m_status_auras[static_cast<std::size_t>(item.aura_index)];
		if (aura.subject == nullptr || aura.art == nullptr || aura.alpha == 0)
		{
			return;
		}
		if (aura.ability_aura_kind >= 0)
		{
			draw_ability_aura(target, aura, extra_seconds);
			return;
		}
		// THE GLOBAL CLOCK, not a per-entity one - see m_status_aura_seconds. The modulo is taken in 64-bit
		// because this counter runs for the whole session and a 32-bit millisecond count is only 24 days.
		const auto elapsed_ms = static_cast<std::int64_t>(m_status_aura_seconds * units::milliseconds_per_second);
		const auto step = static_cast<std::int64_t>(elapsed_ms / aura.art->frame_ms);
		const int frame = aura.art->frame_start +
		                  static_cast<int>(step % static_cast<std::int64_t>(aura.art->frame_count));
		// the entity's LIVE interpolated foot point, the same one its body is drawn at, so the ring slides
		// with a walking player instead of snapping tile to tile
		const world_point center = entity_render_center(*aura.subject, extra_seconds, tile_pixels);
		// Placed and centred on the entity, frame pivots intact, tinted by the authored colour-mod
		// and faded with the body (spells.md 4.79).
		m_effects.draw_frame(target, m_camera, aura.effect_id, frame, center.x + aura.art->center_offset_x,
		                     center.y + aura.offset_y, aura.art->blend, aura.tint, aura.alpha);
	}

	// HB-0869: the wearer's special-ability aura - its own clock (1999's step), additive, no ground or centring
	// correction (the frame pivots place it).
	void in_game_screen::draw_ability_aura(renderer& target, const status_aura_draw& aura, double extra_seconds)
	{
		const auto since_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - aura.ability_aura_since).count();
		const int frame = aura.art->frame_start +
		                  ability_aura_frame(static_cast<std::uint8_t>(aura.ability_aura_kind), since_ms,
		                                     aura.art->frame_count);
		const world_point center = entity_render_center(*aura.subject, extra_seconds, tile_pixels);
		m_effects.draw_frame(target, m_camera, aura.effect_id, frame, center.x, center.y,
		                     effect_player::blend_mode::additive, aura.tint, aura.alpha);
	}

	//=============================================================================
	// Special-ability auras (HB-0869): 1999's dynamic-object effect on the wearer (Client/MapData.cpp:1515-1526,
	// 1656-1666). The frame steps once per ability_aura_step_ms; the sheet's frames are 0..total, and past the last the
	// loop restarts at loop_from.
	//=============================================================================

	namespace
	{
		constexpr std::int64_t ability_aura_step_ms = 100;         // 1999's dynamic-object update gate (> 100 ms)
		constexpr int ability_aura_attack_last_frame = 13;         // m_iEffectTotalFrame, type 1
		constexpr int ability_aura_attack_loop_from = 4;           // type 1 loops back to frame 4
		constexpr int ability_aura_protect_last_frame = 11;        // m_iEffectTotalFrame, type 2
		constexpr int ability_aura_protect_loop_from = 3;          // type 2 loops back to frame 3
		// effects.json ids of the 1999 effect5.pak entries 3 and 4 (Game.cpp:4066-4069: effect sprites 26 and 27)
		constexpr std::string_view ability_aura_attack_effect = "special_ability_attack_aura";
		constexpr std::string_view ability_aura_protect_effect = "special_ability_protect_aura";
	} // namespace

	int in_game_screen::ability_aura_frame(std::uint8_t aura, std::int64_t elapsed_ms, int frame_count)
	{
		const bool attack = aura == static_cast<std::uint8_t>(hb::shared::net::special_ability_aura::attack);
		const int last = attack ? ability_aura_attack_last_frame : ability_aura_protect_last_frame;
		const int loop_from = attack ? ability_aura_attack_loop_from : ability_aura_protect_loop_from;
		const auto step = std::max<std::int64_t>(0, elapsed_ms) / ability_aura_step_ms;
		const int frame = step <= last
		                      ? static_cast<int>(step)
		                      : loop_from + static_cast<int>((step - last - 1) % (last - loop_from + 1));
		return std::clamp(frame, 0, std::max(0, frame_count - 1));
	}

	const in_game_screen::ability_aura_sheet* in_game_screen::ability_aura_sheet_of(std::uint8_t aura)
	{
		namespace net = hb::shared::net;
		const bool attack = aura == static_cast<std::uint8_t>(net::special_ability_aura::attack);
		const bool protect = aura == static_cast<std::uint8_t>(net::special_ability_aura::protect);
		if (!attack && !protect)
		{
			return nullptr;
		}
		ability_aura_sheet& sheet = m_ability_aura_sheets[attack ? 0 : 1];
		if (!sheet.resolved)
		{
			// once: the lookup allocates, and a miss is remembered rather than retried every frame
			sheet.art = aura_art_of(std::string{attack ? ability_aura_attack_effect : ability_aura_protect_effect},
			                        sheet.key);
			sheet.lit = sheet.art != nullptr && m_effects.light_for(sheet.key) != nullptr;
			sheet.resolved = true;
		}
		return &sheet;
	}

	void in_game_screen::ability_aura_layer::world_sprite_anchor(std::size_t index, double& world_x,
	                                                             double& world_y) const
	{
		world_x = m_instances[index].world_x;
		world_y = m_instances[index].world_y;
	}

	bool in_game_screen::ability_aura_layer::world_sprite_emits_light(std::size_t index) const
	{
		return m_effects.light_for(m_instances[index].effect) != nullptr;
	}

	bool in_game_screen::ability_aura_layer::world_sprite_light(std::size_t index, light_emitter& out) const
	{
		const instance& live = m_instances[index];
		const effect_player::effect_light* light = m_effects.light_for(live.effect);
		if (light == nullptr || !m_effects.light_emitter_for(live.effect, *light, live.frame, live.world_x,
		                                                     live.world_y, 0.0, out))
		{
			return false;
		}
		// the veil fades the emitter; the lightmap tiers draw_world_light blits take no alpha (accepted)
		out.intensity *= static_cast<float>(live.alpha) / entity_opaque_alpha;
		return true;
	}

	void in_game_screen::ability_aura_layer::draw_world_light(std::size_t index, renderer& target,
	                                                          const camera& view,
	                                                          effect_player::light_tier tier) const
	{
		const instance& live = m_instances[index];
		if (const effect_player::effect_light* light = m_effects.light_for(live.effect); light != nullptr)
		{
			m_effects.draw_light_frame(live.effect, *light, live.frame, live.world_x, live.world_y, target, view, tier);
		}
	}

	void in_game_screen::ability_aura_layer::draw_world_sprite(std::size_t index, renderer& target,
	                                                           const camera& view) const
	{
		const instance& live = m_instances[index];
		m_effects.draw_frame(target, view, live.effect, live.frame, live.world_x, live.world_y,
		                     effect_player::blend_mode::additive, {}, live.alpha);
	}

	void in_game_screen::push_ability_aura(const hb::shared::game::entity& subject, std::uint8_t aura,
	                                       std::chrono::steady_clock::time_point since, int band,
	                                       std::uint8_t fade_alpha, std::vector<draw_item>& items)
	{
		namespace net = hb::shared::net;
		if (aura == static_cast<std::uint8_t>(net::special_ability_aura::none) || fade_alpha == 0)
		{
			return;
		}
		const ability_aura_sheet* sheet = ability_aura_sheet_of(aura);
		if (sheet == nullptr || sheet->art == nullptr || sheet->lit)
		{
			return; // a lit aura draws and lights through m_ability_auras (gather_worn_glow_lights)
		}
		const status_aura_art* art = sheet->art;
		const std::string_view key = sheet->key;
		draw_item d;
		d.draw_band = band;
		d.tile_y = subject.tile_y();
		d.tile_x = subject.tile_x();
		d.tie = air_draw_tie; // over the wearer, as 1999 drew it after the body
		d.aura_index = static_cast<int>(m_status_auras.size());
		items.push_back(d);
		status_aura_draw draw{&subject, art, key, 0, std::nullopt, fade_alpha};
		draw.ability_aura_kind = static_cast<int>(aura);
		draw.ability_aura_since = since;
		m_status_auras.push_back(draw);
	}

	//=============================================================================
	// Status puffs (HB-0409): a puff-trail display leaves staggered, fading puffs of its art on the tiles its host
	// walked, each fixed where it was left. The emitter lives while the host carries the status; the puffs outlive it.
	//=============================================================================

	void in_game_screen::emit_status_puffs(const hb::shared::game::entity& subject, bool is_player,
	                                       std::string_view effect_id, const puff_trail_spec& spec,
	                                       double extra_seconds)
	{
		const double now = m_status_aura_seconds;
		if (!m_puffs.due(subject.id(), effect_id, spec, now))
		{
			return;
		}
		const std::string id(effect_id);
		int frame_start = 0;
		int frame_count = 1;
		m_effects.window_of(id, frame_start, frame_count);
		// The art's own widest frame is the yardstick: the cloud is scaled so that size becomes the host's.
		const double reference = std::max(1.0, 2.0 * m_effects.sprite_radius(id));
		const entity_hitmask::silhouette_box box = m_hitmask.silhouette_bounds(subject, is_player);
		const int host_width = box.valid ? box.right - box.left : tile_pixels;
		const int host_height = box.valid ? box.bottom - box.top : tile_pixels;
		double fit = reference; // the cloud's edge in world px: native for `art`, the host's art bounds for `host`
		if (spec.size == puff_trail_spec::size_mode::host)
		{
			fit = static_cast<double>(std::max(1, std::max(host_width, host_height)));
		}
		fit *= spec.size_scale;
		// Left where the host is DRAWN right now - its interpolated foot point mid-glide, in world px - and kept
		// fixed there, so a walking host lays a trail. `anchor_to: tile` snaps it to the tile's centre instead.
		world_point foot = entity_render_center(subject, extra_seconds, tile_pixels);
		if (spec.anchor_to == puff_trail_spec::anchor_to_mode::tile)
		{
			foot = world_point{subject.tile_x() * static_cast<double>(tile_pixels) + tile_pixels / 2.0,
			                   subject.tile_y() * static_cast<double>(tile_pixels) + tile_pixels / 2.0};
		}
		puff_request request;
		request.host_id = subject.id();
		request.effect_id = effect_id;
		request.spec = &spec;
		request.tile_x = static_cast<int>(std::floor(foot.x / tile_pixels));
		request.tile_y = static_cast<int>(std::floor(foot.y / tile_pixels));
		request.world_x = foot.x;
		request.world_y = foot.y;
		request.scale = fit / reference;
		request.reference = reference;
		request.rise_total_px = spec.rise_px + spec.rise_host_share * static_cast<double>(host_height);
		request.frame_start = frame_start;
		request.frame_count = frame_count;
		request.frame_ms = std::max(1.0, m_effects.frame_ms(id));
		request.now_seconds = now;
		m_puffs.spawn(request);
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::visual_effect, "puff_spawned", [&](journal_fields& fields)
		{
			fields.add("host", subject.id()).add("display", id).add("tile_x", request.tile_x)
			      .add("tile_y", request.tile_y).add("size_px", round_px(fit));
		});
#endif
	}

	void in_game_screen::draw_status_puff(renderer& target, const draw_item& item, double extra_seconds)
	{
		const puff& left = m_puffs.at(static_cast<std::size_t>(item.puff_index));
		const double age_ms = (m_status_aura_seconds + extra_seconds - left.born_seconds) * units::milliseconds_per_second;
		const std::uint8_t alpha = left.spec.alpha_at(age_ms);
		if (alpha == 0)
		{
			return;
		}
		// The art plays through its window over the puff's life, like any looping effect.
		const auto step = static_cast<std::int64_t>(age_ms / left.frame_ms);
		const int frame = left.frame_start + static_cast<int>(step % static_cast<std::int64_t>(left.frame_count));
		// Grown and lifted on the eased clock, from the spawn point: the box edge is the art's widest frame times the scale.
		const double eased = left.spec.eased_at(age_ms);
		const double scale = left.scale * (left.spec.scale_start + (left.spec.scale_end - left.spec.scale_start) * eased);
		const double box_edge = left.reference * scale;
		const double rise = left.rise_total_px * eased;
		// feet: the cloud's bottom edge stays on the foot point (less the rise) as it grows up from there;
		// centre: it rests on the ground at its base size and grows about its own middle
		const double centre_y = left.spec.anchor == puff_trail_spec::anchor_mode::feet
		                            ? left.world_y - rise - box_edge / 2.0
		                            : left.world_y - left.reference * left.scale / 2.0 - rise;
		m_effects.draw_frame_scaled(target, m_camera, left.effect_id, frame, left.world_x, centre_y, scale,
		                            m_effects.default_blend(left.effect_id), left.spec.tint, alpha);
	}

	//=============================================================================
	// Static electricity on a body draws after the light layer so night cannot dim it,
	// through the depth compare at the body's row so a nearer sprite still cuts it.
	//=============================================================================

	void in_game_screen::draw_status_statics(renderer& target, double extra_seconds, bool depth_lit_wanted,
	                                         int depth_view_tile_y)
	{
		// A floor on the measured height, for art the hit masks cannot resolve - silhouette_top then returns a
		// safe default that can sit at the foot, and static over a body with no height would draw nothing at all.
		constexpr double min_body_height = tile_pixels;
		const double seconds = m_status_aura_seconds + extra_seconds;
		for (const status_static_draw& crackle : m_status_statics)
		{
			if (crackle.subject == nullptr || crackle.spec == nullptr || crackle.strength <= 0.0)
			{
				continue;
			}
			const world_point foot = entity_render_center(*crackle.subject, extra_seconds, tile_pixels);
			// silhouette_top is NEGATIVE above the foot, so the height is its negation - measured off the current
			// animation frame, so the web follows a body that crouches or rears
			const double body_height =
				std::max(min_body_height,
				         -static_cast<double>(m_hitmask.silhouette_top(*crackle.subject, crackle.is_player)));
			const bool depth_lit =
				depth_lit_wanted
				&& target.begin_depth_lit(
					static_cast<float>(depth_row_biased(foot.y / tile_pixels, depth_view_tile_y)), pool_depth_softness);
			m_static_electricity.draw(target, m_camera, *crackle.spec,
			                          static_roots::over_body(*crackle.spec, foot, body_height),
			                          crackle.subject->id(), seconds, crackle.strength);
			if (depth_lit)
			{
				target.end_depth_lit();
			}
		}
	}

	//=============================================================================
	// Status body overlays (spells.md 4.47, 4.50, 4.53, 4.76): one winning treatment plus a translucent veil,
	// the veil dissolving the treated body as a whole; the model table lives in status_overlays.h.
	//=============================================================================

	void in_game_screen::advance_status_overlay(
		std::span<const hb::shared::net::active_status_entry> statuses, std::uint32_t revision,
		std::chrono::steady_clock::time_point received_at, status_body_layer layer, bool dead,
		status_overlay_fade& fade, double step_seconds) const
	{
		const status_overlay* winner = nullptr;
		const hb::shared::net::active_status_entry* winning_entry = nullptr;
		for (const hb::shared::net::active_status_entry& live : statuses)
		{
			// the same resolution the aura makes, and for the same reason: the wire carries a bare integer,
			// and a cache miss means the resource has not arrived yet - so draw nothing rather than guess
			const hb::shared::net::status_effect_cache_row* row =
				m_context.content.status_effect_of(live.status_effect_id);
			if (row == nullptr || row->internal_name.empty())
			{
				continue;
			}
			const status_overlay* authored = m_status_overlays.find(row->internal_name);
			if (authored == nullptr || !authored->treats_body() || authored->layer() != layer)
			{
				// Only body treatments compete, and only against records on the same layer.
				continue;
			}
			// HIGHEST PRIORITY WINS OUTRIGHT - see status_overlays.h. Strictly greater, so a tie keeps the
			// one the server listed first rather than the last one scanned.
			if (winner == nullptr || authored->priority > winner->priority)
			{
				winner = authored;
				winning_entry = &live;
			}
		}

		// The fade target: 1 while a tinting status is on, following its countdown tail so it ebbs by expiry.
		double target = 0.0;
		if (winner != nullptr && winning_entry != nullptr)
		{
			// ADOPT THE WINNER'S COLOUR AND ITS RAMPS. On a swap the level is deliberately NOT reset: two
			// statuses handing over should change hue, not blink through transparent.
			fade.overlay = winner->overlay;
			// The whole treatment travels together; one record wins each layer (spells.md 4.53, 4.76).
			fade.model = winner->model;
			fade.offset_r = winner->offset_r;
			fade.offset_g = winner->offset_g;
			fade.offset_b = winner->offset_b;
			fade.casts_shadow = winner->casts_shadow;
			fade.body_alpha = winner->body_alpha;
			// AND ITS RIPPLE (spells.md 4.80). It carries no phase to disturb on a swap - it waves on the ambient
			// clock - so a veil handing over changes how far the rows move and never jumps them to a new point.
			fade.ripple = winner->ripple;
			// AND ITS LIGHT, for the same reason: it is part of the look, and it has to outlive the status so the
			// pool ebbs with the glow rather than going out under it.
			fade.light = winner->light;
			fade.priority = winner->priority;
			fade.fade_in_seconds = winner->fade_in_seconds;
			fade.fade_out_seconds = winner->fade_out_seconds;
			// Re-seed the absolute deadline only when the server spoke or the winner changed; a stall cannot skew it.
			if (fade.seeded_revision != revision || fade.status_id != winning_entry->status_effect_id)
			{
				fade.seeded_revision = revision;
				fade.status_id = winning_entry->status_effect_id;
				// 0 on the wire means "no duration" - a status that holds until it is removed
				fade.timed = winning_entry->remaining_ms > 0;
				fade.expires_at = received_at + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
					std::chrono::duration<double>(static_cast<double>(winning_entry->remaining_ms) /
				                                  units::milliseconds_per_second));
			}
			const double remaining_seconds =
				fade.timed ? std::max(0.0, std::chrono::duration<double>(
				                               fade.expires_at - std::chrono::steady_clock::now())
				                               .count())
				           : -1.0;
			target = remaining_seconds < 0.0
				         ? 1.0 // no countdown: hold at full and let the removal drive the ebb
				         : std::min(1.0, remaining_seconds / std::max(min_status_fade_seconds,
				                                                     fade.fade_out_seconds));
		}

		// One line for both endings: expiry walks the target down, early removal drops it to 0.
		const double rate_seconds = target > static_cast<double>(fade.level)
			                            ? std::max(min_status_fade_seconds, fade.fade_in_seconds)
			                            : std::max(min_status_fade_seconds, fade.fade_out_seconds);
		const double step = step_seconds / rate_seconds;
		const double level = static_cast<double>(fade.level);
		fade.level = static_cast<float>(std::clamp(
			level + std::clamp(target - level, -step, step), 0.0, 1.0));
		// A dead body shows only what it was sent (spells.md 4.79): a layer that left the set drops at once.
		if (winner == nullptr && (dead || fade.level <= 0.0f))
		{
			fade = status_overlay_fade{}; // ebbed out, or on a corpse, with nothing on the entity: "never had one"
		}
	}

	color in_game_screen::status_tint_of(const status_overlay_fade& fade)
	{
		if (fade.overlay.a == 0 || fade.level <= 0.0f)
		{
			return world_colors::no_tint;
		}
		color tint = fade.overlay;
		tint.a = static_cast<std::uint8_t>(std::lround(static_cast<float>(fade.overlay.a) * fade.level));
		return tint;
	}

	void in_game_screen::status_offsets_of(const status_overlay_fade& fade, int& out_r, int& out_g,
	                                       int& out_b)
	{
		if (fade.level <= 0.0f)
		{
			out_r = 0;
			out_g = 0;
			out_b = 0;
			return;
		}
		// the same arithmetic status_overlay::scaled_offsets does, against the FADE's copy of the triple -
		// the record is gone by the time an ebb finishes, which is exactly why the fade holds its own copy
		const float scale = fade.level * static_cast<float>(fade.overlay.a) / channel_max_float;
		out_r = round_px(static_cast<float>(fade.offset_r) * scale);
		out_g = round_px(static_cast<float>(fade.offset_g) * scale);
		out_b = round_px(static_cast<float>(fade.offset_b) * scale);
	}

	std::uint8_t in_game_screen::status_body_alpha_of(const status_overlay_fade& fade)
	{
		if (fade.body_alpha >= opaque_body_alpha || fade.level <= 0.0f)
		{
			return opaque_body_alpha;
		}
		// Body alpha eases on the colour's ramp, then holds steady (spells.md 4.80).
		const double faded = static_cast<double>(opaque_body_alpha) -
		                     static_cast<double>(opaque_body_alpha - fade.body_alpha) * static_cast<double>(fade.level);
		return static_cast<std::uint8_t>(
			std::lround(std::clamp(faded, 0.0, static_cast<double>(opaque_body_alpha))));
	}

	void in_game_screen::resolve_status_body(draw_item& item, const status_overlay_fade& treatment,
	                                         const status_overlay_fade& veil)
	{
		// THE TREATMENT'S LOOK: colour, model and offsets come from the winning treatment alone - the veil authors
		// no colour, by the definition of its model.
		item.status_tint = status_tint_of(treatment);
		item.status_tint_mode = treatment.model;
		status_offsets_of(treatment, item.status_offset_r, item.status_offset_g, item.status_offset_b);
		// EITHER LAYER CAN TAKE THE SHADOW AWAY. An invisible berserker casts none, exactly as an invisible body
		// does: the shadow is the one part of a character that a translucency cannot fade.
		item.status_casts_shadow = treatment.casts_shadow && veil.casts_shadow;
		// Both layers' alphas multiply into the body's; the veil's share also scales the treatment.
		item.status_veil_alpha = status_body_alpha_of(veil);
		item.status_body_alpha = static_cast<std::uint8_t>(
			(static_cast<int>(status_body_alpha_of(treatment)) * static_cast<int>(item.status_veil_alpha)) /
			static_cast<int>(opaque_body_alpha));
		// THE VEIL'S RIPPLE, grown in on the veil's own level (spells.md 4.80), so it waves a body only as far as the
		// body has dissolved. Level 0 leaves a reach of 0, which is disabled.
		item.status_veil_ripple = veil.ripple;
		item.status_veil_ripple.pixels = veil.ripple.pixels * veil.level;
	}

	//=============================================================================
	// The status key audit: statuses.json and the icon table are keyed by name and cannot see their own typos,
	// so both are checked against the cached status names (a mis-keyed `invisibility` once shipped solid).
	//=============================================================================

	void in_game_screen::audit_status_key_bindings()
	{
		// Wait for the cache: an empty catalogue means not delivered yet.
		if (m_context.content.status_effect_count() == 0)
		{
			return;
		}
		m_status_key_audit_generation =
			m_context.content.generation_of({hb::shared::net::cache_resource::status_effects});
		for (const std::string_view key : m_status_overlays.authored_keys())
		{
			if (!m_context.content.has_status_named(key))
			{
				// Named as inert, not as an error: the record parsed and simply never draws.
				hb::log::warning("statuses: '{}' matches no status in the cache - its body treatment is inert",
				                 key);
			}
		}
		for (const std::string_view key : status_icon_bar::bound_status_names())
		{
			if (!m_context.content.has_status_named(key))
			{
				hb::log::warning("status icons: '{}' matches no status in the cache - its binding is inert",
				                 key);
			}
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void in_game_screen::advance_status_preview(status_overlay_fade& fade, double step_seconds) const
	{
		if (m_agent_preview_overlay == nullptr)
		{
			return;
		}
		// The preview seeds the fade like a winner, minus the countdown: it holds at full.
		fade.overlay = m_agent_preview_overlay->overlay;
		fade.model = m_agent_preview_overlay->model;
		fade.offset_r = m_agent_preview_overlay->offset_r;
		fade.offset_g = m_agent_preview_overlay->offset_g;
		fade.offset_b = m_agent_preview_overlay->offset_b;
		fade.casts_shadow = m_agent_preview_overlay->casts_shadow;
		fade.body_alpha = m_agent_preview_overlay->body_alpha;
		fade.ripple = m_agent_preview_overlay->ripple;
		fade.light = m_agent_preview_overlay->light;
		fade.priority = m_agent_preview_overlay->priority;
		fade.fade_in_seconds = m_agent_preview_overlay->fade_in_seconds;
		fade.fade_out_seconds = m_agent_preview_overlay->fade_out_seconds;
		fade.timed = false;
		// eased at the record's own fade_in, so a preview blooms on exactly as the real status would
		const double rate_seconds = std::max(min_status_fade_seconds, fade.fade_in_seconds);
		const double level = static_cast<double>(fade.level);
		fade.level = static_cast<float>(std::min(1.0, level + step_seconds / rate_seconds));
	}

	bool in_game_screen::agent_preview_status(std::string_view internal_name)
	{
		if (internal_name.empty())
		{
			// RELEASE. The pointer is dropped and nothing else is touched, so the next frame's ordinary
			// advance_status_overlay finds no winner and walks the held colour off at its own fade_out.
			hb::log::info("status preview released (was '{}')",
			              m_agent_preview_status_name.empty() ? "none" : m_agent_preview_status_name);
			m_agent_preview_overlay = nullptr;
			m_agent_preview_status_name.clear();
			return true;
		}
		if (m_phase != phase::entered)
		{
			return false; // no local body on screen to paint
		}
		const status_overlay* authored = m_status_overlays.find(internal_name);
		if (authored == nullptr || !authored->treats_body())
		{
			// No body treatment to preview; reported as a failure rather than a silent no-op.
			return false;
		}
		m_agent_preview_overlay = authored;
		m_agent_preview_status_name.assign(internal_name);
		std::string_view model_name = "alpha";
		switch (authored->model)
		{
		case status_tint_model::additive:
			model_name = "additive";
			break;
		case status_tint_model::replace:
			model_name = "replace";
			break;
		case status_tint_model::composite:
			model_name = "composite";
			break;
		case status_tint_model::translucent:
			model_name = "translucent";
			break;
		case status_tint_model::alpha:
			break;
		}
		hb::log::info("status preview '{}': {} rgba({},{},{},{}) offset({},{},{}) body_alpha {} shadow {} "
		              "ripple {:.2f} px x{:.2f} over {:.2f} wave(s)",
		              m_agent_preview_status_name, model_name, authored->overlay.r, authored->overlay.g,
		              authored->overlay.b, authored->overlay.a, authored->offset_r, authored->offset_g,
		              authored->offset_b, authored->body_alpha, authored->casts_shadow, authored->ripple.pixels,
		              authored->ripple.speed, authored->ripple.waves);
		return true;
	}
#endif
} // namespace hb::client
