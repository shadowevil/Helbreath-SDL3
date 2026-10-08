#include "world_runtime.h"

#include "shared/game/pathfinding.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The script framework's view of the world (HB-0395): script_bridge, the runtime's script_world. Queries only;
// text goes to the host's text sink. Members declared in world_runtime.h.

namespace hb::server
{

	std::optional<world_runtime::entity_place> world_runtime::place_of(std::uint32_t object_id) const
	{
		if (const npc* creature = find_npc(object_id); creature != nullptr && !creature->dead)
		{
			return entity_place{.map_id = creature->map_id,
			                    .tile = {creature->entity.tile_x(), creature->entity.tile_y()}};
		}
		for (const client_session& session : m_clients)
		{
			if (session.entered && session.entity.id() == object_id)
			{
				return entity_place{.map_id = session.map_id, .tile = {session.entity.tile_x(), session.entity.tile_y()}};
			}
		}
		return std::nullopt;
	}

	double world_runtime::script_bridge::now_seconds() const
	{
		return m_world.m_now_seconds;
	}

	bool world_runtime::script_bridge::roll_percent(int percent)
	{
		return m_world.m_scripts.roll().range(1, percent_of_whole) <= percent;
	}

	int world_runtime::script_bridge::roll_between(int low, int high)
	{
		return m_world.m_scripts.roll().range(low, high);
	}

	std::optional<int> world_runtime::script_bridge::distance_tiles(std::uint32_t from_id, std::uint32_t to_id) const
	{
		const std::optional<entity_place> from = m_world.place_of(from_id);
		const std::optional<entity_place> to = m_world.place_of(to_id);
		if (!from.has_value() || !to.has_value() || from->map_id != to->map_id)
		{
			return std::nullopt;
		}
		return hb::shared::game::chebyshev_distance(from->tile.x, from->tile.y, to->tile.x, to->tile.y);
	}

	std::optional<std::uint32_t> world_runtime::script_bridge::weakest_prey(std::uint32_t creature_id,
	                                                                       scripts::prey_scope scope)
	{
		namespace game = hb::shared::game;
		const npc* hunter = m_world.find_npc(creature_id);
		if (hunter == nullptr || hunter->dead)
		{
			return std::nullopt;
		}
		const prey_terms terms = m_world.prey_terms_of(*hunter, m_world.present_owner_of(*hunter), m_world.m_now_seconds);
		const auto in_sight = [hunter](std::int64_t map_id, int x, int y)
		{
			return map_id == hunter->map_id &&
			       game::chebyshev_distance(hunter->entity.tile_x(), hunter->entity.tile_y(), x, y) <= hunter->aggro_radius;
		};
		// A tie goes to the earlier one, as every nearest search's does.
		const client_session* player = nullptr;
		for (const client_session& candidate : m_world.m_clients)
		{
			const bool weaker = player == nullptr || candidate.current_hp < player->current_hp;
			if (scope != scripts::prey_scope::creatures && candidate.entered && weaker &&
			    in_sight(candidate.map_id, candidate.entity.tile_x(), candidate.entity.tile_y()) &&
			    m_world.player_is_prey(*hunter, candidate, terms))
			{
				player = &candidate;
			}
		}
		const npc* creature = nullptr;
		for (const npc& candidate : m_world.m_npcs)
		{
			const bool weaker = creature == nullptr || candidate.current_hp < creature->current_hp;
			if (scope != scripts::prey_scope::players && &candidate != hunter && !candidate.dead && weaker &&
			    in_sight(candidate.map_id, candidate.entity.tile_x(), candidate.entity.tile_y()) &&
			    m_world.creature_is_prey(*hunter, candidate, terms))
			{
				creature = &candidate;
			}
		}
		// A player wins a tie with a creature.
		if (creature != nullptr && (player == nullptr || creature->current_hp < player->current_hp))
		{
			return creature->entity.id();
		}
		return player != nullptr ? std::optional<std::uint32_t>(player->entity.id()) : std::nullopt;
	}

	std::optional<std::uint32_t> world_runtime::script_bridge::nearest_prey(std::uint32_t creature_id,
	                                                                       scripts::prey_scope scope)
	{
		const npc* hunter = m_world.find_npc(creature_id);
		if (hunter == nullptr || hunter->dead)
		{
			return std::nullopt;
		}
		const prey_terms terms = m_world.prey_terms_of(*hunter, m_world.present_owner_of(*hunter), m_world.m_now_seconds);
		const hb::shared::game::tile_coord here{hunter->entity.tile_x(), hunter->entity.tile_y()};
		const client_session* player = scope != scripts::prey_scope::creatures
		                                   ? m_world.nearest_prey_player(*hunter, hunter->aggro_radius, terms)
		                                   : nullptr;
		// A creature is taken over the player only when it stands strictly nearer, as the default search takes it.
		const int creature_radius =
			player != nullptr ? hb::shared::game::chebyshev_distance(player->entity.tile_x(), player->entity.tile_y(),
			                                                         here.x, here.y) - 1
			                  : hunter->aggro_radius;
		const npc* creature = scope != scripts::prey_scope::players
		                          ? m_world.nearest_prey_creature(*hunter, creature_radius, terms)
		                          : nullptr;
		if (creature != nullptr)
		{
			return creature->entity.id();
		}
		return player != nullptr ? std::optional<std::uint32_t>(player->entity.id()) : std::nullopt;
	}

	bool world_runtime::script_bridge::is_player(std::uint32_t object_id) const
	{
		return m_world.find_session(object_id) != nullptr;
	}

