#include "world_runtime.h"

#include "shared/game/attack_reach.h"
#include "shared/game/relationship.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The world runtime's creature AI: chase and leash rules, prey, decisions, wake / sleep and the npc tick.
// Members declared in world_runtime.h.

namespace hb::server
{

	// --- THE THREE PET RULES, PURE (user, 2026-09-08) ---

	world_runtime::follow_intent world_runtime::summon_follow_intent(bool owner_present, int gap_to_owner,
	                                                                 int follow_distance)
	{
		if (!owner_present)
		{
			// No owner on this map, before any distance; reversible, since the link is a character id.
			return follow_intent::orphaned;
		}
		// At the heel distance is close enough (see decisions/server-tuning.md, summon_follow_distance_tiles).
		return gap_to_owner <= follow_distance ? follow_intent::hold : follow_intent::close;
	}

	std::size_t world_runtime::follow_path_keep(std::size_t path_length, int follow_distance)
	{
		// Drop the tail: the path ends on the owner's occupied tile. A negative distance never extends it.
		const std::size_t drop = static_cast<std::size_t>(std::max(0, follow_distance));
		return path_length > drop ? path_length - drop : 0;
	}

	void world_runtime::take_target(npc& subject, std::uint32_t target_id)
	{
		subject.target_id = target_id;
		subject.chase_contact = {subject.entity.tile_x(), subject.entity.tile_y()};
		subject.state = npc::ai_state::chase;
		subject.path.clear();
		subject.path_index = 0;
		subject.chase_planned = false;
		subject.leash_pulled = false;
		subject.evade_logged_ids.clear();
		subject.post = npc::post_stand::none; // it leaves for the target; return_to_post starts over afterwards
		subject.chase_best_gap = npc::chase_gap_unmeasured; // the give-up clock starts at its first decision
		subject.chase_progress_time = 0.0;
		subject.chase_path_reaches = true; // no search has said otherwise yet
		subject.closing_in = false;
	}

	bool world_runtime::shuns_creatures(const client_session& session, double now)
	{
		return arrival_protected(session, now) || in_god_mode(session);
	}

	void world_runtime::release_creature_locks_on(std::uint32_t player_id, double now)
	{
		// The chase-drop owns letting go (its hooks and state reset); this only brings the decision forward.
		for (npc& creature : m_npcs)
		{
			if (creature.target_id == player_id)
			{
				creature.next_decision_time = std::min(creature.next_decision_time, now);
			}
		}
	}

	void world_runtime::switch_target(npc& subject, std::uint32_t target_id)
	{
		if (subject.state != npc::ai_state::chase || subject.target_id == 0)
		{
			take_target(subject, target_id);
			return;
		}
		// The contact point, the give-up clock and the leash state stand; only the plan is thrown away, so the next
		// decision paths toward the new target.
		subject.target_id = target_id;
		subject.path.clear();
		subject.path_index = 0;
		subject.chase_planned = false;
	}

	bool world_runtime::terrain_offers_path(const npc& subject)
	{
		return subject.chase_path_reaches;
	}

	bool world_runtime::path_reaches(const std::vector<hb::shared::game::tile_coord>& path,
	                                 hb::shared::game::tile_coord goal)
	{
		return !path.empty() && path.back() == goal;
	}

	void world_runtime::judge_chase_progress(npc& subject, int gap, int reach, bool rooted, double now)
	{
		const bool judged_before = subject.chase_best_gap != npc::chase_gap_unmeasured;
		if (rooted && judged_before)
		{
			subject.chase_progress_time += now - subject.chase_judged_time; // paused, not started over
		}
		subject.chase_judged_time = now;
		const bool nearer = gap < subject.chase_best_gap;
		subject.chase_best_gap = std::min(subject.chase_best_gap, gap);
		// In reach it is waiting on its own swing, and with a path it is waiting on the bodies in its way:
		// neither is being stuck (user, 2026-10-01).
		if (nearer || gap <= reach || terrain_offers_path(subject))
		{
			subject.chase_progress_time = std::max(subject.chase_progress_time, now);
		}
	}

	bool world_runtime::target_ignored(const npc& subject, std::uint32_t target_id, double now)
	{
		return target_id != 0 && subject.ignored_target_id == target_id && now < subject.ignored_target_until;
	}

	void world_runtime::end_ignore_at_home(npc& subject)
	{
		if (!subject.ignore_ends_at_home || !leash_return_done(subject))
		{
			return;
		}
		subject.ignore_ends_at_home = false;
		subject.ignored_target_id = 0;
	}

	bool world_runtime::chase_stalled(const npc& subject, double now, double give_up_seconds)
	{
		return subject.chase_best_gap != npc::chase_gap_unmeasured &&
		       now - subject.chase_progress_time >= give_up_seconds;
	}

	bool world_runtime::drop_pulls_leash(chase_drop_reason drop, const npc& subject, bool leashed_to_owner)
	{
		if (leashed_to_owner)
		{
			return false;
		}
		const bool sends_home = drop == chase_drop_reason::leashed || drop == chase_drop_reason::strayed ||
		                        drop == chase_drop_reason::gave_up;
		// A random spawn has no home to be sent to (HB-0393): it wanders on from where the chase ended.
		return sends_home && !subject.random_spawn && !leash_return_done(subject);
	}

	bool world_runtime::may_acquire(const npc& subject)
	{
		return !subject.leash_pulled;
	}

