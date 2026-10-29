#include "world_runtime.h"

#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// The world runtime's summoned creatures: counts, engagement, placement and following the owner.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	// --- SUMMON CREATURE (#31; .claude/design/plans/partial/spells.md 4.50 item 7) ---

	int world_runtime::live_summon_count(std::int64_t caster_character_id) const
	{
		// A corpse does not count (as for a spawn's cap); id 0 is the "not a summon" sentinel and owns nothing.
		if (caster_character_id == 0)
		{
			return 0;
		}
		const std::vector<std::uint32_t>& summons = m_activity.summons();
		return static_cast<int>(std::count_if(summons.begin(), summons.end(),
		                                      [this, caster_character_id](std::uint32_t id)
		                                      {
			                                      const npc* subject = find_npc(id);
			                                      return subject != nullptr && !subject->dead &&
			                                             subject->summoner_character_id == caster_character_id;
		                                      }));
	}

	world_runtime::inherit_verdict world_runtime::summon_inherit_verdict(std::int64_t summon_owner_character,
	                                                                     std::int64_t engager_character,
	                                                                     std::uint32_t target_id,
	                                                                     std::uint32_t engager_object_id,
	                                                                     std::int64_t target_owner_character,
	                                                                     bool defensive, bool defends_enabled,
	                                                                     double now, double next_inherit_time)
	{
		// Whose summon, by character; 0 on either side matches nobody.
		if (summon_owner_character == 0 || engager_character == 0 ||
		    summon_owner_character != engager_character)
		{
			return inherit_verdict::not_my_summoner;
		}
		// Never the own summoner (reachable: their own fire field reports them as source and victim).
		if (target_id == engager_object_id)
		{
			return inherit_verdict::owner_is_target;
		}
		// Never a littermate caught in the owner's splash.
		if (target_owner_character != 0 && target_owner_character == summon_owner_character)
		{
			return inherit_verdict::sibling_is_target;
		}
		// The defensive half's switch, before the floor so off consumes no retarget window.
		if (defensive && !defends_enabled)
		{
			return inherit_verdict::defense_disabled;
		}
		// The retarget floor (see decisions/server-tuning.md, summon_retarget_delay_ms).
		if (now < next_inherit_time)
		{
			return inherit_verdict::too_soon;
		}
		return inherit_verdict::accept;
	}

	void world_runtime::summons_engage(const client_session& owner, std::uint32_t target_id, bool defensive,
	                                   double now)
	{
		namespace game = hb::shared::game;

		if (owner.character_id == 0 || target_id == 0)
		{
			return; // nothing to own the summons, or nothing for them to be set on
		}
		// The free test first: this runs off the hot damage funnel, and a cap of 0 means no summon can exist.
		if (m_combat.spells.summon_max_per_caster <= 0)
		{
			return;
		}
		// The target, resolved once for every candidate; target_owner_character is non-zero only for a summon.
		std::int64_t target_owner_character = 0;
		std::int64_t target_map = no_map_id;
		bool target_alive = false;
		game::combatant_identity foe{};
		if (const client_session* victim_player = find_session(target_id); victim_player != nullptr)
		{
			// HB-0724: no summon is ever set on a player in god mode.
			if (in_god_mode(*victim_player))
			{
				return;
			}
			target_alive = !victim_player->dead;
			target_map = victim_player->map_id;
			foe = game::identity_of_player(victim_player->entity);
		}
		else if (const npc* victim_npc = find_npc(target_id); victim_npc != nullptr)
		{
			target_alive = !victim_npc->dead;
			target_map = victim_npc->map_id;
			target_owner_character = victim_npc->summoner_character_id;
			foe = game::identity_of_creature(victim_npc->entity);
		}
		if (!target_alive)
		{
			return; // a corpse is not something to be set on (and an id that resolved to nothing is not either)
		}
		const double floor_seconds =
			static_cast<double>(m_combat.spells.summon_retarget_delay_ms) / units::milliseconds_per_second;
		for (const std::uint32_t summon_id : m_activity.summons())
		{
			npc* listed = find_npc(summon_id);
			if (listed == nullptr || listed->dead)
			{
				continue;
			}
			npc& summon = *listed;
			const inherit_verdict verdict = summon_inherit_verdict(
				summon.summoner_character_id, owner.character_id, target_id, owner.entity.id(),
				target_owner_character, defensive, m_combat.spells.summon_defends_summoner, now,
				summon.next_inherit_time);
			if (verdict != inherit_verdict::accept)
			{
				continue;
			}
			// Same map as the target (not the owner), or it paths into a wall until it expires.
			if (summon.map_id != target_map)
			{
				continue;
			}
			// Already on it: no floor refresh, since the floor bounds changes, not confirmations.
			if (summon.target_id == target_id)
			{
				continue;
			}
			// The summon's own permission decides; only forbidden refuses, since the owner's attack already
			// supplied the force a needs_force target asks for.
			const game::combatant_identity self = game::identity_of_creature(summon.entity);
			if (game::attack_permission_of(self, foe, m_combat.pvp) == game::attack_permission::forbidden)
			{
				continue;
			}
			const std::uint32_t before = summon.target_id;
			take_target(summon, target_id);
			note_engaged(summon, before, scripts::engage_cause::summoner_order, now);
			summon.next_decision_time = now; // plan toward it on this tick, not on the next half-second
			summon.next_inherit_time = now + floor_seconds;
		}
	}

	void world_runtime::nudge_summon_aside(const client_session& owner, int x, int y, double now)
	{
		namespace game = hb::shared::game;

		if (owner.character_id == 0)
		{
			return;
		}
		const game::map_data* map = m_maps.map_of(owner.map_id);
		if (map == nullptr)
		{
			return;
		}
		for (const std::uint32_t summon_id : m_activity.summons())
		{
			npc* listed = find_npc(summon_id);
			if (listed == nullptr)
			{
				continue;
			}
			npc& summon = *listed;
			if (summon.dead || summon.summoner_character_id != owner.character_id ||
			    summon.map_id != owner.map_id || summon.entity.tile_x() != x || summon.entity.tile_y() != y)
			{
				continue;
			}
			// The free neighbour furthest from the owner, so a corridor clears away from their walk.
			int best_x = 0;
			int best_y = 0;
			int best_gain = 0;
			const int here_gap = game::chebyshev_distance(x, y, owner.entity.tile_x(), owner.entity.tile_y());
			for (int dy = -1; dy <= 1; ++dy)
			{
				for (int dx = -1; dx <= 1; ++dx)
				{
					if (dx == 0 && dy == 0)
					{
						continue;
					}
					const int step_x = x + dx;
					const int step_y = y + dy;
					if (!map->is_passable(step_x, step_y) ||
					    tile_occupied(owner.map_id, step_x, step_y, summon.entity.id()))
					{
						continue;
					}
					const int gain = game::chebyshev_distance(step_x, step_y, owner.entity.tile_x(),
					                                          owner.entity.tile_y()) -
					                 here_gap;
					if (best_gain == 0 || gain > best_gain)
					{
						best_gain = gain == 0 ? 1 : gain; // any free tile beats standing in the doorway
						best_x = step_x;
						best_y = step_y;
					}
				}
			}
			if (best_gain == 0)
			{
				continue; // boxed in: nothing this can do, and the owner's reject stands as it always did
			}
			// A one-tile path taken now; the decision clock waits one interval so decide_npc does not clear it.
			summon.path.assign(1, game::tile_coord{best_x, best_y});
			summon.path_index = 0;
			summon.next_step_time = now;
			summon.next_decision_time = std::max(summon.next_decision_time, now + npc_decision_interval_seconds);
		}
	}

	bool world_runtime::find_free_tile_near(int origin_x, int origin_y, int radius,
	                                        const std::function<bool(int, int)>& is_free, int& out_x,
	                                        int& out_y)
	{
		// Ring by ring, nearest first, from ring 1: the origin is the tile being avoided.
		for (int ring = 1; ring <= radius; ++ring)
		{
			// The ring's perimeter only, which keeps the nearest-first order.
			for (int dy = -ring; dy <= ring; ++dy)
			{
				for (int dx = -ring; dx <= ring; ++dx)
				{
					if (std::max(std::abs(dx), std::abs(dy)) != ring)
					{
						continue; // an inner tile: a previous ring already asked about it
					}
					const int candidate_x = origin_x + dx;
					const int candidate_y = origin_y + dy;
					if (is_free(candidate_x, candidate_y))
					{
						out_x = candidate_x;
						out_y = candidate_y;
						return true;
					}
				}
			}
		}
		return false;
	}

	bool world_runtime::resolve_landing_tile(int x, int y, int radius,
	                                         const std::function<bool(int, int)>& is_free, int& out_x,
	                                         int& out_y)
	{
		// Every player placement: here if free, else the nearest free tile within radius. A full refusal walks
		// 3,720 tiles at radius 30, once per placement, never per tick.
		if (is_free(x, y))
		{
			out_x = x;
			out_y = y;
			return true;
		}
		return find_free_tile_near(x, y, radius, is_free, out_x, out_y);
	}

	bool world_runtime::spell_summons(const spell_definition& spell)
	{
		namespace game = hb::shared::game;

		// Found by walking its outcomes (the authority, as for the ward gate).
		return std::any_of(spell.outcomes.begin(), spell.outcomes.end(),
		                   [](const spell_outcome_def& outcome)
		                   {
			                   return static_cast<game::outcome_kind>(outcome.kind) == game::outcome_kind::summon;
		                   });
	}

	bool world_runtime::summon_map_full(const client_session& caster, const spell_definition& spell) const
	{
		return spell_summons(spell) && map_room(caster.map_id) <= 0;
	}

	bool world_runtime::summon_placement_blocked(const client_session& caster,
	                                             const spell_definition& spell) const
	{
		namespace game = hb::shared::game;

		// Only a spell that summons is judged.
		if (!spell_summons(spell))
		{
			return false;
		}
		const game::map_data* map = m_maps.map_of(caster.map_id);
		if (map == nullptr)
		{
			return false; // no map to search: leave the refusal to the resolver, which says so in its note
		}
		int placed_x = 0;
		int placed_y = 0;
		return !find_free_tile_near(
			caster.entity.tile_x(), caster.entity.tile_y(), m_combat.spells.summon_placement_radius_tiles,
			[this, map, &caster](int x, int y)
			{ return map->is_passable(x, y) && !tile_occupied(caster.map_id, x, y, 0); },
			placed_x, placed_y);
	}

	npc* world_runtime::summon_creature(const client_session& caster, const spell_outcome_def& outcome,
	                                    std::int64_t map_id, double now, std::string& note)
	{
		namespace game = hb::shared::game;

		// `outcome` is already the roll group's winner (spells.md 4.50 item 7). The skill filter is not built
		// (no skill system yet; PM instruction).
		const creature_template* tmpl = m_creatures.template_of(outcome.creature_id);
		if (tmpl == nullptr)
		{
			note = std::format("skip - creature {} is not in the catalog", outcome.creature_id);
			return nullptr;
		}
		const int summon_cap = m_combat.spells.summon_max_per_caster;
		const int alive = live_summon_count(caster.character_id);
		if (alive >= summon_cap)
		{
			// The cap bounds the world and is a balance dial (see decisions/server-tuning.md, summon_max_per_caster).
			note = std::format("skip - caster already holds {} summon(s), cap {}", alive, summon_cap);
			return nullptr;
		}
		const game::map_data* map = m_maps.map_of(map_id);
		if (map == nullptr)
		{
			note = std::format("skip - '{}' is not a loaded map", m_maps.label_of(map_id));
			return nullptr;
		}
		if (map_room(map_id) <= 0)
		{
			// Every creature counts toward the map's limit (HB-0416); the release gate refuses this first, but the
			// map can fill during the wind-up.
			note = std::format("skip - '{}' holds its creature limit of {}", m_maps.label_of(map_id),
			                   m_creatures.creature_limit_of(map_id));
			return nullptr;
		}
		// Placed on a free tile near the summoner, never the aim tile (user, 2026-09-08): passable (not merely
		// walkable - no lake) and unoccupied by any body, the summoner included (see decisions/server-tuning.md).
		int x = 0;
		int y = 0;
		if (!find_free_tile_near(caster.entity.tile_x(), caster.entity.tile_y(),
		                         m_combat.spells.summon_placement_radius_tiles,
		                         [this, map, map_id](int tile_x, int tile_y)
		                         { return map->is_passable(tile_x, tile_y) &&
		                                  !tile_occupied(map_id, tile_x, tile_y, 0); },
		                         x, y))
		{
			// Boxed in: the release gate refuses this, but a tile can fill during the wind-up, so a note, not a notice.
			note = std::format("skip - no free tile within {} of the summoner at ({},{})",
			                   m_combat.spells.summon_placement_radius_tiles, caster.entity.tile_x(),
			                   caster.entity.tile_y());
			return nullptr;
		}

		// A synthetic spawn def, built by the normal creature path; id 0 belongs to no spawn cap.
		creature_spawn_def conjured;
		conjured.id = 0;
		conjured.creature_id = tmpl->id;
		conjured.map_id = map_id;
		conjured.facing = creature_spawn_def::spawn_facing_random;
		npc instance = roll_creature(conjured, *tmpl, x, y, spawn_kind::summon);
		// The caster's faction (1999, Game.cpp:19271), or it would attack its summoner; ownership is separate.
		instance.entity.set_faction(caster.entity.get_faction());
		// Owned by character id, never object id: the durable identity the cap counts by (user, 2026-09-08).
		instance.summoner_character_id = caster.character_id;
		// It heels from arrival; decide_npc re-derives the state every tick.
		instance.state = npc::ai_state::follow;
		// Every summon lasts summons.lifetime_minutes from now, whatever its row authors (user, 2026-10-08).
		const double lifetime = static_cast<double>(m_summon_tuning.lifetime_minutes) * units::seconds_per_minute;
		instance.expires_at_seconds = now + lifetime;
		// Never persisted, or every reboot would restore it (see decisions/server-tuning.md, summoner_character_id).
		npc* placed = &add_npc(std::move(instance), now, spawn_kind::summon);
		// Shown on the conjuring tick: add_npc streams nobody, and a still summoner would otherwise wait for the
		// summon's first step to announce it (HB-0412).
		restream_subject(placed->entity.id());
		// The note records where it actually landed.
		note = std::format("'{}' guid {} at ({},{}) for {:.0f}s ({} of {} alive)", placed->internal_name,
		                   placed->entity.id(), x, y, lifetime, alive + 1, summon_cap);
		return placed;
	}

	std::uint32_t world_runtime::summon_remaining_ms(const npc& summon, double now)
	{
		if (summon.expires_at_seconds <= now)
		{
			return 0;
		}
		const double remaining_ms = (summon.expires_at_seconds - now) * units::milliseconds_per_second;
		return static_cast<std::uint32_t>(std::min(remaining_ms,
		                                           static_cast<double>(std::numeric_limits<std::uint32_t>::max())));
	}

	void world_runtime::dismiss_summon(npc& summon, scripts::despawn_reason reason, double now)
	{
		if (summon.dead)
		{
			return;
		}
		// Not a kill: no creature_before_death (so no death spell), and the callers that pay for a kill (experience,
		// creature_on_death, player_after_kill) are never reached. It lies as a corpse, and the reaping despawns it.
		summon.dismissed_as = reason;
		lay_creature_dead(summon, now);
		broadcast_status(summon); // observers see it die, as for a killed creature
	}

	void world_runtime::dismiss_summons_of(std::int64_t owner_character_id, scripts::despawn_reason reason,
	                                       double now)
	{
		if (owner_character_id == 0)
		{
			return;
		}
		// Copied first: laying one dead edits the rosters this walks.
		const std::vector<std::uint32_t> candidates = m_activity.summons();
		for (const std::uint32_t id : candidates)
		{
			npc* summon = find_npc(id);
			if (summon != nullptr && summon->summoner_character_id == owner_character_id)
			{
				dismiss_summon(*summon, reason, now);
			}
		}
	}

	void world_runtime::bring_summons(const client_session& owner, double now)
	{
		namespace game = hb::shared::game;
		const game::map_data* map = m_maps.map_of(owner.map_id);
		if (owner.character_id == 0 || map == nullptr)
		{
			return;
		}
		for (const std::uint32_t id : m_activity.summons())
		{
			npc* summon = find_npc(id);
			if (summon == nullptr || !summon_left_behind(*summon, owner.character_id, owner.map_id))
			{
				continue;
			}
			int x = 0;
			int y = 0;
			if (!find_free_tile_near(owner.entity.tile_x(), owner.entity.tile_y(),
			                         m_combat.spells.summon_placement_radius_tiles,
			                         [this, map, &owner](int tile_x, int tile_y)
			                         { return map->is_passable(tile_x, tile_y) &&
			                                  !tile_occupied(owner.map_id, tile_x, tile_y, 0); },
			                         x, y))
			{
				log::debug("summon {} stays on '{}' - no free tile beside its summoner on '{}'", id,
				           m_maps.label_of(summon->map_id), m_maps.label_of(owner.map_id));
				continue;
			}
			cancel_pending_swing(summon->entity.id()); // a warped swing lands nowhere (HB-0637)
			move_summon_to_owner(m_activity, *summon, owner.map_id, x, y, now);
			sync_tile(*summon);
			// Every observer is reconciled: gone from the map it left, appearing on this one.
			restream_subject(id);
		}
	}

	bool world_runtime::summon_left_behind(const npc& summon, std::int64_t owner_character_id,
	                                       std::int64_t owner_map_id)
	{
		// Character 0 owns nothing (live_summon_count's reading); a corpse stays where it fell.
		return owner_character_id != 0 && !summon.dead && summon.summoner_character_id == owner_character_id &&
		       summon.map_id != owner_map_id;
	}

	void world_runtime::move_summon_to_owner(creature_activity& activity, npc& summon, std::int64_t map_id, int x,
	                                         int y, double now)
	{
		activity.change_map(summon, map_id); // sets summon.map_id
		summon.entity.set_tile(static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
		summon.entity.start_rest();
		// It arrives at heel, with nothing carried over from the map it left.
		summon.spawn_x = x;
		summon.spawn_y = y;
		summon.step_from_x = x;
		summon.step_from_y = y;
		summon.moving_streamed = false;
		summon.target_id = 0;
		summon.leash_pulled = false;
		summon.post = npc::post_stand::none;
		summon.state = npc::ai_state::follow;
		summon.path.clear();
		summon.path_index = 0;
		summon.next_decision_time = now;
		summon.next_step_time = now + summon.step_pause;
	}
} // namespace hb::server