	bool world_runtime::script_bridge::can_cast(std::uint32_t creature_id, std::int32_t spell_id) const
	{
		if (spell_id == no_spell)
		{
			return false;
		}
		const npc* caster = m_world.find_npc(creature_id);
		const spell_definition* spell = m_world.m_spells.definition_of(spell_id);
		if (caster == nullptr || spell == nullptr)
		{
			return false; // a creature that is gone, or a spell the catalog does not hold
		}
		const bool affords = caster->current_mp >= spell->mana_cost;
		return affords && !cast_cooling_down(*caster, spell_id, m_world.m_now_seconds);
	}

	world_runtime::script_bridge::status_target world_runtime::script_bridge::status_target_of(
		std::uint32_t target_id) const
	{
		status_target target;
		target.player = m_world.find_session(target_id);
		target.creature = target.player == nullptr ? m_world.find_npc(target_id) : nullptr;
		target.alive = target.player != nullptr ? target.player->entered && !target.player->dead
		                                        : target.creature != nullptr && !target.creature->dead;
		return target;
	}

	void world_runtime::script_bridge::refuse_aura(std::string_view aura_name, std::string_view why)
	{
		if (m_refused_auras.insert(std::string(aura_name)).second)
		{
			log::warning("scripts: aura '{}' refused - {}", aura_name, why);
		}
	}

	bool world_runtime::script_bridge::set_status_effect(std::uint32_t target_id, std::string_view status_name,
	                                                     int magnitude, int duration_ms, std::uint32_t source_id)
	{
		const status_effect_definition* status = m_world.m_spells.status_of_name(status_name);
		const status_target target = status_target_of(target_id);
		if (status == nullptr || !target.alive)
		{
			return false; // an unknown status, or a target that is gone or a corpse
		}
		const double now = m_world.m_now_seconds;
		if (!status->positive && target.player != nullptr && arrival_protected(*target.player, now))
		{
			return false; // a harmful status waits out a player's arrival grace (HB-0151)
		}
		std::vector<active_status>& list = target.player != nullptr ? target.player->statuses : target.creature->statuses;
		const status_carrier carrier = target.player != nullptr ? carrier_of(*target.player) : carrier_of(*target.creature);
		const status_source source{.caster_id = source_id};
		const bool applied = m_world.apply_status(carrier, list, *status, magnitude, duration_ms,
		                                          status->default_tick_ms, source, now);
		if (target.creature != nullptr)
		{
			m_world.wake_creature(*target.creature, now, scripts::wake_cause::status_landed);
		}
		if (applied)
		{
			m_world.broadcast_status_effects(target_id, list, now);
		}
		return applied;
	}

	bool world_runtime::script_bridge::set_aura(std::uint32_t target_id, std::string_view aura_name)
	{
		const status_effect_definition* aura = m_world.m_spells.status_of_name(aura_name);
		if (aura == nullptr)
		{
			refuse_aura(aura_name, "no such status in hb_world status_effects");
			return false;
		}
		if (!aura->is_visual_only())
		{
			refuse_aura(aura_name, "the status has a gameplay effect, so it is not a visual aura");
			return false;
		}
		const status_target target = status_target_of(target_id);
		if (!target.alive)
		{
			return false; // gone or a corpse
		}
		std::vector<active_status>& list = target.player != nullptr ? target.player->statuses : target.creature->statuses;
		const status_carrier carrier = target.player != nullptr ? carrier_of(*target.player) : carrier_of(*target.creature);
		// Indefinite (duration 0), no magnitude, no source. A drawn aura wakes nobody: a sleeping creature keeps it.
		const double now = m_world.m_now_seconds;
		const bool applied = m_world.apply_status(carrier, list, *aura, 0, 0, aura->default_tick_ms, status_source{}, now);
		if (applied)
		{
			m_world.broadcast_status_effects(target_id, list, now);
		}
		return applied || std::ranges::any_of(list, [&aura](const active_status& live)
		                                      { return live.status_effect_id == aura->id; });
	}

	bool world_runtime::script_bridge::clear_status_effect(std::uint32_t target_id, std::string_view status_name)
	{
		const status_effect_definition* status = m_world.m_spells.status_of_name(status_name);
		const status_target target = status_target_of(target_id);
		if (status == nullptr || (target.player == nullptr && target.creature == nullptr))
		{
			return false;
		}
		std::vector<active_status>& list = target.player != nullptr ? target.player->statuses : target.creature->statuses;
		const status_carrier carrier = target.player != nullptr ? carrier_of(*target.player) : carrier_of(*target.creature);
		const int status_effect_id = status->id;
		const auto drop = [status_effect_id](std::vector<active_status>& carried)
		{
			return erase_status(carried, status_effect_id);
		};
		const bool removed = m_world.end_statuses(carrier, list, status_end_reason::expired, drop);
		if (removed)
		{
			m_world.broadcast_status_effects(target_id, list, m_world.m_now_seconds);
		}
		return removed;
	}

	bool world_runtime::script_bridge::clear_aura(std::uint32_t target_id, std::string_view aura_name)
	{
		return clear_status_effect(target_id, aura_name);
	}

	void world_runtime::script_bridge::set_subtitle(std::uint32_t creature_id, const scripts::script_entry& caller,
	                                                std::string_view key, std::optional<scripts::subtitle_colour> colour)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->set_subtitle(creature_id, caller, key, colour);
		}
	}

	void world_runtime::script_bridge::clear_subtitle(std::uint32_t creature_id, const scripts::script_entry& caller)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->clear_subtitle(creature_id, caller);
		}
	}

	void world_runtime::script_bridge::tell_player(std::uint32_t player_id, const scripts::script_entry& caller,
	                                               std::string_view key)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->notify(player_id, caller, key);
		}
	}

	void world_runtime::script_bridge::tell_everyone(const scripts::script_entry& caller, std::string_view key)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->announce(caller, key);
		}
	}

} // namespace hb::server
