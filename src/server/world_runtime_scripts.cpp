#include "world_runtime.h"

#include "shared/game/pathfinding.h"

#include <cstdint>
#include <optional>
#include <string_view>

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

	int world_runtime::script_bridge::roll_range(int low, int high)
	{
		return m_world.m_scripts.roll().range(low, high);
	}

	std::optional<int> world_runtime::script_bridge::distance(std::uint32_t from_id, std::uint32_t to_id) const
	{
		const std::optional<entity_place> from = m_world.place_of(from_id);
		const std::optional<entity_place> to = m_world.place_of(to_id);
		if (!from.has_value() || !to.has_value() || from->map_id != to->map_id)
		{
			return std::nullopt;
		}
		return hb::shared::game::chebyshev_distance(from->tile.x, from->tile.y, to->tile.x, to->tile.y);
	}

	std::optional<std::uint32_t> world_runtime::script_bridge::weakest_prey_player(std::uint32_t creature_guid)
	{
		const npc* hunter = m_world.find_npc(creature_guid);
		if (hunter == nullptr || hunter->dead)
		{
			return std::nullopt;
		}
		const prey_terms terms = m_world.prey_terms_of(*hunter, m_world.present_owner_of(*hunter), m_world.m_now_seconds);
		const client_session* weakest = nullptr;
		for (const client_session& candidate : m_world.m_clients)
		{
			const bool in_sight = candidate.entered && candidate.map_id == hunter->map_id &&
			                      hb::shared::game::chebyshev_distance(hunter->entity.tile_x(), hunter->entity.tile_y(),
			                                                           candidate.entity.tile_x(),
			                                                           candidate.entity.tile_y()) <= hunter->aggro_radius;
			// A tie goes to the earlier session, as every nearest search's does.
			if (in_sight && (weakest == nullptr || candidate.current_hp < weakest->current_hp) &&
			    m_world.player_is_prey(*hunter, candidate, terms))
			{
				weakest = &candidate;
			}
		}
		return weakest != nullptr ? std::optional<std::uint32_t>(weakest->entity.id()) : std::nullopt;
	}

	std::optional<std::uint32_t> world_runtime::script_bridge::nearest_prey(std::uint32_t creature_guid,
	                                                                       scripts::prey_scope scope)
	{
		const npc* hunter = m_world.find_npc(creature_guid);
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

	bool world_runtime::script_bridge::can_cast(std::uint32_t creature_guid, std::int32_t spell_id) const
	{
		if (spell_id == no_spell)
		{
			return false;
		}
		const npc* caster = m_world.find_npc(creature_guid);
		const spell_definition* spell = m_world.m_spells.definition_of(spell_id);
		if (caster == nullptr || spell == nullptr)
		{
			return false; // a creature that is gone, or a spell the catalog does not hold
		}
		const bool affords = caster->current_mp >= spell->mana_cost;
		return affords && !cast_cooling_down(*caster, spell_id, m_world.m_now_seconds);
	}

	void world_runtime::script_bridge::set_subtitle(std::uint32_t creature_guid, const scripts::script_entry& caller,
	                                                std::string_view key, std::optional<scripts::subtitle_colour> colour)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->set_subtitle(creature_guid, caller, key, colour);
		}
	}

	void world_runtime::script_bridge::clear_subtitle(std::uint32_t creature_guid, const scripts::script_entry& caller)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->clear_subtitle(creature_guid, caller);
		}
	}

	void world_runtime::script_bridge::notify(std::uint32_t player_id, const scripts::script_entry& caller,
	                                          std::string_view key)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->notify(player_id, caller, key);
		}
	}

	void world_runtime::script_bridge::announce(const scripts::script_entry& caller, std::string_view key)
	{
		if (scripts::script_text_sink* text = m_world.m_scripts.text_sink())
		{
			text->announce(caller, key);
		}
	}

} // namespace hb::server
