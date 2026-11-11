#include "in_game_screen.h"

#include "agent_journal.h" // gated internally by DEF_CLAUDE_TESTING
#include "content_cache.h"
#include "item_catalog.h"

#include "shared/game/animation_table.h"
#include "shared/game/creature.h"
#include "shared/game/entity_action.h" // post_action_move_hold_seconds, shared with the server
#include "shared/game/item.h"
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

// The in-game screen's combat and world audio: positional sounds, attack sounds, recoil and footsteps.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;
	namespace units = hb::shared::units;

	//=============================================================================
	// Combat / world audio
	//=============================================================================

	void in_game_screen::play_sound_at(const game::entity& subject, std::string_view sound_id)
	{
		if (sound_id.empty())
		{
			return; // an unbound event is silent, not an error - seams may land before their bindings
		}
		const double world_x = subject.tile_x() * tile_pixels + tile_pixels / 2.0;
		const double world_y = subject.tile_y() * tile_pixels + tile_pixels / 2.0;
		// Tag the trigger with its entity, so each character gets its own voice cap.
		m_context.audio.play(sound_id, world_x, world_y, subject.id());
	}

	void in_game_screen::play_profession_result(bool succeeded)
	{
		if (!succeeded)
		{
			m_context.audio.play(sound_bindings::event("failure"));
			return;
		}
		// the mastery-up sting alone: the cheer is kept for levelling up (user, 2026-11-02)
		m_context.audio.play(sound_bindings::event("success"));
	}

	void in_game_screen::update_object_loops()
	{
		// a loop leaves with its object, on depletion (a campfire burning out) and when its binding is gone
		std::erase_if(m_object_loops, [&](const auto& entry)
		{
			const auto found = m_map_objects.find(entry.first);
			const bool keep = found != m_map_objects.end() && !found->second.depleted &&
			                  !sound_bindings::object_loop(found->second.gameobject_id).empty();
			if (!keep)
			{
				m_context.audio.stop(entry.second);
			}
			return !keep;
		});
		for (const auto& [object_id, object] : m_map_objects)
		{
			const std::string_view sound = sound_bindings::object_loop(object.gameobject_id);
			if (sound.empty() || object.depleted)
			{
				continue;
			}
			const double world_x = object.tile_x * tile_pixels + tile_pixels / 2.0;
			const double world_y = object.tile_y * tile_pixels + tile_pixels / 2.0;
			const bool heard = m_context.audio.within_reach(sound, world_x, world_y);
			const auto voice = m_object_loops.find(object_id);
			if (heard && voice == m_object_loops.end())
			{
				// a positional loop starts silent; the mixer's distance falloff brings it up on approach
				m_object_loops.emplace(object_id, m_context.audio.play_loop(sound, world_x, world_y));
			}
			else if (!heard && voice != m_object_loops.end())
			{
				m_context.audio.stop(voice->second);
				m_object_loops.erase(voice);
			}
		}
	}

	void in_game_screen::stop_object_loops()
	{
		for (const auto& entry : m_object_loops)
		{
			m_context.audio.stop(entry.second);
		}
		m_object_loops.clear();
	}

	void in_game_screen::hold_cooking_loop(bool cooking)
	{
		m_cooking.cooking = cooking;
		if (cooking && m_cooking_loop == invalid_voice_handle)
		{
			m_cooking_loop = m_context.audio.play_loop(sound_bindings::event("cooking_loop"));
		}
		else if (!cooking && m_cooking_loop != invalid_voice_handle)
		{
			m_context.audio.stop(m_cooking_loop);
			m_cooking_loop = invalid_voice_handle;
		}
	}

	void in_game_screen::play_creature_sound(const remote_entity& remote, sound_bindings::creature_sound action)
	{
		if (!remote.is_creature || remote.sim == nullptr)
		{
			return;
		}
		// creature_id -> internal_name is the join: monster_sounds.json is keyed on the hb_world name, not
		// the template id, so a re-seeded database does not silently re-point every creature's voice.
		const hb::shared::net::creature_cache_row* row = m_context.content.creature_of(remote.creature_id);
		if (row == nullptr)
		{
			return;
		}
		play_sound_at(*remote.sim, sound_bindings::creature(row->internal_name, action));
	}

	sound_bindings::weapon_class in_game_screen::weapon_class_of(std::uint32_t object_id) const
	{
		// the worn list to read: our own equipped items, or the streamed overlay of a remote player
		const std::vector<panel_item>* worn = nullptr;
		if (object_id == m_player.id())
		{
			worn = &m_equipped_items;
		}
		else
		{
			const auto found = m_remote_entities.find(object_id);
			if (found == m_remote_entities.end())
			{
				return sound_bindings::weapon_class::none;
			}
			worn = &found->second.worn;
		}
		for (const panel_item& piece : *worn)
		{
			const auto slot = static_cast<game::equip_position>(piece.equip_position);
			const bool is_weapon_slot = slot == game::equip_position::right_hand || game::occupies_both_hands(slot);
			if (!is_weapon_slot)
			{
				continue;
			}
			// The model pak name is the interim weapon key for remotes (no sub_type on the wire).
			const item_catalog::item_display* display = item_catalog::get(piece.display_id);
			if (display != nullptr && !display->model.empty())
			{
				return sound_bindings::weapon_class_for_model(display->model);
			}
		}
		return sound_bindings::weapon_class::none; // unarmed: no swing, only the hand-attack impact
	}

	void in_game_screen::play_swing_sound(const hb::shared::net::attack_event& event, const game::entity* attacker,
	                                      const remote_entity* attacker_remote)
	{
		// A creature attacking plays its voice, a player its weapon swing, whether or not it lands.
		if (attacker == nullptr)
		{
			return;
		}
		if (attacker_remote != nullptr && attacker_remote->is_creature)
		{
			play_creature_sound(*attacker_remote, sound_bindings::creature_sound::attack);
		}
		else if (event.stance != stance_peace)
		{
			// Peace stance has no swing to hear; gated on the event's stance, not on `hit`.
			play_sound_at(*attacker, sound_bindings::weapon_swing(weapon_class_of(event.attacker_id)));
			// a critical adds the attacker's exertion voice OVER the swing (the original layered it
			// the same way) rather than replacing it
			if (event.attack_type == attack_type_critical)
			{
				play_sound_at(*attacker, sound_bindings::character(
					sound_bindings::character_sound::critical, attacker->look().sex));
			}
		}
	}

	void in_game_screen::play_attack_sounds(const hb::shared::net::attack_event& event,
	                                        const game::entity* attacker, const game::entity* target,
	                                        const remote_entity* attacker_remote,
	                                        const remote_entity* target_remote)
	{
		play_swing_sound(event, attacker, attacker_remote);
		if (event.hit != hb::shared::net::attack_hit_landed)
		{
			return; // a miss or an evade has no impact and no pain
		}
		play_melee_impact_sounds(event.attacker_id, target, target_remote);
	}

	void in_game_screen::play_melee_impact_sounds(std::uint32_t attacker_id, const game::entity* target,
	                                              const remote_entity* target_remote)
	{
		if (target == nullptr)
		{
			return;
		}
		// Not yet matched: a creature's blow gives the hand thud where 1999 gave the blade impact. A bow's melee
		// blow (a peace-stance swing) is a bash, never an arrow hit, so it thuds too.
		sound_bindings::weapon_class weapon = weapon_class_of(attacker_id);
		if (weapon == sound_bindings::weapon_class::bow)
		{
			weapon = sound_bindings::weapon_class::none;
		}
		play_impact_sounds(weapon, *target, target_remote);
	}

	void in_game_screen::play_impact_sounds(sound_bindings::weapon_class weapon, const game::entity& target,
	                                        const remote_entity* target_remote)
	{
		// Both sound, impact first then the victim's voice (1999 MapData.cpp); the impact reads the attacker's weapon.
		play_sound_at(target, sound_bindings::weapon_hit(weapon));
		if (target_remote != nullptr && target_remote->is_creature)
		{
			play_creature_sound(*target_remote, sound_bindings::creature_sound::damage);
		}
		else
		{
			play_sound_at(target, sound_bindings::character(sound_bindings::character_sound::damage,
			                                               target.look().sex));
		}
	}

	void in_game_screen::restart_recoil_sounds(const game::entity& target, bool target_is_creature, bool with_sounds)
	{
		const std::uint32_t target_id = target.id();
		// A new recoil restarts the clock (1999 bSetOwner): one thud and one voice per recoil.
		const auto previous = std::find_if(m_pending_hit_sounds.begin(), m_pending_hit_sounds.end(),
		                                   [target_id](const pending_hit_sounds& sounds)
		                                   { return sounds.target_id == target_id; });
		const bool restarted = previous != m_pending_hit_sounds.end();
		if (restarted)
		{
			m_pending_hit_sounds.erase(previous);
		}
		if (!with_sounds && !restarted)
		{
			return; // a swing's recoil with nothing waiting: its own sounds played at its attack_event
		}
		double thud_seconds = 0.0;
		double voice_seconds = 0.0;
		if (with_sounds)
		{
			const double frame_seconds = recoil_frame_seconds(target, target_is_creature);
			thud_seconds = recoil_thud_frame * frame_seconds;
			voice_seconds = recoil_voice_frame * frame_seconds;
			m_pending_hit_sounds.push_back(pending_hit_sounds{target_id, thud_seconds, voice_seconds, false});
		}
#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::audio_sound, "recoil_sounds", [&](journal_fields& fields)
		{
			fields.add("target", target_id)
				.add("scheduled", with_sounds)
				.add("restarted", restarted)
				.add("thud_ms", thud_seconds * units::milliseconds_per_second)
				.add("voice_ms", voice_seconds * units::milliseconds_per_second);
		});
