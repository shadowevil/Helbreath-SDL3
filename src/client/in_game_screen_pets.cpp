#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "renderer.h"
#include "sprite.h"

#include "shared/game/entity_action.h"
#include "shared/net/protocol.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

// The in-game screen's pets (HB-0437) and their summon flash (HB-0438): a pet floats beside its owner, plays its own
// sheets for what the owner is doing, and shows its tier as rings, glow, light and sparks. Members in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	void in_game_screen::on_pet_appeared(const hb::shared::net::entity_appeared& appeared)
	{
		m_pet_art.ensure_registry(m_context.archives);
		const pet_entry* entry = m_pet_art.entry_of(appeared.pet_id);
		// a tier past the pet's authored list takes its last one (an unknown pet never draws)
		const std::uint8_t tier =
			entry != nullptr
				? static_cast<std::uint8_t>(std::min<std::size_t>(appeared.pet_tier, entry->tiers.size() - 1))
				: appeared.pet_tier;
		// only a pet brought out this moment flashes; one walking into view was already out
		const bool summoned =
			appeared.pet_arrival == static_cast<std::uint8_t>(hb::shared::game::pet_arrival::summoned);
		if (const auto known = m_pets.find(appeared.object_id); known != m_pets.end())
		{
			known->second.restate(appeared.summoner_id, appeared.pet_id, tier, summoned);
		}
		else
		{
			m_pets.emplace(appeared.object_id, pet(appeared.summoner_id, appeared.pet_id, tier, summoned));
		}
		// the ring art is drawn by id every frame, so it is resident before the pet first draws
		if (entry != nullptr && !m_pet_flashes.contains(appeared.pet_id))
		{
			m_effects.preload(entry->ring_back_effect, m_context.target, m_context.archives);
			m_effects.preload(entry->ring_front_effect, m_context.target, m_context.archives);
			m_effects.preload(entry->sparkle_effect, m_context.target, m_context.archives);
			m_pet_flashes.emplace(appeared.pet_id, m_effects.flash_of(entry->summon_flash_effect));
		}
		// the summon is heard by its owner alone (user, 2026-10-10): every observer sees the flash
		if (summoned && appeared.summoner_id == m_player.id() && m_context.sound.angel_summon_sounds)
		{
			m_context.audio.play(m_pet_art.summon_sound(tier));
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::state_entity, "pet_appeared", [&](journal_fields& fields)
		{
			fields.add("object_id", appeared.object_id)
				.add("owner_id", appeared.summoner_id)
				.add("pet_id", appeared.pet_id)
				.add("tier", tier)
				.add("summoned", summoned);
		});
#endif
	}

	void in_game_screen::on_pet_vanished(std::uint32_t object_id, std::uint8_t reason)
	{
		const auto found = m_pets.find(object_id);
		if (found == m_pets.end())
		{
			return;
		}
		// an unsummon is heard by its owner alone; a pet leaving the view goes silently
		if (reason == static_cast<std::uint8_t>(hb::shared::game::entity_vanish_reason::removed) &&
		    found->second.owner_id() == m_player.id() && m_context.sound.angel_summon_sounds)
		{
			m_pet_art.ensure_registry(m_context.archives);
			m_context.audio.play(m_pet_art.unsummon_sound());
		}
		m_pets.erase(found);
	}

	const game::entity* in_game_screen::pet_owner(const pet& subject) const
	{
		if (subject.owner_id() == m_player.id())
		{
			return &m_player;
		}
		const auto found = m_remote_entities.find(subject.owner_id());
		return found != m_remote_entities.end() ? found->second.sim.get() : nullptr;
	}

	pet_action in_game_screen::pet_action_for(const game::entity& owner)
	{
		// a lunge plays an attack action while it slides: that is the dash
		if (owner.is_lunging())
		{
			return pet_action::dash_attack;
		}
		switch (static_cast<game::entity_action>(owner.action()))
		{
		case game::entity_action::attack_peace:
		case game::entity_action::attack_combat:
		case game::entity_action::bow_attack:
			return pet_action::attack;
		case game::entity_action::spell_charge:
			return pet_action::cast;
		case game::entity_action::hit:
			return pet_action::hit;
		case game::entity_action::dying:
			return pet_action::dying;
		default:
			return pet_action::idle;
		}
	}

	void in_game_screen::update_pets(double step_seconds)
	{
		for (auto& [object_id, subject] : m_pets)
		{
			if (const game::entity* owner = pet_owner(subject); owner != nullptr)
			{
				subject.follow(pet_action_for(*owner), owner->facing());
				subject.ease_toward(pet_target_anchor(subject, *owner, 0.0), step_seconds, pet_follow_rate,
				                    pet_snap_distance);
			}
			subject.advance(step_seconds);
			std::vector<pet_spark>& sparks = subject.sparks();
			for (pet_spark& spark : sparks)
			{
				spark.life -= step_seconds;
				spark.x += spark.vx * step_seconds;
				spark.y += spark.vy * step_seconds;
			}
			std::erase_if(sparks, [](const pet_spark& spark) { return spark.life <= 0.0; });
			pet_draw placed;
			if (place_pet(subject, 0.0, placed))
			{
				shed_pet_sparks(subject, placed, step_seconds);
			}
		}
	}

	void in_game_screen::shed_pet_sparks(pet& subject, const pet_draw& placed, double step_seconds)
	{
		const pet_entry& entry = *placed.entry;
		const pet_tier_look& look = entry.tier_look(subject.tier());
		std::vector<pet_spark>& sparks = subject.sparks();
		const auto roll = [&](double per_second) { return m_pet_rng.range_real(0.0, 1.0) < per_second * step_seconds; };
		if (look.body_sparks > 0.0 && roll(look.body_sparks))
		{
			pet_spark spark;
			spark.x = placed.ring_centre.x + m_pet_rng.range_real(-pet_body_spark_spread, pet_body_spark_spread);
			spark.y = placed.ring_centre.y + m_pet_rng.range_real(-pet_body_spark_spread, pet_body_spark_spread);
			spark.vx = m_pet_rng.range_real(-pet_body_spark_drift, pet_body_spark_drift);
			spark.vy = -m_pet_rng.range_real(pet_body_spark_rise_min, pet_body_spark_rise_max);
			spark.life = pet_body_spark_life;
			spark.max_life = pet_body_spark_life;
			spark.brightness = pet_body_spark_brightness;
			spark.tint = entry.tint;
			sparks.push_back(spark);
		}
		if (look.orb_sparks <= 0.0)
		{
			return;
		}
		// the orb's point on each ring, at the ring's own clock (the second ring runs the other way); one pass
		// through the sheet is one turn, however many frames it was drawn with
		int frame_start = 0;
		int frame_count = 0;
		m_effects.window_of(entry.ring_back_effect, frame_start, frame_count);
		if (frame_count <= 0)
		{
			return;
		}
		const double turns = m_status_aura_seconds * hb::shared::units::milliseconds_per_second
		                     / std::max(1.0, m_effects.frame_ms(entry.ring_back_effect)) / frame_count;
		for (int ring = 0; ring < look.rings; ++ring)
		{
			if (!roll(look.orb_sparks))
			{
				continue;
			}
			const double direction = ring == 0 ? 1.0 : -1.0;
			const double angle = turns * 2.0 * std::numbers::pi * direction;
			const double tilt = entry.orb_tilt * direction;
			const double ex = std::cos(angle) * entry.orb_radius_x;
			const double ey = std::sin(angle) * entry.orb_radius_y;
			pet_spark spark;
			spark.x = placed.ring_centre.x + ex * std::cos(tilt) - ey * std::sin(tilt);
			spark.y = placed.ring_centre.y + ex * std::sin(tilt) + ey * std::cos(tilt);
			spark.vx = m_pet_rng.range_real(-pet_orb_spark_drift, pet_orb_spark_drift);
			spark.vy = m_pet_rng.range_real(pet_orb_spark_fall_min, pet_orb_spark_fall_max);
			spark.life = pet_orb_spark_life;
			spark.max_life = pet_orb_spark_life;
			spark.brightness = pet_orb_spark_brightness;
			spark.tint = entry.tint;
			sparks.push_back(spark);
		}
	}

	bool in_game_screen::place_pet(pet& subject, double extra_seconds, pet_draw& out)
	{
		const game::entity* owner = pet_owner(subject);
		if (owner == nullptr)
		{
			return false; // the owner is not on screen, so neither is the pet
		}
		sprite_collection* sheets = m_pet_art.sheets_of(subject.pet_id(), m_context.target, m_context.archives);
		if (sheets == nullptr)
		{
			return false;
		}
		sprite* sheet = sheets->find(static_cast<std::size_t>(subject.action()));
		if (sheet == nullptr || sheet->is_empty())
		{
			return false;
		}
		// sheets exist only for a registry row, so the entry is always there once they do
		const pet_entry& entry = *m_pet_art.entry_of(subject.pet_id());
		const std::size_t frames_per_direction = sheet->get_frame_count() / game::direction_count;
		out.subject = &subject;
		out.sheet = sheet;
		out.frame = subject.frame_index(entry.action_timings[static_cast<std::size_t>(subject.action())],
		                                frames_per_direction);
		out.entry = &entry;
		const world_point foot = entity_render_center(*owner, extra_seconds, tile_pixels);
		const std::uint8_t facing = subject.facing();
		// the pet's own eased anchor, not the owner's offset point: a turn glides, a walk trails
		const world_point target = pet_target_anchor(subject, *owner, extra_seconds);
		const world_point eased = subject.anchor_at(target, extra_seconds, pet_follow_rate);
		const double bob = std::round(pet_bob_pixels * std::sin(m_ambient_life_seconds * pet_bob_speed));
		out.anchor = world_point{eased.x, eased.y + bob};
		out.ground = world_point{eased.x, eased.y + (foot.y - target.y)};
		// the ring sits on the facing's first frame, so it holds still while the angel animates inside it
		const hb::shared::sprite_sheet::sprite_frame first =
			sheet->get_frame(game::frame_index(facing, 0, frames_per_direction));
		// the body's measured centre for this facing (registry); the frame box drifts with the wings
		if (facing < entry.body_centre.size())
		{
			const std::array<double, 2>& body = entry.body_centre[facing];
			out.ring_centre = world_point{out.anchor.x + body[0], out.anchor.y + body[1]};
		}
		else
		{
			out.ring_centre = world_point{out.anchor.x + first.pivot_x + first.logical_width() / 2.0,
			                              out.anchor.y + first.pivot_y + first.logical_height() * entry.ring_centre_down};
		}
		out.half_width = first.logical_width() / 2.0;
		out.lift = std::max(0.0, out.ground.y - out.ring_centre.y);
		out.art_bottom = out.anchor.y + first.pivot_y + first.logical_height();
		out.art_height = first.logical_height();
		resolve_pet_veil(subject, out);
		return true;
	}

	world_point in_game_screen::pet_target_anchor(const pet& subject, const hb::shared::game::entity& owner,
	                                              double extra_seconds) const
	{
		const world_point foot = entity_render_center(owner, extra_seconds, tile_pixels);
		const std::uint8_t facing = subject.facing();
		// 1999 directions 1, 2, 7 and 8 (N, NE, W, NW) put the pet on the owner's other side
		const bool west = facing == 0 || facing == 1 || facing == 6 || facing == 7;
		const pet_entry* entry = m_pet_art.entry_of(subject.pet_id());
		if (entry == nullptr)
		{
			return foot; // a refused pet never draws
		}
		return world_point{foot.x + entry->offset_x + (west ? entry->offset_west_x : 0.0),
		                   foot.y + entry->offset_y + entry->draw_y_offset};
	}

	void in_game_screen::resolve_pet_veil(const pet& subject, pet_draw& out) const
	{
		// the owner's own veil fade, the one its body is drawn through (resolve_status_body)
		const status_overlay_fade* veil = nullptr;
		if (subject.owner_id() == m_player.id())
		{
			veil = &m_player_status_veil_fade;
		}
		else if (const auto found = m_remote_entities.find(subject.owner_id()); found != m_remote_entities.end())
		{
			veil = &found->second.status_veil_fade;
		}
		if (veil == nullptr)
		{
			return;
		}
		out.veil_alpha = status_body_alpha_of(*veil);
		out.casts_shadow = veil->casts_shadow;
		out.ripple = veil->ripple;
		out.ripple.pixels = veil->ripple.pixels * veil->level;
		out.ripple_id = subject.owner_id();
	}

	void in_game_screen::push_pet_draws(double extra_seconds, std::vector<draw_item>& items)
	{
		m_pet_draws.clear();
		for (auto& [object_id, subject] : m_pets)
		{
			pet_draw placed;
			if (!place_pet(subject, extra_seconds, placed))
			{
				continue;
			}
			const game::entity* owner = pet_owner(subject);
			bool owner_dead = m_player_dead;
			if (owner != &m_player)
			{
				const auto found = m_remote_entities.find(subject.owner_id());
				owner_dead = found != m_remote_entities.end() && found->second.dead;
			}
			const int index = static_cast<int>(m_pet_draws.size());
			m_pet_draws.push_back(placed);
			// both parts on the owner's tile and tie: the back ring just before the owner, the angel just after
			for (const bool front : {false, true})
			{
				draw_item d;
				d.draw_band = owner_dead ? corpse_draw_band : live_draw_band;
				d.tile_y = owner->tile_y();
				d.tile_x = owner->tile_x();
				d.tie = entity_draw_tie;
				d.layer_order = front ? pet_front_layer_order : pet_back_layer_order;
				d.pet_index = index;
				d.pet_front = front;
				items.push_back(d);
			}
		}
	}

	void in_game_screen::draw_pet_part(renderer& target, const draw_item& item)
	{
		const pet_draw& placed = m_pet_draws[static_cast<std::size_t>(item.pet_index)];
		// the owner's veil reaches every part of the pet, exactly as it reaches the owner's body
		const double veil = static_cast<double>(placed.veil_alpha) / opaque_body_alpha;
		if (veil <= 0.0)
		{
			return;
		}
		const auto draw_at = [&](int shift_x) { draw_pet_layers(target, placed, item.pet_front, shift_x, veil); };
		// the ripple only where the veil carries one and the Graphics toggle allows it (spells.md 4.80), in step
		// with the owner's own rows
		if (m_context.graphics.invisibility_ripple && placed.ripple.enabled())
		{
			const band_sway shape{placed.ripple.pixels, body_ripple_pin_exponent, placed.ripple.speed,
			                      placed.ripple.waves};
			draw_body_in_bands(target, shape, 0, m_camera.to_screen_y(placed.art_bottom), placed.art_height,
			                   m_ambient_life_seconds, static_cast<double>(placed.ripple_id) * body_ripple_phase_per_id,
			                   draw_at);
		}
		else
		{
			draw_at(0);
		}
	}

	void in_game_screen::draw_pet_layers(renderer& target, const pet_draw& placed, bool front, int shift_x,
	                                     double alpha)
	{
		if (!front)
		{
			draw_pet_rings(target, placed, false, shift_x, alpha);
			return;
		}
		const pet& subject = *placed.subject;
		const int x = m_camera.to_screen_x(placed.anchor.x) + shift_x;
		const int y = m_camera.to_screen_y(placed.anchor.y);
		// the summon flash hides the angel at its peak and reveals it as it fades
		const double shown = (1.0 - pet_flash_level(subject)) * alpha;
		const auto body_alpha =
			static_cast<std::uint8_t>(std::lround(std::clamp(shown, 0.0, 1.0) * entity_opaque_alpha));
		if (body_alpha >= entity_opaque_alpha)
		{
			placed.sheet->draw(target, placed.frame, x, y);
		}
		else if (body_alpha > 0)
		{
			placed.sheet->draw_tinted(target, placed.frame, x, y,
			                          color{untinted_color.r, untinted_color.g, untinted_color.b, body_alpha});
		}
		const pet_tier_look& look = placed.entry->tier_look(subject.tier());
		if (look.glow > 0.0)
		{
			const double glow =
				std::clamp(look.glow + pet_glow_pulse * std::sin(m_status_aura_seconds * pet_glow_pulse_speed), 0.0, 1.0)
				* shown;
			color tint = placed.entry->tint;
			tint.a = static_cast<std::uint8_t>(std::lround(glow * entity_opaque_alpha));
			placed.sheet->draw_tinted_additive(target, placed.frame, x, y, tint);
		}
		draw_pet_rings(target, placed, true, shift_x, alpha);
	}

	void in_game_screen::draw_pet_rings(renderer& target, const pet_draw& placed, bool front_half, int shift_x,
	                                    double alpha)
	{
		const pet_tier_look& look = placed.entry->tier_look(placed.subject->tier());
		if (look.rings <= 0)
		{
			return;
		}
		const std::string_view effect = front_half ? placed.entry->ring_front_effect : placed.entry->ring_back_effect;
		int frame_start = 0;
		int frame_count = 0;
		m_effects.window_of(effect, frame_start, frame_count);
		if (frame_count <= 0)
		{
			return;
		}
		const effect_player::blend_mode blend = m_effects.default_blend(effect);
		const auto step = static_cast<std::int64_t>(m_status_aura_seconds * hb::shared::units::milliseconds_per_second
		                                            / std::max(1.0, m_effects.frame_ms(effect)));
		const double centre_x = placed.ring_centre.x + shift_x;
		const auto draw_ring = [&](bool mirrored, std::int64_t at_step, double share)
		{
			const int frame = frame_start + static_cast<int>(at_step % frame_count);
			const auto faded =
				static_cast<std::uint8_t>(std::lround(std::clamp(share * alpha, 0.0, 1.0) * entity_opaque_alpha));
			if (faded == 0)
			{
				return;
			}
			if (mirrored)
			{
				m_effects.draw_frame_mirrored(target, m_camera, effect, frame, centre_x, placed.ring_centre.y, blend,
				                              std::nullopt, faded);
				return;
			}
			m_effects.draw_frame(target, m_camera, effect, frame, centre_x, placed.ring_centre.y, blend, std::nullopt,
			                     faded);
		};
		for (int ring = 0; ring < look.rings; ++ring)
		{
			const bool mirrored = ring == 1;
			// the trail first, oldest faintest, then the orb's current frame over it
			for (int back = look.orb_trail; back >= 1; --back)
			{
				draw_ring(mirrored, step - back + frame_count * pet_trail_wrap_turns, pet_orb_trail_alpha / back);
			}
			draw_ring(mirrored, step, 1.0);
		}
	}

	void in_game_screen::draw_pet_sparks(renderer& target, const pet& subject, double alpha)
	{
		const pet_entry* entry = m_pet_art.entry_of(subject.pet_id());
		if (entry == nullptr)
		{
			return;
		}
		const std::string_view effect = entry->sparkle_effect;
		int frame_start = 0;
		int frame_count = 0;
		m_effects.window_of(effect, frame_start, frame_count);
		if (frame_count <= 0)
		{
			return;
		}
		const auto whiten = [](std::uint8_t channel)
		{
			return static_cast<std::uint8_t>(
				std::lround(channel + (entity_opaque_alpha - channel) * pet_spark_whiten));
		};
		for (const pet_spark& spark : subject.sparks())
		{
			// one twinkle over the spark's life: the sheet grows, flares and shrinks on its own
			const double spent = spark.max_life > 0.0 ? 1.0 - spark.life / spark.max_life : 1.0;
			const int frame = frame_start + std::clamp(static_cast<int>(spent * frame_count), 0, frame_count - 1);
			const color tint{whiten(spark.tint.r), whiten(spark.tint.g), whiten(spark.tint.b), entity_opaque_alpha};
			const auto shown = static_cast<std::uint8_t>(
				std::lround(std::clamp(spark.brightness * alpha, 0.0, 1.0) * entity_opaque_alpha));
			if (shown == 0)
			{
				continue;
			}
			m_effects.draw_frame(target, m_camera, effect, frame, spark.x, spark.y, effect_player::blend_mode::additive,
			                     tint, shown);
		}
	}

	const flash_spec& in_game_screen::pet_flash(const pet& subject) const
	{
		static const flash_spec built_in{};
		const auto found = m_pet_flashes.find(subject.pet_id());
		return found != m_pet_flashes.end() && found->second != nullptr ? *found->second : built_in;
	}

	double in_game_screen::pet_flash_level(const pet& subject) const
	{
		return pet_flash(subject).level_at(subject.flash_elapsed());
	}

	void in_game_screen::draw_pet_flash(renderer& target, const pet_draw& placed, double alpha)
	{
		const flash_spec& flash = pet_flash(*placed.subject);
		const double elapsed = placed.subject->flash_elapsed();
		const double level = flash.level_at(elapsed) * alpha;
		if (level <= 0.0 || m_soft_glow == nullptr)
		{
			return;
		}
		const double radius =
			flash.core_radius + pet_flash_radius_per_tier * placed.subject->tier() + flash.core_growth * elapsed;
		const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
		color tint = flash.core_tint;
		tint.a = static_cast<std::uint8_t>(std::lround(std::clamp(level, 0.0, 1.0) * entity_opaque_alpha));
		const float x = static_cast<float>(m_camera.to_screen_x(placed.ring_centre.x) - radius);
		const float y = static_cast<float>(m_camera.to_screen_y(placed.ring_centre.y) - radius);
		const auto size = static_cast<float>(radius * 2.0);
		// more than one pass takes the centre past white into the overexposed bloom
		for (int pass = 0; pass < flash.core_passes; ++pass)
		{
			target.draw_tinted_scaled_additive(*m_soft_glow, glow_source, x, y, size, size,
			                                   tint); // scale-ok: a procedural falloff, not art
		}
		// the angel itself blazes in the core's colour over the dark, then settles back as the flash fades
		placed.sheet->draw_tinted_additive(target, placed.frame, m_camera.to_screen_x(placed.anchor.x),
		                                   m_camera.to_screen_y(placed.anchor.y), tint);
	}

	void in_game_screen::draw_pet_flash_blooms(renderer& target)
	{
		if (m_soft_glow == nullptr)
		{
			return;
		}
		// full day takes the cap, full night the night strength, and the dusk between them blends
		const double day = std::clamp(m_light.time_strength(), 0.0, 1.0);
		const rect glow_source{0, 0, night_glow_texture_size, night_glow_texture_size};
		for (const pet_draw& placed : m_pet_draws)
		{
			const flash_spec& flash = pet_flash(*placed.subject);
			const double peak = flash.bloom_night + (flash.bloom_day_cap - flash.bloom_night) * day;
			const double radius_y = flash.bloom_radius * light_ground_iso_ratio;
			const double veil = static_cast<double>(placed.veil_alpha) / opaque_body_alpha;
			if (veil <= 0.0)
			{
				continue;
			}
			// sparks and the flash core add light, so they go over the darkness or the night swallows them
			draw_pet_sparks(target, *placed.subject, veil);
			draw_pet_flash(target, placed, veil);
			const double level = flash.level_at(placed.subject->flash_elapsed()) * veil;
			if (level <= 0.0)
			{
				continue;
			}
			color tint = flash.bloom_subject_tint && placed.entry != nullptr ? placed.entry->tint : flash.bloom_tint;
			tint.a = static_cast<std::uint8_t>(std::lround(std::clamp(level * peak, 0.0, 1.0) * entity_opaque_alpha));
			const float x = static_cast<float>(m_camera.to_screen_x(placed.ground.x) - flash.bloom_radius);
			const float y = static_cast<float>(m_camera.to_screen_y(placed.ground.y) - radius_y);
			target.draw_tinted_scaled_additive(*m_soft_glow, glow_source, x, y,
			                                   static_cast<float>(flash.bloom_radius * 2.0),
			                                   static_cast<float>(radius_y * 2.0),
			                                   tint); // scale-ok: a procedural falloff, not art
		}
	}

	void in_game_screen::gather_pet_lights(double extra_seconds)
	{
		// declared before the draw list is built, so each pet is placed here on its own
		for (auto& [object_id, subject] : m_pets)
		{
			pet_draw placed;
			if (!place_pet(subject, extra_seconds, placed))
			{
				continue;
			}
			const flash_spec& flash = pet_flash(subject);
			// the owner's veil dims the pet's light as it dims the pet, as a treated body's light rides its fade
			const double veil = static_cast<double>(placed.veil_alpha) / opaque_body_alpha;
			// the summon flash's own light (HB-0438), riding the flash's curve; the light layer itself caps it by day
			if (const double level = flash.level_at(subject.flash_elapsed()) * veil; flash.light && level > 0.0)
			{
				light_emitter burst;
				// lifted up the body but compared at the ground row, as a treated body's light is
				burst.world_x = placed.ground.x;
				burst.world_y = placed.ground.y - flash.light_height;
				burst.depth_row_override = placed.ground.y / tile_pixels;
				burst.depth_tile_y = static_cast<int>(std::floor(placed.ground.y / tile_pixels));
				burst.depth_tile_x = static_cast<int>(std::floor(placed.ground.x / tile_pixels));
				burst.shape = light_shape::radial;
				burst.radius = flash.light_radius;
				burst.radius_y = flash.light_radius * light_ground_iso_ratio;
				burst.tint = flash.light_subject_tint && placed.entry != nullptr ? placed.entry->tint : flash.light_tint;
				burst.intensity = static_cast<float>(flash.light_intensity * level);
				burst.produces_shadows = false;
				burst.weather_dimmed = false;
				burst.hard_edged = false;
				m_lights.push(burst);
			}
			const pet_tier_look& look = placed.entry->tier_look(placed.subject->tier());
			if (look.pool <= 0.0 || veil <= 0.0)
			{
				continue; // an unlit tier throws a shadow pool instead
			}
			// the lifted pool (HB-0397): a source this far up throws a share of its light, wider for its height
			light_emitter emitter;
			emitter.world_x = placed.ground.x;
			emitter.world_y = placed.ground.y;
			emitter.depth_tile_y = static_cast<int>(std::floor(placed.ground.y / tile_pixels));
			emitter.depth_tile_x = static_cast<int>(std::floor(placed.ground.x / tile_pixels));
			emitter.shape = light_shape::radial;
			emitter.radius = pet_pool_radius * look.pool + lifted_pool_reach(placed.lift);
			emitter.radius_y = emitter.radius * light_ground_iso_ratio;
			emitter.tint = placed.entry->tint;
			emitter.intensity = static_cast<float>((pet_pool_intensity + pet_pool_intensity_per_size * look.pool)
			                                       * lifted_pool_share(placed.lift) * veil);
			emitter.produces_shadows = false;
			emitter.weather_dimmed = false;
			emitter.hard_edged = false;
			m_lights.push(emitter);
		}
	}

	void in_game_screen::draw_pet_shadow_pools(renderer& target)
	{
		for (const pet_draw& placed : m_pet_draws)
		{
			// a lit tier lights its ground instead; a veil that takes the owner's shadow takes the pet's too
			if (placed.entry->tier_look(placed.subject->tier()).pool > 0.0 || !placed.casts_shadow)
			{
				continue;
			}
			draw_airborne_shadow_pool(target, spell_player::airborne_body{placed.ground, placed.lift, placed.half_width});
		}
	}
} // namespace hb::client