	bool world_runtime::leash_return_done(const npc& subject)
	{
		// Beside a post another body holds is back (user, 2026-10-01, HB-0274).
		if (subject.wander_radius <= 0 && subject.post == npc::post_stand::beside)
		{
			return true;
		}
		const int from_spawn = hb::shared::game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(),
		                                                            subject.spawn_x, subject.spawn_y);
		return from_spawn <= std::max(0, subject.wander_radius);
	}

	bool world_runtime::within_spawn_leash(const npc& subject, std::optional<hb::shared::game::tile_coord> striker)
	{
		if (!striker.has_value())
		{
			return false;
		}
		if (subject.leash_radius == creature_template::chase_unlimited)
		{
			return true;
		}
		return hb::shared::game::chebyshev_distance(striker->x, striker->y, subject.spawn_x, subject.spawn_y) <=
		       subject.leash_radius;
	}

	bool world_runtime::strike_evaded(npc& victim, std::uint32_t source_id)
	{
		if (!victim.leash_pulled)
		{
			return false;
		}
		// Where the striker stands, when it stands anywhere on this map.
		std::optional<hb::shared::game::tile_coord> striker;
		if (const client_session* player = find_session(source_id);
		    player != nullptr && player->entered && player->map_id == victim.map_id)
		{
			striker = hb::shared::game::tile_coord{player->entity.tile_x(), player->entity.tile_y()};
		}
		else if (const npc* creature = find_npc(source_id); creature != nullptr && creature->map_id == victim.map_id)
		{
			striker = hb::shared::game::tile_coord{creature->entity.tile_x(), creature->entity.tile_y()};
		}
		if (within_spawn_leash(victim, striker))
		{
			return false;
		}
		// Once per striker per return: a field or a poison would repeat it every tick.
		if (std::ranges::find(victim.evade_logged_ids, source_id) == victim.evade_logged_ids.end())
		{
			victim.evade_logged_ids.push_back(source_id);
			log::debug("npc {} evades {}: outside the leash of its spawn {},{} (leash {}) while it heads back",
			           victim.entity.id(), source_id, victim.spawn_x, victim.spawn_y, victim.leash_radius);
		}
		return true;
	}

	world_runtime::leash_verdict world_runtime::judge_leash(hb::shared::game::tile_coord anchor, int leash_tiles,
	                                                        hb::shared::game::tile_coord here,
	                                                        hb::shared::game::tile_coord target,
	                                                        leash_measure measure)
	{
		namespace game = hb::shared::game;
		leash_verdict verdict;
		if (leash_tiles == creature_template::chase_unlimited)
		{
			return verdict; // no leash: neither the target nor the creature is ever past it
		}
		if (measure == leash_measure::target)
		{
			// A tether, not a leash: the creature may go anywhere, its target only so far from it.
			verdict.target_beyond = game::chebyshev_distance(target.x, target.y, here.x, here.y) > leash_tiles;
			return verdict;
		}
		// The creature's own travel, always; where the target stands only for a pet's leash to its summoner.
		verdict.target_beyond = measure == leash_measure::creature_and_target &&
		                        game::chebyshev_distance(target.x, target.y, anchor.x, anchor.y) > leash_tiles;
		verdict.we_strayed = game::chebyshev_distance(here.x, here.y, anchor.x, anchor.y) > leash_tiles;
		return verdict;
	}

	world_runtime::chase_leash world_runtime::leash_of(const npc& subject, const client_session* present_owner) const
	{
		if (subject.is_summon() && present_owner != nullptr)
		{
			// A pet's anchor is a person.
			return {{present_owner->entity.tile_x(), present_owner->entity.tile_y()},
			        m_combat.spells.summon_leash_tiles, leash_measure::creature_and_target, true};
		}
		if (subject.random_spawn)
		{
			// HB-0393 (user, 2026-10-07): chase_distance is how far its target may get from it, wherever it is.
			return {{subject.entity.tile_x(), subject.entity.tile_y()}, subject.leash_radius, leash_measure::target,
			        false};
		}
		return {subject.chase_contact, subject.leash_radius, leash_measure::creature, false};
	}

	bool world_runtime::chase_replan_due(const npc& subject, hb::shared::game::tile_coord here,
	                                     hb::shared::game::tile_coord target)
	{
		if (!subject.chase_planned || subject.chase_planned_target_id != subject.target_id ||
		    subject.chase_planned_target != target)
		{
			return true;
		}
		// The map does not change, so a search from the tile the last one started on finds the same nothing.
		const bool ran_out = subject.path_index >= subject.path.size();
		return ran_out && subject.chase_planned_from != here;
	}

	world_runtime::chase_drop_reason world_runtime::resolve_chase_drop(bool target_ok, bool target_concealed,
	                                                                   bool target_leashed, bool we_strayed,
	                                                                   bool stalled)
	{
		// Gone first: every other reason describes a target that is still there.
		if (!target_ok)
		{
			return chase_drop_reason::target_lost;
		}
		// Concealment before the leashes: it is the one the target chose (spells.md 4.67).
		if (target_concealed)
		{
			return chase_drop_reason::concealed;
		}
		if (target_leashed)
		{
			return chase_drop_reason::leashed;
		}
		if (we_strayed)
		{
			return chase_drop_reason::strayed;
		}
		// Last: every reason above explains the drop better than the clock does.
		if (stalled)
		{
			return chase_drop_reason::gave_up;
		}
		return chase_drop_reason::keep;
	}

	world_runtime::client_session* world_runtime::present_owner_of(const npc& subject)
	{
		// By character id; an owner on another map counts as absent.
		client_session* owner = subject.is_summon() ? find_session_by_character(subject.summoner_character_id)
		                                            : nullptr;
		return owner != nullptr && owner->map_id == subject.map_id ? owner : nullptr;
	}

	world_runtime::prey_terms world_runtime::prey_terms_of(const npc& subject, const client_session* present_owner,
	                                                       double now) const
	{
		const chase_leash leash = leash_of(subject, present_owner);
		prey_terms terms;
		terms.self = hb::shared::game::identity_of_creature(subject.entity);
		// A target taken now has this tile for its contact point; a pet's anchor stays its summoner.
		terms.anchor = leash.to_owner ? leash.anchor
		                              : hb::shared::game::tile_coord{subject.entity.tile_x(), subject.entity.tile_y()};
		terms.leash_tiles = leash.tiles;
		terms.measure = leash.measure;
		terms.now = now;
		return terms;
	}

	bool world_runtime::owner_side_of(const npc& subject, std::uint32_t id) const
	{
		if (!subject.is_summon() || id == 0)
		{
			return false;
		}
		if (const client_session* owner = find_session_by_character(subject.summoner_character_id);
		    owner != nullptr && owner->entity.id() == id)
		{
			return true;
		}
		const npc* creature = find_npc(id);
		return creature != nullptr && creature->summoner_character_id == subject.summoner_character_id;
	}

	bool world_runtime::player_is_prey(const npc& subject, const client_session& candidate,
	                                   const prey_terms& terms) const
	{
		namespace game = hb::shared::game;
		// A dead player is a corpse, never a target.
		if (!candidate.entered || candidate.dead || candidate.map_id != subject.map_id)
		{
			return false;
		}
		// The target it gave up on is passed over until its ignore time is out (HB-0278).
		if (target_ignored(subject, candidate.entity.id(), terms.now))
		{
			return false;
		}
		// A guard ignores travelers; a summon never hunts its summoner, whom a criminal brand reads as an enemy.
		const game::combatant_identity identity = game::identity_of_player(candidate.entity);
		const bool aggressor = terms.aggressor_id != 0 && candidate.entity.id() == terms.aggressor_id;
		if ((!aggressor && game::compute_relationship(terms.self, identity) != game::relationship::enemy) ||
		    (subject.is_summon() && candidate.character_id == subject.summoner_character_id))
		{
			return false;
		}
		// Invisibility hides from creatures too (spells.md 4.67), and a player still loading the map (HB-0151) or in
		// god mode (HB-0724) is not hunted; the chase-drop agrees with all three.
		if (concealed_from_viewer(terms.self, subject.entity.id(), candidate.entity.id(), identity) ||
		    shuns_creatures(candidate, terms.now))
		{
			return false;
		}
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		return judge_leash(terms.anchor, terms.leash_tiles, here,
		                   {candidate.entity.tile_x(), candidate.entity.tile_y()}, terms.measure)
			.holds();
	}

	bool world_runtime::creature_is_prey(const npc& subject, const npc& candidate, const prey_terms& terms) const
	{
		namespace game = hb::shared::game;
		// HB-0638: an invulnerable creature is never prey, even as the one that struck first.
		if (&candidate == &subject || candidate.dead || candidate.map_id != subject.map_id || refuses_harm(candidate) ||
		    target_ignored(subject, candidate.entity.id(), terms.now))
		{
			return false;
		}
		// Only creatures this one is hostile to (a guard -> an enemy monster), and only ones it can see.
		const game::combatant_identity identity = game::identity_of_creature(candidate.entity);
		const bool aggressor = terms.aggressor_id != 0 && candidate.entity.id() == terms.aggressor_id;
		if ((!aggressor && game::compute_relationship(terms.self, identity) != game::relationship::enemy) ||
		    concealed_from_viewer(terms.self, subject.entity.id(), candidate.entity.id(), identity))
		{
			return false;
		}
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		return judge_leash(terms.anchor, terms.leash_tiles, here,
		                   {candidate.entity.tile_x(), candidate.entity.tile_y()}, terms.measure)
			.holds();
	}

	world_runtime::client_session* world_runtime::nearest_prey_player(const npc& subject, int radius,
	                                                                  const prey_terms& terms)
	{
		// The index asks the filters only of a candidate nearer than the best so far; a tie goes to the earlier
		// session, as a scan of m_clients gives it.
		const std::optional<tile_index::occupant> found = m_tiles.nearest(
			subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(), radius,
			tile_index::occupant_kind::player,
			[this, &subject, &terms](const tile_index::occupant& listed)
			{
				const client_session* candidate = find_session_by_sequence(listed.order);
				return candidate != nullptr && player_is_prey(subject, *candidate, terms);
			});
		return found.has_value() ? find_session_by_sequence(found->order) : nullptr;
	}

	npc* world_runtime::nearest_prey_creature(const npc& subject, int radius, const prey_terms& terms)
	{
		// A tie goes to the earlier creature in the map's roster, as a scan of it gives it.
		const std::optional<tile_index::occupant> found = m_tiles.nearest(
			subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(), radius,
			tile_index::occupant_kind::creature,
			[this, &subject, &terms](const tile_index::occupant& listed)
			{
				const npc* candidate = find_npc(listed.id);
				return candidate != nullptr && creature_is_prey(subject, *candidate, terms);
			});
		return found.has_value() ? find_npc(found->id) : nullptr;
	}

	world_runtime::found_prey world_runtime::nearest_prey(const npc& subject, int radius, const prey_terms& terms)
	{
		const std::optional<tile_index::occupant> found = m_tiles.nearest(
			subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(), radius, std::nullopt,
			[this, &subject, &terms](const tile_index::occupant& listed)
			{
				if (listed.kind == tile_index::occupant_kind::player)
				{
					const client_session* candidate = find_session_by_sequence(listed.order);
					return candidate != nullptr && player_is_prey(subject, *candidate, terms);
				}
				const npc* candidate = find_npc(listed.id);
				return candidate != nullptr && creature_is_prey(subject, *candidate, terms);
			});
		found_prey prey;
		if (!found.has_value())
		{
			return prey;
		}
		if (found->kind == tile_index::occupant_kind::player)
		{
			prey.player = find_session_by_sequence(found->order);
		}
		else
		{
			prey.creature = find_npc(found->id);
		}
		return prey;
	}

	void world_runtime::wake_creature(npc& subject, double now, scripts::wake_cause cause)
	{
		if (m_activity.wake(subject, now))
		{
			start_awake(subject, now, cause);
		}
	}

	void world_runtime::start_awake(npc& subject, double now, scripts::wake_cause cause)
	{
		// A crowd woken by one step must not all think on one tick: each first decision falls somewhere in the next
		// decision interval, out of sight in the margin beyond the view range.
		const double first_decision = now + m_roll.range_real(0.0, npc_decision_interval_seconds);
		subject.next_decision_time = first_decision;
		subject.next_step_time = std::max(subject.next_step_time, first_decision);
		// The time asleep is not caught up: a creature woken wounded waits its regen_time first.
		restart_regen_clock(subject, now);
		static_cast<void>(fire_hook<scripts::hook_creature_after_wake>(
			subject, now, [cause](const scripts::hook_context& context)
			{ return scripts::hook_creature_after_wake{.context = context, .cause = cause}; }));
	}

	void world_runtime::wake_creatures_near(const client_session& session, double now)
	{
		namespace game = hb::shared::game;
		// A corpse wakes nothing, as it keeps nothing awake (nearest_player).
		if (!session.entered || session.dead)
		{
			return;
		}
		for (const std::uint32_t id : sleepers_near(session))
		{
			npc* subject = find_npc(id);
			if (subject != nullptr && !subject->awake && !subject->dead)
			{
				wake_creature(*subject, now, scripts::wake_cause::player_near);
			}
		}
	}

	std::vector<std::uint32_t> world_runtime::sleepers_near(const client_session& session) const
	{
		// Roster order (the old scan's) is restored by the sort: each wake draws from the roll, so the draws must
		// fall to the same creatures.
		std::vector<std::uint32_t> ids;
		m_tiles.for_each_within(session.map_id, session.entity.tile_x(), session.entity.tile_y(),
		                        m_npc_activation_radius_tiles, tile_index::occupant_kind::creature,
		                        [this, &ids](const tile_index::occupant& listed)
		                        {
			                        const npc* subject = find_npc(listed.id);
			                        if (subject != nullptr && !subject->awake && !subject->dead)
			                        {
				                        ids.push_back(listed.id);
			                        }
		                        });
		std::ranges::sort(ids, [this](std::uint32_t left, std::uint32_t right)
		                  { return find_npc(left)->roster_order < find_npc(right)->roster_order; });
		return ids;
	}

	void world_runtime::sleep_settled_creatures(double now)
	{
		write_unit unit;
		unit.label = std::string(unit_creature_sleep_save);
		std::vector<npc*> sleepers;
		for (const std::uint32_t id : m_sleep_ids)
		{
			npc* subject = find_npc(id);
			if (subject == nullptr ||
			    !creature_activity::may_sleep(*subject, now, m_creature_tuning.sleep_grace_seconds))
			{
				continue;
			}
			// The grace clock is refreshed at the decision cadence; the last word is asked here, exactly.
			if (timed_player_near(*subject, m_npc_activation_radius_tiles))
			{
				subject->last_player_near_seconds = now;
				continue;
			}
			// One save through the gate, then no simulation and no saves until it is woken.
			if (std::optional<write_op> row = take_creature_save(*subject, now, false))
			{
				unit.ops.push_back(std::move(*row));
			}
			sleepers.push_back(subject);
		}
		m_activity.put_to_sleep(sleepers);
		if (!unit.ops.empty())
		{
			m_persistence.enqueue(std::move(unit));
		}
	}

	void world_runtime::decide_npc(npc& subject, const hb::shared::game::map_data& map, double now)
	{
		namespace game = hb::shared::game;

		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};

		// The owner is re-resolved every decision (user, 2026-09-08). Costs nothing for non-summons.
		client_session* owner = present_owner_of(subject);
		const bool owner_present = owner != nullptr;

		// On its post again after standing off it (HB-0274).
		if (subject.post != npc::post_stand::none && here.x == subject.spawn_x && here.y == subject.spawn_y)
		{
			subject.post = npc::post_stand::none;
		}
		const int gap_to_owner =
			owner_present ? game::chebyshev_distance(here.x, here.y, owner->entity.tile_x(),
			                                         owner->entity.tile_y())
			              : 0;
		if (subject.is_summon() && !owner_present)
		{
			// Orphaned: an ordinary creature of the caster's faction, re-anchored where it stands (1999
			// ReleaseFollowMode, Game.cpp:21112). Reversible; one orphaned mid-chase finishes its fight first.
			if (subject.state == npc::ai_state::follow)
			{
				subject.spawn_x = here.x;
				subject.spawn_y = here.y;
				subject.state = npc::ai_state::wander;
				subject.path.clear();
				subject.path_index = 0;
				log::debug("summon {} lost its summoner (character {}) - wandering out its remaining lifetime",
				           subject.entity.id(), subject.summoner_character_id);
			}
		}
		else if (subject.is_summon() && subject.state == npc::ai_state::wander)
		{
			// Re-adopted: the owner is back and the summon has not expired, so it heels again.
			subject.state = npc::ai_state::follow;
			subject.path.clear();
			subject.path_index = 0;
		}

		// Resolve the target (player or creature) to position and map; the logic below needs only where it is.
		int target_x = 0;
		int target_y = 0;
		bool target_valid = false;
		// Can we still see the target? Resolved beside the position, since concealment is about the entity.
		bool target_concealed = false;
		std::int64_t target_map_id = 0;
		if (subject.target_id != 0)
		{
			const game::combatant_identity viewer = game::identity_of_creature(subject.entity);
			if (client_session* target_player = find_session(subject.target_id);
			    target_player != nullptr && !target_player->dead)
			{
				// a dead player resolves invalid, so the chase-drop sends the creature back to wander
				target_valid = true;
				target_map_id = target_player->map_id;
				target_x = target_player->entity.tile_x();
				target_y = target_player->entity.tile_y();
				// A player under arrival grace or in god mode is dropped through the concealment exit: still there,
				// not ours.
				target_concealed = shuns_creatures(*target_player, now) ||
				                   concealed_from_viewer(viewer, subject.entity.id(), target_player->entity.id(),
				                                         game::identity_of_player(target_player->entity));
			}
			else if (npc* target_creature = find_npc(subject.target_id);
			         target_creature != nullptr && !target_creature->dead)
			{
				target_valid = true;
				target_map_id = target_creature->map_id;
				target_x = target_creature->entity.tile_x();
				target_y = target_creature->entity.tile_y();
				// A concealed creature is asked the same question as a concealed player (none are seeded yet).
				target_concealed = concealed_from_viewer(viewer, subject.entity.id(),
				                                         target_creature->entity.id(),
				                                         game::identity_of_creature(target_creature->entity));
			}
		}

		// The leash: the creature's own travel from the point of contact - where it stood as it took the target
		// (HB-0272, HB-0273) - or, for a pet, the pet and its target from the summoner.
		const chase_leash chase = leash_of(subject, owner);
		const bool leashed_to_owner = chase.to_owner;
		// Sight only governs acquiring a target (HB-0413): a target within its farthest declared reach is never beyond
		// the leash, whatever the leash says.
		int leash = chase.tiles;
		if (subject.state == npc::ai_state::chase && !leashed_to_owner && leash != creature_template::chase_unlimited)
		{
			leash = std::max(leash, reach_of(subject));
		}
		const game::tile_coord chase_anchor = chase.anchor;

		// While chasing, drop a target that is gone or concealed from us, and break off when we strayed too far.
		if (subject.state == npc::ai_state::chase)
		{
			// A summon never holds its owner's side, however the target was taken (HB-0455).
			const bool target_ok =
				target_valid && target_map_id == subject.map_id && !owner_side_of(subject, subject.target_id);
			const leash_verdict leashed = judge_leash(chase_anchor, leash, here, {target_x, target_y}, chase.measure);
			// The give-up (user, 2026-10-01, HB-0278): the terrain offers no path, and no nearer and no strike
			// attempted for the whole window. A pet leashed to its owner is not asked.
			if (target_ok)
			{
				judge_chase_progress(subject, game::chebyshev_distance(here.x, here.y, target_x, target_y),
				                     reach_of(subject), gates_of(subject.statuses).blocks_move, now);
			}
			const bool stalled =
				!leashed_to_owner && chase_stalled(subject, now, m_combat.creature_chase_give_up_seconds);
			// Invisibility breaks a chase (spells.md 4.67): a fifth drop reason through the same exit, asked via
			// concealed_from_viewer, so pursuit and acquisition always agree.
			const chase_drop_reason drop =
				resolve_chase_drop(target_ok, target_concealed, leashed.target_beyond, leashed.we_strayed, stalled);
			if (drop != chase_drop_reason::keep)
			{
				const std::uint32_t lost_target_id = subject.target_id;
				// A leash pull (user, 2026-10-01): dropped by the leash or by a give-up outside its wander range,
				// it ignores every target until it is back. A pet heels instead.
				subject.leash_pulled = drop_pulls_leash(drop, subject, leashed_to_owner);
				const bool gave_up = drop == chase_drop_reason::gave_up;
				if (gave_up)
				{
					// It does not take that one target again for a while; pulled, only until it is home (user,
					// 2026-10-01).
					++m_report_ai.chase_give_ups;
					subject.ignored_target_id = subject.target_id;
					subject.ignored_target_until = now + m_combat.creature_give_up_ignore_seconds;
					subject.ignore_ends_at_home = subject.leash_pulled;
				}
				subject.target_id = 0;
				// A pet heels; anything else wanders on from where it stands and may acquire again below.
				subject.state = leashed_to_owner ? npc::ai_state::follow : npc::ai_state::wander;
				subject.path.clear();
				subject.path_index = 0;
				subject.chase_planned = false;
				target_valid = false;
				static_cast<void>(fire_hook<scripts::hook_creature_after_disengage>(
					subject, now,
					[&](const scripts::hook_context& context)
					{
						return scripts::hook_creature_after_disengage{.context = context,
						                                              .reason = disengage_reason_of(drop),
						                                              .target_id = lost_target_id,
						                                              .heading_home = subject.leash_pulled};
					}));
			}
		}

		// Home, wherever that happens: the target it gave up on from outside is fair game again.
		end_ignore_at_home(subject);

		// The leash pull ends where it is back in its wander range (or at heel again).
		if (subject.leash_pulled && (leashed_to_owner || leash_return_done(subject)))
		{
			subject.leash_pulled = false;
			subject.evade_logged_ids.clear();
		}

		// A script's pick of target (HB-0395), for a wanderer and a chaser alike: a switch keeps the leash anchor, and a
		// pick taken or a cancel skips the nearest-first search below.
		bool search_skipped = false;
		const bool may_pick = subject.state == npc::ai_state::wander || subject.state == npc::ai_state::follow ||
		                      subject.state == npc::ai_state::chase;
		if (subject.scripted && may_pick && may_acquire(subject))
		{
			const scripted_target picked = choose_scripted_target(subject, owner, now);
			search_skipped = picked.skip_search;
			if (picked.switched_to.has_value())
			{
				target_x = picked.switched_to->x;
				target_y = picked.switched_to->y;
				target_valid = true;
			}
		}

		// Acquire the nearest player or creature in aggro range that passes every filter (HB-0267): hostile,
		// seen, past its arrival grace, not its summoner and inside the leash test above. One search, both kinds on
		// equal footing (HB-0432), so a summon is found as a player is. Passive creatures never start a chase; a
		// heeling summon acquires on the same terms.
		if (!search_skipped && (subject.state == npc::ai_state::wander || subject.state == npc::ai_state::follow) &&
		    subject.is_aggressive && may_acquire(subject))
		{
			const prey_terms terms = prey_terms_of(subject, owner, now);
			const found_prey found = timed_nearest_prey(subject, subject.aggro_radius, terms);
			client_session* prey = found.player;
			npc* prey_npc = found.creature;
			const std::uint32_t before = subject.target_id;
			if (prey_npc != nullptr)
			{
				target_x = prey_npc->entity.tile_x();
				target_y = prey_npc->entity.tile_y();
				// hunted from out of every player's range: the prey wakes to fight or flee
				wake_creature(*prey_npc, now, scripts::wake_cause::hunted_by_creature);
				take_target(subject, prey_npc->entity.id());
			}
			else if (prey != nullptr)
			{
				target_x = prey->entity.tile_x();
				target_y = prey->entity.tile_y();
				take_target(subject, prey->entity.id());
			}
			note_engaged(subject, before, scripts::engage_cause::found_by_search, now);
			if (subject.target_id != 0)
			{
				target_valid = true;
			}
		}

		// (re)plan the path for the current state; creature_before_chase (HB-0405) may move where it stops, or cancel
		// this beat's plan (it walks the path it has)
		bool chase_cancelled = false;
		int stop_at_tiles = 0;
		int range = 0;
		if (subject.state == npc::ai_state::chase && target_valid)
		{
			range = game::chebyshev_distance(here.x, here.y, target_x, target_y);
			stop_at_tiles = reach_of(subject, subject.closing_in);
			// Past its swings' square, a spell's reach is the circle: count the gap that way (HB-0415).
			if (range > reach_of(subject, true))
			{
				range = hb::shared::game::reach_gap_tiles(target_x - here.x, target_y - here.y);
			}
			stop_at_tiles = scripted_stop_at(subject, range, stop_at_tiles, chase_cancelled, now);
		}
		if (subject.state == npc::ai_state::chase && target_valid && !chase_cancelled)
		{
			if (range <= stop_at_tiles)
			{
				// within hitting distance: hold position instead of pressing onto the target's tile
				subject.path.clear();
				subject.path_index = 0;
				subject.chase_planned = false;
			}
			else if (chase_replan_due(subject, here, {target_x, target_y}))
			{
				// Not every decision: the path in hand is walked until the target moves, it runs out or a step
				// is blocked (HB-0266). The drop checks and the acquisition above still ran.
				subject.path = timed_find_path(subject.map_id, map, here, {target_x, target_y});
				subject.chase_path_reaches = path_reaches(subject.path, {target_x, target_y});
				subject.path_index = 0;
				subject.chase_planned = true;
				subject.chase_planned_target_id = subject.target_id;
				subject.chase_planned_target = {target_x, target_y};
				subject.chase_planned_from = here;
			}
		}
		else if (subject.state == npc::ai_state::follow)
		{
			// The heel (user: "at least 2 tiles"): the shared mover and A*, planned to the owner's tile with the
			// last follow_distance steps trimmed.
			const follow_intent intent = summon_follow_intent(owner_present, gap_to_owner,
			                                                  m_combat.spells.summon_follow_distance_tiles);
			if (intent == follow_intent::close)
			{
				subject.path =
					timed_find_path(subject.map_id, map, here, {owner->entity.tile_x(), owner->entity.tile_y()});
				subject.path.resize(follow_path_keep(subject.path.size(),
				                                     m_combat.spells.summon_follow_distance_tiles));
				subject.path_index = 0;
			}
			else
			{
				// At heel (orphans are already wandering): stand, with no wander roll.
				subject.path.clear();
				subject.path_index = 0;
			}
		}
		// The wander choice is paced by the creature's own delay in tick_npcs (plan_wander_path): a wanderer's
		// path is left alone here, and is replaced only by an acquisition above.
	}

	world_runtime::found_prey world_runtime::timed_nearest_prey(const npc& subject, int radius, const prey_terms& terms)
	{
		const double started = monotonic_seconds();
		const found_prey found = nearest_prey(subject, radius, terms);
		++m_report_ai.search_calls;
		m_report_ai.search_seconds += monotonic_seconds() - started;
		return found;
	}

	bool world_runtime::timed_player_near(const npc& subject, int radius)
	{
		const double started = monotonic_seconds();
		const bool in_range = m_tiles.any_within(subject.map_id, subject.entity.tile_x(), subject.entity.tile_y(),
		                                         radius, tile_index::occupant_kind::player);
		++m_report_ai.search_calls;
		m_report_ai.search_seconds += monotonic_seconds() - started;
		return in_range;
	}

	std::vector<hb::shared::game::tile_coord> world_runtime::timed_find_path(
		std::int64_t map_id, const hb::shared::game::map_data& map, hb::shared::game::tile_coord from,
		hb::shared::game::tile_coord to)
	{
		namespace game = hb::shared::game;
		const map_passability passable(map);
		// A goal no path can reach still gets a search - the creature walks as near as it can - on a budget
		// that finds that nearest tile without burning the full one.
		const game::region_map* regions = regions_of(map_id);
		const bool unreachable = regions != nullptr && regions->unreachable(from, to);
		game::path_options options;
		if (unreachable)
		{
			options.max_expanded_nodes = unreachable_goal_node_budget;
			++m_report_ai.path_unreachable;
		}
		game::path_search_cost cost;
		const double started = monotonic_seconds();
		m_path_scratch.prepare(map.width, map.height);
		std::vector<game::tile_coord> path = game::find_path(passable, from, to, m_path_scratch, options, &cost);
		const double spent = monotonic_seconds() - started;
		++m_report_ai.path_calls;
		m_report_ai.path_seconds += spent;
		m_report_ai.path_max_seconds = std::max(m_report_ai.path_max_seconds, spent);
		const auto expanded = static_cast<std::size_t>(cost.expanded_nodes);
		m_report_ai.path_nodes += expanded;
		m_report_ai.path_max_nodes = std::max(m_report_ai.path_max_nodes, expanded);
		if (cost.budget_spent && !unreachable)
		{
			++m_report_ai.path_budget_hits;
		}
		return path;
	}

	const hb::shared::game::region_map* world_runtime::regions_of(std::int64_t map_id) const
	{
		const auto found = m_regions_by_id.find(map_id);
		return found != m_regions_by_id.end() ? &found->second : nullptr;
	}

	bool world_runtime::timed_tile_occupied(std::int64_t map_id, int x, int y, std::uint32_t exclude_id)
	{
		const double started = monotonic_seconds();
		const bool occupied = tile_occupied(map_id, x, y, exclude_id);
		++m_report_ai.occupancy_calls;
		m_report_ai.occupancy_seconds += monotonic_seconds() - started;
		return occupied;
	}

	void world_runtime::plan_wander_path(npc& subject, const hb::shared::game::map_data& map)
	{
		namespace game = hb::shared::game;
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};

		// A random reachable tile within wander_radius of the spawn point, via the shared m_roll. After a chase
		// its next goal lies inside its own patch again, which is the only thing that brings it back (HB-0265).
		// A posted creature never comes here: return_to_post. A random spawn has no patch (HB-0393, user
		// 2026-10-07): its spawn tile is ignored and each goal lies around where it stands.
		const game::tile_coord middle = subject.random_spawn ? here : game::tile_coord{subject.spawn_x, subject.spawn_y};
		game::tile_coord goal = middle;
		const game::region_map* regions = regions_of(subject.map_id);
		for (int attempt = 0; attempt < npc_wander_goal_attempts; ++attempt)
		{
			const int gx = middle.x + m_roll.range(-subject.wander_radius, subject.wander_radius);
			const int gy = middle.y + m_roll.range(-subject.wander_radius, subject.wander_radius);
			// A tile it cannot walk to (the far bank, a walled yard) is passed over like a blocked one.
			const bool cut_off = regions != nullptr && regions->unreachable(here, {gx, gy});
			// avoid aiming at a tile another entity already holds, so neighbours do not converge on one spot
			if (map.is_passable(gx, gy) && !cut_off &&
			    !timed_tile_occupied(subject.map_id, gx, gy, subject.entity.id()))
			{
				goal = {gx, gy};
				break;
			}
		}
		subject.path = timed_find_path(subject.map_id, map, here, goal);
		subject.path_index = 0;
	}

	std::optional<hb::shared::game::tile_coord> world_runtime::free_tile_beside_post(
		const npc& subject, const hb::shared::game::map_data& map)
	{
		namespace game = hb::shared::game;
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		const game::region_map* regions = regions_of(subject.map_id);
		std::optional<game::tile_coord> best;
		int best_distance = 0;
		// The eight tiles around the post, in compass order: the first of the nearest wins.
		for (int index = 0; index < static_cast<int>(game::direction_count); ++index)
		{
			const game::tile_delta step = game::direction_delta(static_cast<game::direction>(index));
			const game::tile_coord beside{subject.spawn_x + step.dx, subject.spawn_y + step.dy};
			const bool cut_off = regions != nullptr && regions->unreachable(here, beside);
			if (!map.is_passable(beside.x, beside.y) || cut_off ||
			    timed_tile_occupied(subject.map_id, beside.x, beside.y, subject.entity.id()))
			{
				continue;
			}
			const int distance = game::chebyshev_distance(here.x, here.y, beside.x, beside.y);
			if (!best.has_value() || distance < best_distance)
			{
				best = beside;
				best_distance = distance;
			}
		}
		return best;
	}

	void world_runtime::settle_beside_post(npc& subject, double now)
	{
		subject.post = npc::post_stand::beside;
		subject.next_post_retry_time = now + m_combat.creature_post_retry_seconds;
		subject.path.clear();
		subject.path_index = 0;
	}

	void world_runtime::return_to_post(npc& subject, const hb::shared::game::map_data& map, double now)
	{
		namespace game = hb::shared::game;
		const game::tile_coord here{subject.entity.tile_x(), subject.entity.tile_y()};
		const game::tile_coord post{subject.spawn_x, subject.spawn_y};

		if (subject.post == npc::post_stand::approaching)
		{
			// The walk toward its held post is over, finished or blocked: here is where it stands.
			settle_beside_post(subject, now);
			return;
		}
		if (subject.post == npc::post_stand::beside && now < subject.next_post_retry_time)
		{
			return; // between tries it stands, and searches for nothing
		}
		if (!timed_tile_occupied(subject.map_id, post.x, post.y, subject.entity.id()))
		{
			// Free: its one goal, as ever. Standing beside it, a walk that fails waits for the next try.
			subject.next_post_retry_time = now + m_combat.creature_post_retry_seconds;
			subject.path = timed_find_path(subject.map_id, map, here, post);
			subject.path_index = 0;
			return;
		}
		// Held by another body (user, 2026-10-01): stand beside it.
		const bool adjacent = game::chebyshev_distance(here.x, here.y, post.x, post.y) <= beside_post_tiles;
		const std::optional<game::tile_coord> beside =
			adjacent ? std::optional<game::tile_coord>{} : free_tile_beside_post(subject, map);
		if (adjacent || (subject.post == npc::post_stand::beside && !beside.has_value()))
		{
			settle_beside_post(subject, now);
			return;
		}
		// To the free tile beside it; with none free, toward the post itself, short of its last step.
		subject.path = timed_find_path(subject.map_id, map, here, beside.value_or(post));
		subject.path_index = 0;
		if (!beside.has_value() && !subject.path.empty() && subject.path.back() == post)
		{
			subject.path.pop_back();
		}
		subject.post = npc::post_stand::approaching;
		if (subject.path.empty())
		{
			settle_beside_post(subject, now);
		}
	}

	void world_runtime::advance_entities(double step_seconds)
	{
		namespace game = hb::shared::game;

		// The server's half of entity.h's timing contract, so action_finished() is true here too.
		if (step_seconds <= 0.0)
		{
			return; // a zero or backwards delta (first tick, clock seeded) advances nothing
		}
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue; // a half-connected socket has no body in the world yet
			}
			session.entity.advance(step_seconds);
			// A revive inside the dying fall (640 ms) is refused by can_start, so stand them up the frame it ends.
			if (!session.dead &&
			    session.entity.action() == static_cast<std::uint8_t>(game::entity_action::dying) &&
			    session.entity.action_finished())
			{
				session.entity.start_rest();
			}
		}
		// creatures carry the same dying lock (creature.h); a sleeping one stands still, so its clock can wait
		for (const std::vector<std::uint32_t>* ids : {&m_activity.awake(), &m_activity.corpses()})
		{
			for (const std::uint32_t id : *ids)
			{
				if (npc* subject = find_npc(id))
				{
					subject->entity.advance(step_seconds);
				}
			}
		}
	}

	double world_runtime::action_beat_seconds(int delay_ms, int cut_ms, double floor_seconds, int tick_ms)
	{
		namespace units = hb::shared::units;
		const double beat_seconds =
			std::max(floor_seconds, static_cast<double>(delay_ms - cut_ms) / units::milliseconds_per_second);
		if (tick_ms <= 0)
		{
			return beat_seconds;
		}
		// the first whole tick strictly past the beat: 1999's `dwTime - m_dwTime > ActionTime` on a 300 ms timer
		const auto beat_ms = static_cast<std::int64_t>(std::llround(beat_seconds * units::milliseconds_per_second));
		const std::int64_t ticks = beat_ms / tick_ms + 1;
		return static_cast<double>(ticks * tick_ms) / units::milliseconds_per_second;
	}

	int world_runtime::action_tick_ms_of(const npc& subject) const
	{
		return subject.move_delay_ms > 0 ? m_creature_tuning.action_tick_ms : 0;
	}

	int world_runtime::roll_action_jitter()
	{
		const int jitter_ms = m_creature_tuning.action_jitter_ms;
		if (jitter_ms <= 0)
		{
			return 0;
		}
		return m_roll.range(0, jitter_ms - 1);
	}

	double world_runtime::step_beat_seconds(const npc& subject)
	{
		const bool chasing = subject.state == npc::ai_state::chase;
		const int cut_ms = chasing ? m_roll.range(0, m_creature_tuning.attack_variance_ms) : 0;
		const double floor_seconds = chasing ? m_creature_tuning.attack_min_seconds : 0.0;
		return action_beat_seconds(subject.move_delay_ms + subject.action_jitter_ms, cut_ms, floor_seconds,
		                           action_tick_ms_of(subject));
	}

	void world_runtime::pace_step(npc& subject)
	{
		if (subject.move_delay_ms <= 0)
		{
			return;
		}
		namespace game = hb::shared::game;
		const double beat_seconds = step_beat_seconds(subject);
		const double walk_seconds =
			subject.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::walk));
		subject.step_interval = std::min(walk_seconds, beat_seconds);
		subject.step_pause = beat_seconds - subject.step_interval;
	}

	double world_runtime::on_tile_rest_seconds(const npc& subject)
	{
		return std::max(subject.step_pause, min_step_pause_seconds);
	}

	world_runtime::scripted_target world_runtime::choose_scripted_target(npc& subject, const client_session* owner,
	                                                                     double now)
	{
		scripted_target result;
		const std::uint32_t current = subject.target_id;
		std::uint32_t picked = current;
		bool cancel = false;
		static_cast<void>(fire_hook<scripts::hook_creature_before_engage>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_before_engage{
					.context = context, .current_target_id = current, .target_id = picked, .cancel = cancel};
			}));
		if (cancel)
		{
			result.skip_search = true;
			return result;
		}
		// 0 or the same target changes nothing: a script cannot drop a chase (the drop rules own that).
		if (picked == current || picked == 0)
		{
			return result;
		}
		// A pick is kept only if it passes the prey rules the search would have asked.
		const prey_terms terms = prey_terms_of(subject, owner, now);
		std::optional<hb::shared::game::tile_coord> tile;
		if (const client_session* player = find_session(picked);
		    player != nullptr && player_is_prey(subject, *player, terms))
		{
			tile = hb::shared::game::tile_coord{player->entity.tile_x(), player->entity.tile_y()};
		}
		else if (const npc* creature = find_npc(picked);
		         creature != nullptr && creature != &subject && creature_is_prey(subject, *creature, terms))
		{
			tile = hb::shared::game::tile_coord{creature->entity.tile_x(), creature->entity.tile_y()};
		}
		if (!tile.has_value() || owner_side_of(subject, picked))
		{
			m_scripts.count_refused_answer(scripts::hook_id::creature_before_engage);
			return result;
		}
		switch_target(subject, picked);
		note_engaged(subject, current, scripts::engage_cause::picked_by_script, now);
		result.skip_search = true;
		result.switched_to = tile;
		return result;
	}

	void world_runtime::note_engaged(const npc& subject, std::uint32_t before, scripts::engage_cause cause, double now)
	{
		const std::uint32_t taken = subject.target_id;
		if (taken == 0 || taken == before)
		{
			return;
		}
		static_cast<void>(fire_hook<scripts::hook_creature_after_engage>(
			subject, now, [taken, cause](const scripts::hook_context& context)
			{ return scripts::hook_creature_after_engage{.context = context, .target_id = taken, .cause = cause}; }));
	}

	int world_runtime::scripted_stop_at(const npc& subject, int range, int stop_at_tiles, bool& cancel, double now)
	{
		int stop_at = stop_at_tiles;
		static_cast<void>(fire_hook<scripts::hook_creature_before_chase>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_before_chase{.context = context,
				                                           .target_id = subject.target_id,
				                                           .distance_tiles = range,
				                                           .stop_at_tiles = stop_at,
				                                           .cancel = cancel};
			}));
		const scripts::reach_band clamped = clamped_reach({.max_tiles = stop_at});
		if (clamped.max_tiles != stop_at)
		{
			m_scripts.count_refused_answer(scripts::hook_id::creature_before_chase);
		}
		return clamped.max_tiles;
	}

	world_runtime::creature_victim world_runtime::creature_victim_of(const npc& subject, double now)
	{
		const std::uint32_t target_id = subject.target_id;
		creature_victim victim;
		if (client_session* player = find_session(target_id))
		{
			// a player target must be settled on its tile, past its arrival grace and out of god mode; a dead one is no
			// longer struck
			victim.player = player;
			victim.tile = {player->entity.tile_x(), player->entity.tile_y()};
			victim.ready = !player->dead && player->map_id == subject.map_id && now >= player->settled_at_seconds &&
			               !shuns_creatures(*player, now);
			return victim;
		}
		if (npc* creature = find_npc(target_id); creature != nullptr && !creature->dead)
		{
			// a CREATURE target's "settled" is its own glide-end (next_step_time - step_pause)
			victim.creature = creature;
			victim.tile = {creature->entity.tile_x(), creature->entity.tile_y()};
			victim.ready = creature->map_id == subject.map_id && now >= creature->next_step_time - creature->step_pause;
		}
		return victim;
	}

	scripts::attack_list world_runtime::attacks_of(const npc& subject)
	{
		if (std::optional<scripts::attack_list> declared = m_scripts.declared_attacks(subject))
		{
			return *declared;
		}
		return {scripts::attack_option{.kind = scripts::attack_kind::swing,
		                               .reach = {.max_tiles = std::max(scripts::reach_band::adjacent_tiles,
		                                                               subject.attack_radius)}}};
	}

	bool world_runtime::attack_usable(const npc& subject, const scripts::attack_option& attack) const
	{
		return attack.kind == scripts::attack_kind::swing || m_script_bridge.can_cast(subject.entity.id(), attack.spell_id);
	}

	scripts::reach_band world_runtime::clamped_reach(scripts::reach_band reach)
	{
		constexpr int floor = scripts::reach_band::adjacent_tiles;
		constexpr int ceiling = hb::shared::game::attack_reach_tiles;
		const int max_tiles = std::clamp(reach.max_tiles, floor, ceiling);
		return {.min_tiles = std::clamp(reach.min_tiles, floor, max_tiles), .max_tiles = max_tiles};
	}

	scripts::reach_band world_runtime::attack_band(const scripts::attack_option& attack) const
	{
		if (attack.kind == scripts::attack_kind::swing)
		{
			return clamped_reach(attack.reach);
		}
		const spell_definition* spell = m_spells.definition_of(attack.spell_id);
		if (spell == nullptr)
		{
			// An unknown spell id (a script naming a missing spell): a band no gap can hold.
			return {.min_tiles = scripts::reach_band::adjacent_tiles + 1, .max_tiles = scripts::reach_band::adjacent_tiles};
		}
		const int floor = scripts::reach_band::adjacent_tiles;
		const int ceiling = spell->cast_range_tiles;
		const int max_tiles = std::clamp(attack.reach.max_tiles, floor, std::max(floor, ceiling));
		return {.min_tiles = std::clamp(attack.reach.min_tiles, floor, max_tiles), .max_tiles = max_tiles};
	}

	world_runtime::attack_pick world_runtime::pick_attack(const npc& subject, const scripts::attack_list& attacks,
	                                                      int gap, int spell_gap)
	{
		constexpr int roll_low = 0;
		constexpr int roll_high = scripts::attack_option::certain_percent - 1;
		std::array<const scripts::attack_option*, scripts::attack_list::capacity> spells{};
		std::array<const scripts::attack_option*, scripts::attack_list::capacity> swings{};
		std::size_t spell_count = 0;
		std::size_t swing_count = 0;
		for (const scripts::attack_option& attack : attacks.options())
		{
			const int attack_gap = attack.kind == scripts::attack_kind::spell ? spell_gap : gap;
			if (!attack_band(attack).holds(attack_gap) || !attack_usable(subject, attack))
			{
				continue;
			}
			if (attack.kind == scripts::attack_kind::spell)
			{
				spells[spell_count++] = &attack;
			}
			else
			{
				swings[swing_count++] = &attack;
			}
		}
		int roll = m_attack_roll.range(roll_low, roll_high);
#ifdef DEF_CLAUDE_TESTING
		roll = m_forced_attack_roll.value_or(roll);
#endif
		int share_end = 0;
		for (std::size_t index = 0; index < spell_count; ++index)
		{
			share_end += spells[index]->chance_percent;
			if (roll < share_end)
			{
				return {.attack = spells[index]};
			}
		}
		if (swing_count == 0)
		{
			return {.cast_missed = spell_count > 0};
		}
		return {.attack = swings[static_cast<std::size_t>(m_attack_roll.range(0, static_cast<int>(swing_count) - 1))]};
	}

	hb::shared::game::tile_coord world_runtime::tile_past(hb::shared::game::tile_coord caster,
	                                                      hb::shared::game::tile_coord target, int tiles_past)
	{
		const int dx = target.x - caster.x;
		const int dy = target.y - caster.y;
		const int major = std::max(std::abs(dx), std::abs(dy));
		if (major == 0 || tiles_past <= 0)
		{
			return target;
		}
		const double scale = static_cast<double>(tiles_past) / static_cast<double>(major);
		return {target.x + static_cast<int>(std::lround(dx * scale)), target.y + static_cast<int>(std::lround(dy * scale))};
	}

	hb::shared::game::tile_coord world_runtime::spell_aim_tile(const npc& subject, const spell_definition& spell,
	                                                           const scripts::attack_option& attack,
	                                                           hb::shared::game::tile_coord victim_tile)
	{
		int tiles_past = 0;
		if (attack.aim == scripts::aim_past_mode::exactly)
		{
			tiles_past = attack.aim_past_tiles;
		}
		else if (attack.aim == scripts::aim_past_mode::up_to)
		{
			tiles_past = m_attack_roll.range(0, attack.aim_past_tiles);
		}
		const hb::shared::game::tile_coord caster{subject.entity.tile_x(), subject.entity.tile_y()};
		const hb::shared::game::tile_coord aim = tile_past(caster, victim_tile, tiles_past);
		const auto map = m_map_data_by_id.find(subject.map_id);
		const bool on_map = map == m_map_data_by_id.end() || map->second->in_bounds(aim.x, aim.y);
		const bool in_range =
			hb::shared::game::within_attack_reach(aim.x - caster.x, aim.y - caster.y, spell.cast_range_tiles);
		// The fallback is the victim's own tile; try_creature_cast checks it against the circle before any cast.
		return on_map && in_range ? aim : victim_tile;
	}

	int world_runtime::reach_of(const npc& subject, bool swings_only)
	{
		int farthest = 0;
		const scripts::attack_list attacks = attacks_of(subject); // held: its options() view dies with a temporary
		for (const scripts::attack_option& attack : attacks.options())
		{
			const bool counted = !swings_only || attack.kind == scripts::attack_kind::swing;
			if (counted && attack_usable(subject, attack))
			{
				farthest = std::max(farthest, attack_band(attack).max_tiles);
			}
		}
		return std::max(farthest, scripts::reach_band::adjacent_tiles);
	}

	void world_runtime::run_attack_gate(npc& subject, double now)
	{
		// the attacker must be fully on its tile (not mid-glide) before it may act
		const bool settled = now >= subject.next_step_time - subject.step_pause;
		const creature_victim victim = creature_victim_of(subject, now);
		if (!settled || !victim.ready)
		{
			return;
		}
		const int gap = hb::shared::game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(),
		                                                     victim.tile.x, victim.tile.y);
		// A spell is held to the attack circle, a swing to the melee square (HB-0415).
		const int spell_gap = hb::shared::game::reach_gap_tiles(victim.tile.x - subject.entity.tile_x(),
		                                                        victim.tile.y - subject.entity.tile_y());
		const scripts::attack_list attacks = attacks_of(subject);
		const attack_pick picked = pick_attack(subject, attacks, gap, spell_gap);
		subject.closing_in = picked.cast_missed;
		if (picked.attack == nullptr)
		{
			if (picked.cast_missed)
			{
				charge_attack_cadence(subject, now); // the beat is spent; the chase now closes to its swings
			}
			return;
		}
		scripts::attack_option attack = *picked.attack;
		bool cancel = false;
		static_cast<void>(fire_hook<scripts::hook_creature_before_attack>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_before_attack{.context = context,
				                                            .target_id = subject.target_id,
				                                            .distance_tiles = gap,
				                                            .attack = attack,
				                                            .cancel = cancel};
			}));
		if (!cancel)
		{
			use_attack(subject, victim, gap, attack, attacks, now);
		}
	}

	void world_runtime::use_attack(npc& subject, const creature_victim& victim, int gap,
	                               const scripts::attack_option& attack, const scripts::attack_list& attacks, double now)
	{
		const scripts::attack_option* swing = &attack;
		if (attack.kind == scripts::attack_kind::spell)
		{
			const std::optional<scripts::cast_refusal> refused =
				cast_chosen_spell(subject, attack, victim, now);
			settle_cast_cooldown(subject, attack.spell_id, refused, attack.cooldown_ms, now);
			if (!refused.has_value())
			{
				return;
			}
			refuse_creature_cast(subject, attack.spell_id, *refused, scripts::hook_id::creature_before_attack, now);
			if (attack.cast_with_swing)
			{
				return; // the swing was the cast's motion: refused, it is no action this beat
			}
			// A plain cast refused: its first swing whose reach holds the gap goes instead.
			const std::span<const scripts::attack_option> options = attacks.options();
			const auto fallback = std::find_if(options.begin(), options.end(),
			                                   [&](const scripts::attack_option& option)
			                                   {
				                                   return option.kind == scripts::attack_kind::swing &&
				                                          attack_band(option).holds(gap);
			                                   });
			if (fallback == options.end())
			{
				return;
			}
			swing = &*fallback;
		}
		const scripts::reach_band reach = attack_band(*swing);
		const bool clamped = reach.max_tiles != swing->reach.max_tiles || reach.min_tiles != swing->reach.min_tiles;
		if (clamped || !reach.holds(gap))
		{
			m_scripts.count_refused_answer(scripts::hook_id::creature_before_attack);
		}
		if (reach.holds(gap))
		{
			creature_strike(subject, victim, now, reach.max_tiles,
			                swing->critical ? attack_type_critical : attack_type_basic, swing->critical_bonus);
		}
	}

	std::optional<scripts::cast_refusal> world_runtime::cast_chosen_spell(npc& subject,
	                                                                      const scripts::attack_option& attack,
	                                                                      const creature_victim& victim, double now)
	{
		const spell_definition* spell = m_spells.definition_of(attack.spell_id);
		if (spell == nullptr)
		{
			return scripts::cast_refusal::unknown_spell;
		}
		// One action per beat: the cast takes the swing's cadence and turns it to face its mark.
		const hb::shared::game::entity& mark = victim.player != nullptr
		                                           ? static_cast<const hb::shared::game::entity&>(victim.player->entity)
		                                           : victim.creature->entity;
		const hb::shared::game::tile_coord aim = spell_aim_tile(subject, *spell, attack, victim.tile);
		return try_creature_cast(subject, *spell, aim.x, aim.y, cast_target_rule::faction, now,
		                         creature_cast_swing{.mark = &mark, .shown = attack.cast_with_swing});
	}

	void world_runtime::refuse_creature_cast(npc& subject, std::int32_t spell_id, scripts::cast_refusal reason,
	                                         scripts::hook_id chosen_by, double now)
	{
		m_scripts.count_refused_answer(chosen_by);
		static_cast<void>(fire_hook<scripts::hook_creature_cast_refused>(
			subject, now, [spell_id, reason](const scripts::hook_context& context)
			{ return scripts::hook_creature_cast_refused{.context = context, .spell_id = spell_id, .reason = reason}; }));
	}

	bool world_runtime::cast_cooling_down(const npc& caster, std::int32_t spell_id, double now)
	{
		const auto running = std::find_if(caster.cast_cooldowns.begin(), caster.cast_cooldowns.end(),
		                                  [spell_id](const npc::cast_cooldown& cooldown)
		                                  { return cooldown.spell_id == spell_id; });
		return running != caster.cast_cooldowns.end() && now < running->ready_at_seconds;
	}

	void world_runtime::start_cast_cooldown(npc& caster, std::int32_t spell_id, int cooldown_ms, double now)
	{
		std::erase_if(caster.cast_cooldowns,
		              [spell_id](const npc::cast_cooldown& cooldown) { return cooldown.spell_id == spell_id; });
		if (cooldown_ms <= 0)
		{
			return;
		}
		caster.cast_cooldowns.push_back(npc::cast_cooldown{
			.spell_id = spell_id,
			.ready_at_seconds = now + static_cast<double>(cooldown_ms) / hb::shared::units::milliseconds_per_second});
	}

	void world_runtime::settle_cast_cooldown(npc& caster, std::int32_t spell_id,
	                                         std::optional<scripts::cast_refusal> refused, int cooldown_ms, double now)
	{
		const bool went_out = !refused.has_value();
		const bool out_of_range = refused == scripts::cast_refusal::out_of_range;
		const bool none_running = !cast_cooling_down(caster, spell_id, now);
		if (went_out || (out_of_range && none_running))
		{
			start_cast_cooldown(caster, spell_id, cooldown_ms, now);
		}
	}

	void world_runtime::tick_npcs(double now)
	{
		namespace game = hb::shared::game;
		// Only the awake simulate (creature_activity): a snapshot, since a kill or a wake mid-sweep edits the list.
		m_tick_ids.assign(m_activity.awake().begin(), m_activity.awake().end());
		m_sleep_ids.clear();
		for (const std::uint32_t tick_id : m_tick_ids)
		{
			npc* listed = find_npc(tick_id);
			// a corpse neither thinks, moves nor strikes; reap_dead_creatures retires it
			if (listed == nullptr || listed->dead)
			{
				continue;
			}
			npc& subject = *listed;
			const auto map_found = m_map_data_by_id.find(subject.map_id);
			if (map_found == m_map_data_by_id.end() || map_found->second == nullptr)
			{
				continue;
			}
			const game::map_data* map = map_found->second;

			if (now >= subject.next_decision_time)
			{
				// The grace clock, at the decision cadence: half a second is nothing against the grace.
				if (timed_player_near(subject, m_npc_activation_radius_tiles))
				{
					subject.last_player_near_seconds = now;
				}
				decide_npc(subject, *map, now);
				subject.next_decision_time = now + npc_decision_interval_seconds;
			}

			// Staggered: no strike or step while the flinch plays; the cadence resumes after it without a burst.
			const bool flinching = now < subject.flinch_until;
			if (flinching)
			{
				subject.next_step_time = std::max(subject.next_step_time, subject.flinch_until);
			}

			// Statuses: blocks_move / blocks_attack gate, and `pace` stretches every cadence (the 1999 freeze's
			// +50% action time, on the schedule rather than the animation).
			const status_gates npc_gates = gates_of(subject.statuses);
			const double pace = npc_gates.speed_scale;

			// Its attack on its own cadence, separate from stepping: one gate for either kind of target.
			if (!flinching && !npc_gates.blocks_attack && subject.state == npc::ai_state::chase &&
			    subject.target_id != 0 && now >= subject.next_attack_time)
			{
				run_attack_gate(subject, now);
			}

			// The glide has ended and it rests on the tile: tell observers once so the remote leaves its walk. Not
			// when its next step is due within a tick (HB-0394): that step's move keeps the walk going instead.
			const double step_due = std::max(subject.next_step_time, subject.swing_beat_until);
			const bool steps_on_at_once =
				subject.path_index < subject.path.size() && step_due - now <= tick_interval_seconds;
			if (subject.moving_streamed && now >= subject.next_step_time - subject.step_pause && !steps_on_at_once)
			{
				broadcast_npc_stopped(subject);
				subject.moving_streamed = false;
			}

			// An action fires only at the creature's own cadence: a step glides and rests, a stay rests. A swing's
			// beat is an action too, so no step begins inside it.
			if (now >= step_due)
			{
				if (npc_gates.blocks_move)
				{
					// rooted: no step or re-plan, and the schedule is pushed a beat out so it does not spin
					subject.next_step_time = now + on_tile_rest_seconds(subject) * pace;
				}
				else if (subject.path_index < subject.path.size())
				{
					const game::tile_coord next = subject.path[subject.path_index];
					if (!map->is_passable(next.x, next.y) ||
					    timed_tile_occupied(subject.map_id, next.x, next.y, subject.entity.id()))
					{
						// Blocked: drop the plan, re-decide, and rest a beat so a blocked creature does not spin.
						subject.path.clear();
						subject.path_index = 0;
						subject.chase_planned = false;
						subject.next_decision_time = now;
						subject.next_step_time = now + on_tile_rest_seconds(subject) * pace;
					}
					else
					{
						const game::direction dir = game::direction_from_delta(
							next.x - subject.entity.tile_x(), next.y - subject.entity.tile_y());
						// The tile vacated and when the glide began: the straddle's other half (spells.md 4.4b).
						subject.step_from_x = subject.entity.tile_x();
						subject.step_from_y = subject.entity.tile_y();
						subject.step_started_seconds = now;
						pace_step(subject);
						subject.entity.start_move(dir, false);
						sync_tile(subject);
						cancel_pending_swing(subject.entity.id()); // a step cancels its swing (HB-0637)
						++subject.path_index;
						// Next step after the glide and the rest; only the rest is slowed (the client owns the glide).
						subject.next_step_time = now + subject.step_interval + subject.step_pause * pace;
						if (subject.state == npc::ai_state::chase)
						{
							// A step of its chase is progress, counted where the glide ends (HB-0278).
							subject.chase_progress_time = now + subject.step_interval;
							// One action per beat (HB-0394): the step's beat holds the next swing back.
							if (subject.move_delay_ms > 0)
							{
								subject.next_attack_time = std::max(subject.next_attack_time, subject.next_step_time);
							}
						}
						broadcast_npc_move(subject);
						subject.moving_streamed = true;
					}
				}
				else if (subject.state == npc::ai_state::wander && subject.wander_radius <= 0 && !subject.random_spawn &&
				         (subject.entity.tile_x() != subject.spawn_x || subject.entity.tile_y() != subject.spawn_y))
				{
					// A posted creature off its post has one goal, the post, and sets off at once: guards alone
					// keep the walk back (user, 2026-10-01). Held by another body, it stands beside it (HB-0274).
					return_to_post(subject, *map, now);
					subject.next_step_time = subject.path_index < subject.path.size()
					                             ? now
					                             : now + on_tile_rest_seconds(subject) * pace;
				}
				else if (subject.state == npc::ai_state::wander && subject.wander_radius > 0)
				{
					// Path finished: roll to stay one more delay or wander on; either way one delay out.
					if (m_roll.chance(m_creature_tuning.wander_stay_chance))
					{
						subject.next_step_time = now + on_tile_rest_seconds(subject) * pace;
					}
					else
					{
						plan_wander_path(subject, *map);
						// a found path steps next tick; an empty one (nowhere reachable) rests then re-rolls
						subject.next_step_time = subject.path_index < subject.path.size()
						                             ? now
						                             : now + on_tile_rest_seconds(subject) * pace;
					}
				}
				else
				{
					// Adjacent, blocked, at heel, or standing on its post: rest a beat; decide_npc re-plans.
					subject.next_step_time = now + on_tile_rest_seconds(subject) * pace;
				}
			}

			step_creature_regen(subject, now);

			// It finished what it was doing and nobody has been near for the grace: a candidate for sleep.
			if (creature_activity::may_sleep(subject, now, m_creature_tuning.sleep_grace_seconds))
			{
				m_sleep_ids.push_back(tick_id);
			}
		}
		sleep_settled_creatures(now);
	}
} // namespace hb::server