#endif
	}

	double in_game_screen::recoil_frame_seconds(const game::entity& target, bool target_is_creature)
	{
		// frames of the target's own hit action, over the duration this instance plays
		const std::uint8_t hit_action = target_is_creature ? static_cast<std::uint8_t>(game::creature_action::hit)
		                                                   : static_cast<std::uint8_t>(game::entity_action::hit);
		const std::size_t nominal_frames =
			target_is_creature
				? game::timing_of(game::creature_action::hit).frames_per_direction
				: game::timing_of(game::entity_action::hit).frames_per_direction;
		return target.action_duration(hit_action) / static_cast<double>(nominal_frames);
	}

	void in_game_screen::update_recoil_sounds(double step_seconds)
	{
		for (auto it = m_pending_hit_sounds.begin(); it != m_pending_hit_sounds.end();)
		{
			it->thud_seconds -= step_seconds;
			it->voice_seconds -= step_seconds;
			// The target as it stands now: a kill plays the dying voice, a vanished body nothing.
			game::entity* target = nullptr;
			const remote_entity* remote = nullptr;
			bool target_dead = false;
			if (it->target_id == m_player.id())
			{
				target = &m_player;
				target_dead = m_player_dead;
			}
			else if (const auto found = m_remote_entities.find(it->target_id); found != m_remote_entities.end())
			{
				remote = &found->second;
				target = found->second.sim.get();
				target_dead = found->second.dead;
			}
			if (target == nullptr || target_dead)
			{
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::audio_sound, "recoil_sounds_dropped", [&](journal_fields& fields)
				{
					fields.add("target", it->target_id).add("thud_played", it->thud_played);
				});
#endif
				it = m_pending_hit_sounds.erase(it);
				continue;
			}
			if (!it->thud_played && it->thud_seconds <= 0.0)
			{
				// the hand-attack impact: what 1999's sV2 = 0 resolved on a magic damage motion, and the binding an
				// unarmed blow's impact already uses
				play_sound_at(*target, sound_bindings::weapon_hit(sound_bindings::weapon_class::none));
				it->thud_played = true;
			}
			if (it->voice_seconds > 0.0)
			{
				++it;
				continue;
			}
			// the target's own voice, exactly as a blow's impact adds it: a creature's grunt, or a player's pain voice
			if (remote != nullptr && remote->is_creature)
			{
				play_creature_sound(*remote, sound_bindings::creature_sound::damage);
			}
			else
			{
				play_sound_at(*target, sound_bindings::character(sound_bindings::character_sound::damage,
				                                                target->look().sex));
			}
			it = m_pending_hit_sounds.erase(it);
		}
	}

	// Footfalls are never muted by a status, deliberately (spells.md 4.50 item 20): an invisible player is heard.
	void in_game_screen::update_footstep_sounds()
	{
		// Watch each entity for an animation STEP change (not the direction-major sheet frame).
		constexpr int footstep_step_a = 1;
		constexpr int footstep_step_b = 5;
		// `last` is the watched entity's OWN previous step - the local player's member, or the
		// remote_entity's field. It used to be a side map keyed by object id, which the entity outlived.
		const auto step = [&](const game::entity& subject, int& last, bool creature,
		                      const remote_entity* remote)
		{
			const int frame = static_cast<int>(subject.animation_step());
			const bool changed = frame != last;
			last = frame;
			// the footfall moment: a 3D body's model feet (its sprite steps stay silent), else the sprite's steps 1 and 5
			bool footfall = false;
			if (!creature && m_context.entities.drives_footfalls(subject))
			{
				footfall = m_context.entities.take_footfall(subject) && subject.is_moving();
			}
			else
			{
				footfall = changed && subject.is_moving() && (frame == footstep_step_a || frame == footstep_step_b);
			}
			if (!footfall)
			{
				return;
			}
			if (creature && remote != nullptr)
			{
				play_creature_sound(*remote, sound_bindings::creature_sound::move);
				return;
			}
			// a player's footfall: the run sound while running, else the walk
			const auto which = subject.is_running() ? sound_bindings::character_sound::run
			                                        : sound_bindings::character_sound::walk;
			play_sound_at(subject, sound_bindings::character(which, subject.look().sex));
			if (&subject == &m_player && subject.is_running())
			{
				// the run's dust (or wet-ground splash) lands with the sound, alternating feet
				const world_point foot = entity_render_center(subject, 0.0, tile_pixels);
				spawn_run_dust(foot.x, foot.y);
			}
		};
		step(m_player, m_player_last_animation_step, false, nullptr);
		for (auto& entry : m_remote_entities)
		{
			if (entry.second.sim != nullptr && !entry.second.dead)
			{
				step(*entry.second.sim, entry.second.last_animation_step, entry.second.is_creature,
				     &entry.second);
			}
		}
	}
} // namespace hb::client
