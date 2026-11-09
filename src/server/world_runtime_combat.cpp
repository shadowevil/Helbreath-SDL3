#include "world_runtime.h"

#include "shared/game/entity_action.h"
#include "shared/game/item.h"
#include "shared/game/ranged_attack.h"
#include "shared/game/relationship.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

// The world runtime's combat: the physical profiles (HB-0770), aggression and PK rules, health deltas, attacks,
// creature kills.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;
	namespace unix_time = hb::shared::util;

	namespace
	{
		namespace game = hb::shared::game;

		// A defense effect's reach (PM default D2): on a location piece only where it is struck, on a shield in full at
		// the shield and its share elsewhere, on a full_body suit at the four armor locations, on anything else (a
		// ring, a cape) everywhere.
		void add_scoped(location_values& values, std::optional<game::hit_location> location, bool full_body,
		                int value, int shield_share_pct)
		{
			const auto at = [&values](game::hit_location where) -> int& { return values[static_cast<std::size_t>(where)]; };
			if (!location.has_value())
			{
				for (int& each : values)
				{
					each += value;
				}
				return;
			}
			if (*location == game::hit_location::shield)
			{
				for (const game::hit_location armor : game::armor_hit_locations)
				{
					at(armor) += value * shield_share_pct / game::percent_whole;
				}
				at(game::hit_location::shield) += value;
				return;
			}
			if (full_body)
			{
				for (const game::hit_location armor : game::armor_hit_locations)
				{
					at(armor) += value;
				}
				return;
			}
			at(*location) += value;
		}

		// What the worn effects add, summed before the profile takes them.
		struct worn_combat_effects
		{
			int hit_ratio = 0;
			int dodge = 0;
			int absorb_pct = 0;
			int critical_damage_pct = 0;
			int block_flat = 0;    // on the shield only
			int block_percent = 0; // on the shield only
		};
	}

	world_runtime::session_combat_profile world_runtime::build_combat_profile(const client_session& session) const
	{
		const physical_rules& rules = m_combat.physical;
		session_combat_profile profile;
		defender_profile& defender = profile.defender;
		defender.has_locations = true;
		worn_combat_effects worn;
		const item_definition* shield = nullptr;
		const std::uint64_t swung_row_id = swung_weapon_row_id(session);
		for (const hb::shared::net::inventory_item& item : session.inventory)
		{
			// A bag copy or a broken piece gives nothing (user, 2026-09-08: a broken piece protects nobody).
			if (item.location != location_equipped || (item.max_durability > 0 && item.current_durability == 0))
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def == nullptr)
			{
				continue;
			}
			const std::optional<game::hit_location> location = hit_location_of_item(*def);
			const bool full_body = def->equip_position == static_cast<int>(game::equip_position::full_body);
			const bool on_shield = location == game::hit_location::shield;
			const bool is_weapon = def->item_type == static_cast<int>(game::item_type::weapon);
			if (on_shield)
			{
				shield = def;
				defender.shield_worn = true;
				defender.shield_defense += def->defense;
				defender.piece_defense[static_cast<std::size_t>(game::hit_location::shield)] += def->defense;
			}
			else if (location.has_value())
			{
				// A suit's defense spreads like its effects; item_service zeroed defense on anything with no location.
				location_values spread{};
				add_scoped(spread, location, full_body, def->defense, rules.shield_off_location_pct);
				for (std::size_t index = 0; index < spread.size(); ++index)
				{
					defender.piece_defense[index] += spread[index];
				}
			}
			// One worn effect, from the type's slots or the copy's affix row (HB-0840 F.9): the same rules for both.
			const auto apply_worn = [&](int kind, int trigger, int value, bool from_affix)
			{
				if (trigger != static_cast<int>(game::effect_trigger::on_equip))
				{
					return;
				}
				switch (static_cast<game::item_effect>(kind))
				{
				case game::item_effect::hit_ratio_bonus:
					worn.hit_ratio += value;
					break;
				case game::item_effect::dodge_bonus:
					// G.3: 1999 counted an affix's evasion on a shield; a type's dodge slot still never does
					worn.dodge += on_shield && !from_affix ? 0 : value;
					break;
				case game::item_effect::defense_bonus:
					add_scoped(defender.flat_bonus, location, full_body, value, rules.shield_off_location_pct);
					break;
				case game::item_effect::defense_percent_bonus:
					add_scoped(defender.defense_percent, location, full_body, value, rules.shield_off_location_pct);
					break;
				case game::item_effect::physical_absorb:
					worn.absorb_pct += value;
					break;
				case game::item_effect::physical_absorb_location:
					// G.7: only where the piece itself is struck; a suit at its four, a shield or cape nowhere
					if (location.has_value() && !on_shield)
					{
						location_values spread{};
						add_scoped(spread, location, full_body, value, rules.shield_off_location_pct);
						for (std::size_t index = 0; index < spread.size(); ++index)
						{
							defender.absorb_location[index] += spread[index];
						}
					}
					break;
				case game::item_effect::critical_damage_bonus:
					worn.critical_damage_pct += value;
					break;
				case game::item_effect::block_chance_bonus:
					worn.block_flat += on_shield ? value : 0;
					break;
				case game::item_effect::block_chance_percent_bonus:
					worn.block_percent += on_shield ? value : 0;
					break;
				case game::item_effect::weapon_damage_bonus:
					profile.weapon_damage_bonus += value;
					break;
				case game::item_effect::weapon_damage_dice_sides:
					profile.weapon_dice_sides += value;
					break;
				case game::item_effect::attack_speed_percent:
					profile.haste_pct += value;
					break;
				case game::item_effect::critical_strike_capacity:
					profile.critical_capacity += value;
					break;
				// HB-0856: a weapon's own day / night / category bonus and reach; the boot refuses them anywhere else
				case game::item_effect::damage_bonus_by_day:
					profile.day_damage_bonus = std::max(profile.day_damage_bonus, is_weapon ? value : 0);
					break;
				case game::item_effect::damage_bonus_at_night:
					profile.night_damage_bonus = std::max(profile.night_damage_bonus, is_weapon ? value : 0);
					break;
				case game::item_effect::melee_reach_tiles:
					profile.melee_reach_tiles = std::max(profile.melee_reach_tiles, item.id == swung_row_id ? value : 0);
					break;
				// HB-0846: Mana Converting and the three recovery affixes, summed over every worn piece
				case game::item_effect::damage_to_mana:
					profile.damage_to_mana_pct += value;
					break;
				case game::item_effect::health_recovery_percent:
					profile.recovery_pct[recovery_hp_index] += value;
					break;
				case game::item_effect::mana_recovery_percent:
					profile.recovery_pct[recovery_mp_index] += value;
					break;
				case game::item_effect::stamina_recovery_percent:
					profile.recovery_pct[recovery_sp_index] += value;
					break;
				default:
					// HB-0488 element absorb and HB-0776 stat bonuses, summed over every worn piece
					if (const game::damage_type element = game::element_of_absorb_kind(static_cast<game::item_effect>(kind));
					    element != game::damage_type::none)
					{
						profile.element_absorb_pct[*game::element_slot_of(element)] += value;
					}
					else
					{
						static_cast<void>(
							game::add_stat_bonus(profile.gear_stats, static_cast<game::item_effect>(kind), value));
					}
					break;
				}
			};
			// F.9: the type's slots and the copy's affix row through the one reader; the row's block names the affix
			// only while it is loaded and admits the item's class
			const std::vector<const effect_definition*> effects = m_items.copy_effects(*def, item.affix.affix_id);
			// copy_effects ends with the affix's own rows (item_service::affix_effects)
			const std::size_t first_affix_effect = effects.size() - m_items.affix_effects(item.affix.affix_id).size();
			for (std::size_t at = 0; at < effects.size(); ++at)
			{
				const effect_definition* effect = effects[at];
				apply_worn(effect->kind, effect->trigger, effect->value_min, at >= first_affix_effect);
				// HB-0840: an on_attack poison of the swung weapon's own piece only, never another worn piece's
				if (effect->kind == static_cast<int>(game::item_effect::poison_on_hit) &&
				    effect->trigger == static_cast<int>(game::effect_trigger::on_attack) && item.id == swung_row_id)
				{
					profile.poison = worn_poison_of(*effect);
				}
				// HB-0862 E.9: a weapon's percent against one category (the larger of two)
				if (effect->kind == static_cast<int>(game::item_effect::damage_percent_vs_category) &&
				    effect->trigger == static_cast<int>(game::effect_trigger::on_equip) && is_weapon &&
				    effect->creature_category_id != 0 && effect->value_min > profile.category_damage_pct)
				{
					profile.category_damage_id = effect->creature_category_id;
					profile.category_damage_pct = effect->value_min;
				}
			}
		}
		defender.dodge = std::max(1, rules.dodge.evaluate_unclamped(session.stats) + worn.dodge);
		defender.absorb_pct =
			std::clamp(worn.absorb_pct + status_physical_absorb_pct(session.statuses), 0, rules.absorb_cap_pct);
		defender.block_chance_pct =
			shield != nullptr ? shield_block_chance(rules, shield->block_chance, mastery_value(session, shield->mastery_id),
			                                        worn.block_percent, worn.block_flat)
			                  : 0;
		const int dex_above = std::max(0, session.stats.dexterity - rules.dex_bonus_above);
		profile.hit_ratio_base = rules.base_hit_ratio +
		                         static_cast<int>(std::floor(dex_above * rules.dex_bonus_per_point)) + worn.hit_ratio;
		profile.critical_flat = critical_flat_of(rules, session.stats.level);
		profile.critical_damage_pct = worn.critical_damage_pct;
		return profile;
	}

	world_runtime::worn_poison world_runtime::worn_poison_of(const effect_definition& effect)
	{
		return {.status_effect_id = effect.status_effect_id,
		        .chance = effect.proc_chance,
		        .seconds = effect.lifetime_seconds,
		        .tick_min = effect.value_min,
		        .tick_max = std::max(effect.value_min, effect.value_max)};
	}

	const world_runtime::session_combat_profile& world_runtime::combat_profile_of(client_session& session)
	{
		if (session.combat_profile_stale)
		{
			session.combat_profile = build_combat_profile(session);
			session.combat_profile_stale = false;
		}
		return session.combat_profile;
	}

	double world_runtime::worn_element_scale(client_session& session, const hb::shared::game::aspect_set& carried)
	{
		namespace game = hb::shared::game;
		const session_combat_profile& profile = combat_profile_of(session);
		double scale = 1.0;
		for (std::size_t slot = 0; slot < game::all_elements.size(); ++slot)
		{
			if (carried.contains(game::all_elements[slot]) && profile.element_absorb_pct[slot] > 0)
			{
				scale = fold_protection_scale(scale,
				                              std::min(profile.element_absorb_pct[slot], m_combat.physical.absorb_cap_pct));
			}
		}
		return scale;
	}

	void world_runtime::invalidate_combat_profile(client_session& session)
	{
		session.combat_profile_stale = true;
		session.combat_stats_unsent = true;
		session.requirements_stale = true; // HB-0775: the worn items are re-checked against the full stats
	}

	void world_runtime::mark_combat_profile_stale(std::uint32_t object_id)
	{
		if (client_session* session = find_session(object_id))
		{
			invalidate_combat_profile(*session);
		}
	}

	attacker_profile world_runtime::player_attacker_profile(client_session& session, std::uint8_t attack_type,
	                                                        int mastery_id, bool bow)
	{
		const physical_rules& rules = m_combat.physical;
		const session_combat_profile& profile = combat_profile_of(session);
		int hit_ratio = profile.hit_ratio_base + mastery_value(session, mastery_id);
		if (attack_type == attack_type_dash)
		{
			hit_ratio += rules.dash_hit_ratio_bonus;
		}
		else if (attack_type == attack_type_critical)
		{
			hit_ratio += bow ? rules.bow_critical_hit_ratio_bonus : rules.critical_hit_ratio_bonus;
		}
		return attacker_profile{.hit_ratio = hit_ratio,
		                        .critical_flat = profile.critical_flat,
		                        .critical_damage_pct = profile.critical_damage_pct};
	}

	attacker_profile world_runtime::creature_attacker_profile(const npc& subject, std::uint8_t attack_type,
	                                                          bool adds_critical_bonus) const
	{
		const physical_rules& rules = m_combat.physical;
		int hit_ratio = subject.hit_ratio;
		if (attack_type == attack_type_dash)
		{
			hit_ratio += rules.dash_hit_ratio_bonus;
		}
		else if (attack_type == attack_type_critical && adds_critical_bonus)
		{
			hit_ratio += rules.critical_hit_ratio_bonus;
		}
		return attacker_profile{.hit_ratio = hit_ratio};
	}

	defender_profile world_runtime::creature_defender_profile(const npc& subject) const
	{
		defender_profile defender;
		defender.dodge = std::max(1, subject.dodge);
		defender.creature_defense = std::max(0, subject.flat_defense);
		defender.absorb_pct =
			std::clamp(status_physical_absorb_pct(subject.statuses), 0, m_combat.physical.absorb_cap_pct);
		return defender;
	}

	void world_runtime::consider_retaliation(npc& victim, const health_source& source, double now)
	{
		// Retaliation (combat_design sect. 10): an untargeted creature that can wander or is aggressive turns on its
		// attacker; a summon never on its summoner's side (their splash lands beside them). Judged by the id, since a
		// splash, a field or a status tick carries no session (HB-0455). A blow that reaches a leash-pulled creature
		// came from inside its spawn leash, and ends the pull (take_target).
		const bool struck_by_own_summoner = owner_side_of(victim, source.id);
		// HB-0724: never on a player in god mode, found by the id as well since a field or a tick carries no session.
		const client_session* striking_player = source.player != nullptr ? source.player : find_session(source.id);
		const bool struck_by_god = striking_player != nullptr && in_god_mode(*striking_player);
		if (source.id == 0 || struck_by_own_summoner || struck_by_god)
		{
			return;
		}
		bool retaliate = victim.target_id == 0 && victim.state != npc::ai_state::chase &&
		                 (victim.wander_radius > 0 || victim.is_aggressive);
		static_cast<void>(fire_hook<scripts::hook_creature_before_retaliate>(
			victim, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_before_retaliate{
					.context = context, .attacker_id = source.id, .retaliate = retaliate};
			}));
		if (retaliate)
		{
			// A chaser a script turns keeps its leash anchor; an idle one takes the attacker as today.
			switch_target(victim, source.id);
			victim.next_decision_time = now; // re-plan toward the attacker immediately
		}
	}

	bool world_runtime::player_shields_blow(const client_session& target, double now)
	{
		return shuns_creatures(target, now) || target.invulnerable;
	}

	bool world_runtime::player_shields_blow(const client_session& target, const client_session* attacker, double now)
	{
		const bool untouchable = attacker != nullptr && attacker != &target &&
		                         special_ability_active(target, hb::shared::game::item_effect::ability_untouchable, now);
		return player_shields_blow(target, now) || untouchable;
	}

	void world_runtime::note_blow_unharmed(client_session* target_player, npc* target_npc,
	                                       const health_source& source, blow_result result, double now)
	{
		if (target_player != nullptr)
		{
			// A swing that missed or was blocked was still an attack: the striker is the aggressor of record, so a
			// defender who kills them back is not branded (review of HB-0770; replaces PM default D7).
			note_harm_aggression(*target_player, summoner_standing_in(source), true,
			                     m_combat.criminal.mutual_combat_window_seconds, now);
			if (result == blow_result::blocked)
			{
				apply_shield_wear(*target_player);
				note_blow_blocked(*target_player);
			}
			m_statistics.add(target_player->character_id,
			             result == blow_result::blocked ? statistic::blows_blocked : statistic::blows_dodged);
		}
		if (target_npc != nullptr)
		{
			// A blow that missed still provokes (PM, 2026-10-29): every blow once landed, so a creature always
			// answered one; it wakes, then may turn on the striker by the funnel's own rule.
			wake_creature(*target_npc, now, scripts::wake_cause::struck);
			consider_retaliation(*target_npc, source, now);
		}
	}

	int world_runtime::creature_block_chance(const npc& subject, std::uint32_t attacker_id, damage_delivery delivery,
	                                         double now)
	{
		int block_chance_pct = 0;
		static_cast<void>(fire_hook<scripts::hook_creature_before_block>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_before_block{.context = context,
				                                           .attacker_id = attacker_id,
				                                           .delivery = delivery_kind_of(delivery),
				                                           .block_chance_pct = block_chance_pct};
			}));
		return std::clamp(block_chance_pct, 0, m_combat.physical.block_hard_cap_pct);
	}

	bool world_runtime::blow_from_behind(const hb::shared::game::entity& attacker,
	                                     const hb::shared::game::entity& target)
	{
		return attacker.facing() == target.facing();
	}

	physical_outcome world_runtime::resolve_blow(const attacker_profile& attacker, const defender_profile& defender,
	                                             const physical_blow& blow, const creature_block_ask& ask)
	{
		// The creature's hook, asked at the block roll; a local class shares this member's access.
		class hook_block final : public late_block_source
		{
		public:
			hook_block(world_runtime& world, const creature_block_ask& request) : m_world(world), m_ask(request) {}
			[[nodiscard]] int block_chance_pct() override
			{
				return m_world.creature_block_chance(*m_ask.creature, m_ask.attacker_id, m_ask.delivery, m_ask.now);
			}

		private:
			world_runtime& m_world;
			const creature_block_ask& m_ask;
		};
		rng_blow_rolls rolls(m_roll);
		hook_block asked(*this, ask);
		return resolve_physical_blow(m_combat.physical, attacker, defender, blow, rolls,
		                             ask.creature != nullptr ? &asked : nullptr);
	}

	hb::shared::net::combat_stats world_runtime::combat_stats_of(client_session& session)
	{
		namespace net = hb::shared::net;
		const physical_rules& rules = m_combat.physical;
		const session_combat_profile& profile = combat_profile_of(session);
		const item_definition* bow = equipped_ranged_weapon(session);
		const int mastery_id = bow != nullptr ? bow->mastery_id : melee_mastery_of(session);
		const auto wire16 = [](int value)
		{ return static_cast<std::uint16_t>(std::clamp<int>(value, 0, std::numeric_limits<std::uint16_t>::max())); };
		const auto wire8 = [](int value)
		{ return static_cast<std::uint8_t>(std::clamp<int>(value, 0, std::numeric_limits<std::uint8_t>::max())); };
		net::combat_stats stats;
		stats.hit_ratio = wire16(profile.hit_ratio_base + mastery_value(session, mastery_id));
		stats.dodge = wire16(profile.defender.dodge);
		for (std::size_t index = 0; index < stats.defense.size(); ++index)
		{
			stats.defense[index] =
				wire16(flat_cut_at(rules, profile.defender, static_cast<hb::shared::game::hit_location>(index)));
		}
		stats.physical_absorb_pct = wire8(profile.defender.absorb_pct);
		stats.block_chance_pct = wire8(profile.defender.block_chance_pct);
		stats.critical_flat = wire16(profile.critical_flat);
		stats.critical_damage_pct = wire16(profile.critical_damage_pct);
		stats.defense_average = wire16(defense_average_of(rules, profile.defender));
		stats.defense_roll_min_pct = wire8(rules.defense_roll_min_pct);
		stats.defense_flat_cap_pct = wire8(rules.defense_flat_cap_pct);
		return stats;
	}

	void world_runtime::send_combat_stats(client_session& session, bool force)
	{
		const hb::shared::net::combat_stats stats = combat_stats_of(session);
		session.combat_stats_unsent = false;
		if (!force && session.combat_stats_sent.has_value() && *session.combat_stats_sent == stats)
		{
			return; // nothing the owner sees moved
		}
		session.conn.queue_message(stats.serialize());
		session.combat_stats_sent = stats;
	}

	void world_runtime::flush_combat_stats()
	{
		for (client_session& session : m_clients)
		{
			if (session.entered && session.combat_stats_unsent)
			{
				send_combat_stats(session, false);
			}
		}
	}

	void world_runtime::apply_shield_wear(client_session& session)
	{
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.location != location_equipped)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (def != nullptr && is_shield(*def))
			{
				wear_item(session, item, m_combat.armor_wear_per_hit);
				return; // one shield at most
			}
		}
	}

	bool world_runtime::is_retaliating_against(client_session& subject, std::uint32_t aggressor_id, double now)
	{
		// Answers and prunes expired marks in one walk. Object ids are never reused in a run, so a departed
		// player's mark matches nobody and ages out.
		bool retaliating = false;
		auto keep = subject.aggressors.begin();
		for (auto mark = subject.aggressors.begin(); mark != subject.aggressors.end(); ++mark)
		{
			if (mark->expires_at_seconds <= now)
			{
				continue; // the window closed: forget it
			}
			if (mark->aggressor_id == aggressor_id)
			{
				retaliating = true;
			}
			*keep = *mark;
			++keep;
		}
		subject.aggressors.erase(keep, subject.aggressors.end());
		return retaliating;
	}

	void world_runtime::note_pvp_aggression(client_session& victim, client_session& aggressor, double window_seconds,
	                                        double now)
	{
		if (window_seconds <= 0.0)
		{
			return; // the window is configured off: nobody is ever exempt, so there is nothing worth recording
		}
		const double expiry = now + window_seconds;

		// Retaliation refreshes the striker's own exemption instead of marking them, or both sides of every
		// exchange would end up exempt.
		if (is_retaliating_against(aggressor, victim.entity.id(), now))
		{
			for (aggression_mark& mark : aggressor.aggressors)
			{
				if (mark.aggressor_id == victim.entity.id())
				{
					mark.expires_at_seconds = expiry;
					break;
				}
			}
			return;
		}

		// Unprovoked: the striker is (still) the aggressor of record and each blow extends the window. Recorded
		// for any PvP damage, not only same-faction, so lifting a PvP gate keeps the exemption correct.
		std::erase_if(victim.aggressors,
		              [now](const aggression_mark& mark) { return mark.expires_at_seconds <= now; });
		for (aggression_mark& mark : victim.aggressors)
		{
			if (mark.aggressor_id == aggressor.entity.id())
			{
				mark.expires_at_seconds = expiry;
				return;
			}
		}
		victim.aggressors.push_back(aggression_mark{aggressor.entity.id(), expiry});
		log::debug("pvp aggression: player {} struck player {} unprovoked - {} may answer for {:.0f}s with no brand",
		           aggressor.entity.id(), victim.entity.id(), victim.entity.id(), window_seconds);
	}

	bool world_runtime::harm_is_self_inflicted(const health_source& source, std::uint32_t victim_id)
	{
		// By id, not pointer: a causer that is gone has no session. Id 0 is "nothing caused this".
		return source.id != 0 && source.id == victim_id;
	}

	world_runtime::health_source world_runtime::summoner_standing_in(const health_source& source)
	{
		if (source.player != nullptr || source.id == 0 || find_session(source.id) != nullptr)
		{
			return source;
		}
		const npc* striker = find_npc(source.id);
		client_session* owner = striker != nullptr && striker->is_summon() ? present_owner_of(*striker) : nullptr;
		// A dead summoner is not present (PM ruling): nothing is credited or branded to them.
		return owner != nullptr && !owner->dead ? health_source{owner, source.id} : source;
	}

	void world_runtime::note_harm_aggression(client_session& victim, const health_source& source, bool harmed,
	                                         double window_seconds, double now)
	{
		// Recorded on harm, not on the swing, and read only by judge_player_kill; a source with no live session
		// (a creature, a logged-out player) marks nobody.
		if (!harmed || source.player == nullptr || source.player == &victim ||
		    harm_is_self_inflicted(source, victim.entity.id()))
		{
			return;
		}
		note_pvp_aggression(victim, *source.player, window_seconds, now);
	}

	void world_runtime::note_status_aggression(client_session& victim, client_session* author,
	                                           const status_source& source, bool affliction, bool applied,
	                                           double window_seconds, double now)
	{
		// A harmful status is an attack (user, 2026-09-10; spells.md 4.77), judged by the blow's own rule: the
		// author is the source, and only an affliction that actually changed the victim counts.
		note_harm_aggression(victim, health_source{author, source.caster_id}, affliction && applied, window_seconds,
		                     now);
	}

	void world_runtime::judge_player_kill(client_session& killer, client_session& victim, double now)
	{
		namespace game = hb::shared::game;

		// 1999's ClientKilledHandler routing (brand / bounty / war kill); the retaliation exemption is ours, from
		// the user's rule "the first attacker is the criminal" (combat_design.md fork 1).
		if (victim.entity.is_criminal())
		{
			return; // hunting a branded player is sanctioned, never murder (the original pays a bounty here)
		}
		if (victim.entity.get_faction() == game::faction::traveler)
		{
			return; // a traveler is not a protected citizen - the original's ApplyPKpenalty refuses this too
		}
		if (killer.entity.get_faction() == game::faction::traveler)
		{
			// user, 2026-10-07: "Travelers cannot be criminals. To be a criminal you must be part of a faction."
			return;
		}
		if (is_retaliating_against(killer, victim.entity.id(), now))
		{
			// Self-defense: the victim opened the fight, so the brand is theirs.
			log::info("pvp kill: player {} ({}) killed player {} ({}) inside the mutual-combat window - no brand",
			          killer.entity.id(), killer.name, victim.entity.id(), victim.name);
			return;
		}
		// The brand (combat_design.md sect. 1): a same-faction victim, or one who never opted into PvP.
		const bool same_faction = killer.entity.get_faction() == victim.entity.get_faction();
		const bool victim_opted_out = victim.entity.get_engagement() == game::engagement::civilian;
		if (!same_faction && !victim_opted_out)
		{
			return; // an enemy-faction combatant: a legitimate war kill (the original's EnemyKillRewardHandler)
		}

		killer.entity.set_criminal_count(killer.entity.get_criminal_count() +
		                                 m_combat.criminal.brand_per_kill);
		broadcast_status(killer); // the killer and every observer: a brand nobody can see is no punishment
		// Banked now: losing a brand to a crash would be a fairness fault.
		save_player(killer);
		log::info("pvp kill: player {} ({}) murdered player {} ({}) - criminal count now {}", killer.entity.id(),
		          killer.name, victim.entity.id(), victim.name, killer.entity.get_criminal_count());
	}

	world_runtime::health_source world_runtime::struck_by(client_session& attacker)
	{
		return health_source{&attacker, attacker.entity.id()};
	}

	world_runtime::health_source world_runtime::struck_by(const npc& attacker)
	{
		// A creature contributes only its id: no experience, no murder judgement.
		return health_source{nullptr, attacker.entity.id()};
	}

	world_runtime::health_outcome world_runtime::apply_health_delta(client_session& victim, int delta,
	                                                                const health_source& source,
	                                                                const hb::shared::net::attack_event* swing,
	                                                                double now, damage_delivery delivery)
	{
		namespace game = hb::shared::game;

		const bool attacked = delta < 0;
		const bool critical = swing != nullptr && swing->attack_type == attack_type_critical;
		// Arrival grace (HB-0151): a blow on a player still loading the map lands as zero, exactly like a
		// no-damage-zone swing - announced, but with no harm, stagger, aggression or kill.
		if (delta < 0 && arrival_protected(victim, now))
		{
			log::debug("arrival grace: {} damage from {} to '{}' refused", -delta, source.id, victim.name);
			delta = 0;
		}
		// A world control's invulnerability (HB-0568) refuses harm the same way.
		if (delta < 0 && victim.invulnerable)
		{
			delta = 0;
		}
		// God mode (HB-0724) the same: every harm, from every source, lands as zero, so nothing here can kill.
		if (delta < 0 && in_god_mode(victim))
		{
			delta = 0;
		}
		// HB-0857 E.6: the untouchable ability refuses another player's blow, shot, spell or field the same way; a status
		// tick (poison, burn) still lands, and so does a creature's harm.
		if (delta < 0 && delivery != damage_delivery::status_tick && delivery != damage_delivery::other)
		{
			const client_session* harming_player = source.player != nullptr ? source.player : find_session(source.id);
			if (harming_player != nullptr && harming_player != &victim &&
			    special_ability_active(victim, hb::shared::game::item_effect::ability_untouchable, now))
			{
				delta = 0;
			}
		}
		// HB-0767: a no-damage map (maps.damage_allowed = 0, the jails among them) refuses every harm to the player
		// standing on it, whatever its source: a creature's spell, a field and a poison tick all end here. Not
		// `other` (nothing struck: a potion the player drank, and the DEF_CLAUDE_TESTING debug kill, which must be
		// able to force a death anywhere to exercise the death paths). GM tools heal or warp and never harm.
		if (delta < 0 && delivery != damage_delivery::other && !m_maps.damage_allowed(victim.map_id))
		{
			delta = 0;
		}
		// The damage hooks (HB-0395), after armour, before HP lands: a blow cut to 0 lands as a zero one.
		if (delta < 0)
		{
			delta = -scripted_damage(victim, source, -delta, delivery, critical, now);
		}
		// Zero is neither harmful nor restorative: a peace-stance or no-damage-zone swing still announces itself.
		const bool harmful = delta < 0;
		const bool restorative = delta > 0;
		// HB-0852: taking damage (a DoT tick included) and dealing it put both players in combat; a heal or a blow
		// refused above (grace, no-damage map, god mode, a script cut to 0) does not. `other` is only a potion, a GM
		// heal or the debug kill: nothing struck, so no combat.
		if (harmful && delivery != damage_delivery::other)
		{
			note_in_combat(victim, now);
			note_in_combat(source, now);
		}

		// HB-0637: a blow flinches unless it is a damage-over-time tick; only a flinch interrupts a cast or a swing.
		const bool flinches = harmful && delivery_flinches(delivery);

		if (harmful)
		{
			end_npc_interaction(victim, true); // a blow ends any conversation
			if (flinches)
			{
				interrupt_station_use(victim); // and a station use (HB-0661): a real hit stops the craft; a DoT tick does not
				interrupt_fishing(victim);     // and reels in a line, by the same rule (HB-0715)
				interrupt_gathering(victim);   // and stops a herb pick (HB-0815)
			}
			// Every blow funnels through here, so a flinching one breaks the cast once, here (spells.md 4.35a2), with
			// a notice (4.35f), and before the health lands so a lethal blow cancels exactly once.
			if (flinches)
			{
				cancel_cast(victim, hb::shared::net::notice_code::cast_interrupted, now);
			}

			// Holds that break on damage (Hold Person; spells.md 4.50 item 15), broadcast at once so they drop
			// in step with the hp bar.
			if (break_statuses_on_damage(carrier_of(victim), victim.statuses, delta))
			{
				// Logged with the causer: a silent break once left a concealment's end unexplained in the log.
				log::debug("statuses: player {} broke a status by taking {} damage from {}", victim.entity.id(),
				           -delta, source.id);
				broadcast_status_effects(victim.entity.id(), victim.statuses, now);
			}
			// Gain 1 (HB-0490): a blow that got through a worn shield; a blocked one is note_blow_blocked's +2.
			if (delivery == damage_delivery::melee || delivery == damage_delivery::arrow)
			{
				note_blow_on_shield(victim);
			}
		}

		const int hp_before = victim.current_hp;
		victim.current_hp = std::clamp(victim.current_hp + delta, 0, victim.max_hp);
		// Only a non-restoring change can kill, so a heal at 0 hp is never a death.
		const bool killed = !restorative && victim.current_hp <= 0;
		if (harmful && !killed)
		{
			convert_damage_to_mana(victim, hp_before - victim.current_hp, delivery);
		}

		// Self-damage (your own field or spell) is not PvP: it never enters the aggression record or a murder trial.
		const bool self_inflicted = harm_is_self_inflicted(source, victim.entity.id());
		if (harmful)
		{
			statistics_note_harm(source, &victim, 0, hp_before - victim.current_hp, self_inflicted); // HB-0794
		}
		// The mutual-combat window, by the rule a harmful status shares (spells.md 4.77).
		const health_source judged = summoner_standing_in(source); // HB-0431: a summon's harm is its summoner's
		note_harm_aggression(victim, judged, harmful, m_combat.criminal.mutual_combat_window_seconds, now);
		if (flinches && !killed)
		{
			// A surviving hit staggers the player for the hit animation's length.
			victim.flinch_until =
				now + victim.entity.action_duration(static_cast<std::uint8_t>(game::entity_action::hit));
		}
		// Target inheritance (user, 2026-09-08; see decisions/server-tuning.md, summon_defends_summoner): the
		// attacker's summons take the victim, the victim's defend them; self-harm fires neither.
		if (harmful && !killed && !self_inflicted)
		{
			if (source.player != nullptr)
			{
				summons_engage(*source.player, victim.entity.id(), false, now);
			}
			if (source.id != 0)
			{
				summons_engage(victim, source.id, true, now);
			}
		}

		// The damage dealt: overkill reports in full. What every caller shows.
		const health_outcome outcome{harmful ? -delta : 0, killed};
#ifdef DEF_CLAUDE_TESTING
		m_funnel_record.last_delivery = delivery;
		m_funnel_record.last_outcome = outcome;
#endif

		// Announce, then the bar, then die: the killed flag rides the swing, so the swing precedes the corpse.
		if (swing != nullptr)
		{
			announce_swing(*swing, false, outcome.damage, killed);
		}
		// The flinch cuts the victim's own swing short (HB-0637), after the blow that caused it is announced.
		if (flinches && !killed)
		{
			cancel_pending_swing(victim.entity.id());
		}
		broadcast_entity_hp(victim); // every call, blow or not
		if (attacked)
		{
			note_creature_attack_landed(source, scripts::victim_kind::player, victim.entity.id(), delivery,
			                            outcome.damage, killed, now);
		}

		if (killed)
		{
			if (judged.player != nullptr && judged.player != &victim && !self_inflicted)
			{
				// Judged before kill_player sheds a count, or a criminal's last count turns a bounty into murder.
				judge_player_kill(*judged.player, victim, now);
			}
			statistics_note_death(victim, source, self_inflicted); // HB-0794: by the killing blow's cause
			// Every player death passes here (HB-0395).
			static_cast<void>(fire_hook<scripts::hook_player_before_death>(
				victim, now,
				[&](const scripts::hook_context& context)
				{
					return scripts::hook_player_before_death{
						.context = context,
						.player_id = victim.entity.id(),
						.killer_id = source.id,
						.killer_is_player = source.player != nullptr || (source.id != 0 && find_session(source.id) != nullptr)};
				}));
			kill_player(victim, now);
		}
		return outcome;
	}

	world_runtime::health_outcome world_runtime::apply_health_delta(npc& victim, int delta,
	                                                                const health_source& source,
	                                                                const hb::shared::net::attack_event* swing,
	                                                                double now, damage_delivery delivery)
	{
		namespace game = hb::shared::game;

		// A corpse takes nothing: it never drops or counts a second time.
		if (victim.dead)
		{
			return health_outcome{};
		}

		bool harmful = delta < 0;
		const bool attacked = harmful;
		const bool restorative = delta > 0;
		const bool critical = swing != nullptr && swing->attack_type == attack_type_critical;

		// HB-0638 backstop: the target gates refuse an invulnerable creature first; a blow that still arrives lands
		// nowhere - no wake, flinch, number or retaliation. A pending swing still closes, as a miss.
		if (harmful && refuses_harm(victim))
		{
			if (swing != nullptr && swing->hit == hb::shared::net::attack_hit_pending)
			{
				broadcast_swing_resolution(hb::shared::net::swing_resolution{.attacker_id = swing->attacker_id,
				                                                             .target_id = swing->target_id,
				                                                             .outcome = hb::shared::net::swing_outcome::missed,
				                                                             .attack_type = swing->attack_type});
			}
			return health_outcome{};
		}

		// Struck or healed from out of every player's range (a guard's blow, a field): it wakes to answer.
		wake_creature(victim, now, scripts::wake_cause::struck);

		// Heading back after a leash pull it evades a blow from outside its spawn leash (user, 2026-10-01):
		// nothing below happens. The spell paths ask first, so only a swing reaches here evaded.
		if (harmful && strike_evaded(victim, source.id))
		{
			if (swing != nullptr)
			{
				announce_swing(*swing, true, 0, false);
			}
			if (const npc* attacker = find_npc(source.id); attacker != nullptr && source.player == nullptr)
			{
				const std::uint32_t victim_id = victim.entity.id();
				static_cast<void>(fire_hook<scripts::hook_creature_attack_dodged>(
					*attacker, now, [victim_id](const scripts::hook_context& context)
					{ return scripts::hook_creature_attack_dodged{.context = context, .victim_id = victim_id}; }));
			}
#ifdef DEF_CLAUDE_TESTING
			m_funnel_record.last_delivery = delivery;
			m_funnel_record.last_outcome = health_outcome{};
#endif
			return health_outcome{.evaded = true};
		}
		// The damage hooks (HB-0395), after the evade, before HP lands: a blow cut to 0 lands as a zero one.
		if (harmful)
		{
			delta = -scripted_damage(victim, source, -delta, delivery, critical, now);
			harmful = delta < 0;
		}
		if (harmful && delivery != damage_delivery::other) // other: a potion, a GM heal or the debug kill
		{
			note_in_combat(source, now); // HB-0852: dealing damage to a creature, a DoT tick included
		}

		// A creature's hold breaks on the same signal a player's does (spells.md 4.50 item 15).
		if (harmful && break_statuses_on_damage(carrier_of(victim), victim.statuses, delta))
		{
			log::debug("statuses: creature {} broke a status by taking {} damage from {}", victim.entity.id(),
			           -delta, source.id);
			broadcast_status_effects(victim.entity.id(), victim.statuses, now);
		}

		const int hp_before = victim.current_hp;
		victim.current_hp = std::clamp(victim.current_hp + delta, 0, victim.max_hp);
		const bool killed = !restorative && victim.current_hp <= 0;
		if (harmful)
		{
			statistics_note_harm(source, nullptr, victim.creature_id, hp_before - victim.current_hp, false); // HB-0794
		}
		if (regen_clock_restarts(harmful, victim.target_id != 0))
		{
			restart_regen_clock(victim, now);
		}

		// creature_after_hit (HB-0395), the blow landed; then, survived, creature_before_retaliate may turn it on its
		// attacker or hold it back (consider_retaliation, after the flinch).
		if (harmful)
		{
			static_cast<void>(fire_hook<scripts::hook_creature_after_hit>(
				victim, now,
				[&](const scripts::hook_context& context)
				{
					return scripts::hook_creature_after_hit{.context = context,
					                                        .attacker_id = source.id,
					                                        .delivery = delivery_kind_of(delivery),
					                                        .damage = -delta,
					                                        .hp_left = victim.current_hp,
					                                        .killed = killed};
				}));
		}
		const bool flinches = harmful && !killed && delivery_flinches(delivery);
		if (harmful && !killed)
		{
			// A surviving hit staggers the creature for its hit animation's length; a DoT tick does not (HB-0637).
			if (flinches)
			{
				victim.flinch_until =
					now + victim.entity.action_duration(static_cast<std::uint8_t>(game::creature_action::hit));
			}
			consider_retaliation(victim, source, now);
		}
		// Target inheritance, offensive half: in the damage funnel so spells count, never on the killing blow.
		if (harmful && !killed && source.player != nullptr)
		{
			summons_engage(*source.player, victim.entity.id(), false, now);
		}

		const health_outcome outcome{harmful ? -delta : 0, killed};
#ifdef DEF_CLAUDE_TESTING
		m_funnel_record.last_delivery = delivery;
		m_funnel_record.last_outcome = outcome;
#endif
		if (swing != nullptr)
		{
			announce_swing(*swing, false, outcome.damage, killed);
		}
		// The flinch cuts the creature's own swing short (HB-0637).
		if (flinches)
		{
			cancel_pending_swing(victim.entity.id());
		}
		// No entity_hp for a creature: its hp has never been streamed.
		if (attacked)
		{
			note_creature_attack_landed(source, scripts::victim_kind::creature, victim.entity.id(), delivery,
			                            outcome.damage, killed, now);
		}

		if (killed)
		{
			// The player who made the kill, whether or not the blow pays experience (1999: the attacker is a player):
			// a status tick, a part-payload splash or a field names them by id only.
			client_session* killer = source.player != nullptr ? source.player : find_session(source.id);
			// HB-0431: a summon's kill is its summoner's, in full (experience, statistics, drops, hooks).
			bool by_summon = false;
			if (killer == nullptr)
			{
				if (const npc* striker = find_npc(source.id); striker != nullptr && striker->is_summon())
				{
					killer = present_owner_of(*striker);
					killer = killer != nullptr && !killer->dead ? killer : nullptr; // a dead summoner is not present
					by_summon = killer != nullptr;
				}
			}
			const creature_template* tmpl = m_creatures.template_of(victim.creature_id);
			if (killer != nullptr && tmpl != nullptr && !victim.is_summon())
			{
				// HB-0794 / HB-0880: every kill a player makes counts for them, once, experience or not; a summon never.
				m_statistics.add(killer->character_id, statistic::creature_kills);
				m_statistics.add(killer->character_id, statistic_table::kills_by_creature, victim.creature_id);
			}
			if ((source.player != nullptr || by_summon) && tmpl != nullptr)
			{
				// A summon pays no experience to anyone (HB-0431, user); its death hooks still fire.
				const std::uint64_t award = victim.is_summon() ? 0 : creature_experience_award(victim, *tmpl);
				credit_creature_kill(*killer, victim, award, now);
			}
			// The hooks can grow m_npcs, so the corpse is looked up again by id (HB-0875).
			const std::uint32_t corpse_id = victim.entity.id();
			kill_creature(victim, now, source.id);
			// The loot lands round the corpse as it falls; no player killer drops nothing.
			if (const npc* corpse = find_npc(corpse_id); corpse != nullptr)
			{
				static_cast<void>(roll_creature_drops(*corpse, killer, now));
			}
		}
		return outcome;
	}

	void world_runtime::convert_damage_to_mana(client_session& victim, int damage, damage_delivery delivery)
	{
		namespace game = hb::shared::game;

		// HB-0846 (1999): only a struck player's surviving blow converts; fields and status ticks never do
		const bool struck = delivery == damage_delivery::melee || delivery == damage_delivery::arrow ||
		                    delivery == damage_delivery::spell;
		if (!struck || damage <= 0)
		{
			return;
		}
		const int pct = std::min(combat_profile_of(victim).damage_to_mana_pct, m_combat.damage_to_mana_cap_pct);
		if (pct <= 0)
		{
			return;
		}
		// truncated; a surviving spell hit gives at least 1 MP (1999 added 1 after the percent)
		const int spell_bonus = delivery == damage_delivery::spell ? mana_converting_spell_bonus : 0;
		apply_pool_delta(victim, game::stat_pool::mp, damage * pct / game::percent_whole + spell_bonus);
	}

	int world_runtime::apply_pool_delta(client_session& subject, hb::shared::game::stat_pool pool, int delta)
	{
		namespace game = hb::shared::game;

		// HP is refused here: it belongs to apply_health_delta, the one HP path.
		int* current = nullptr;
		int maximum = 0;
		switch (pool)
		{
		case game::stat_pool::mp:
			current = &subject.current_mp;
			maximum = subject.max_mp;
			break;
		case game::stat_pool::sp:
			current = &subject.current_sp;
			maximum = subject.max_sp;
			break;
		case game::stat_pool::hp:
			log::warning("pools: player {} - an hp change reached apply_pool_delta; hp belongs to "
			             "apply_health_delta and nothing was applied",
			             subject.entity.id());
			return 0;
		case game::stat_pool::none:
			return 0;
		}

		// Returns what was actually applied, so the log and the player's bar agree.
		const int before = *current;
		*current = std::clamp(before + delta, 0, maximum);
		const int applied = *current - before;
		if (applied != 0)
		{
			send_player_vitals(subject); // MP and SP are owner-private: no observer half
		}
		return applied;
	}

	int world_runtime::apply_pool_delta(npc& subject, hb::shared::game::stat_pool pool, int delta)
	{
		namespace game = hb::shared::game;

		// A creature has mp and no sp: an sp change applies nothing and the caller reports the miss.
		if (pool != game::stat_pool::mp)
		{
			return 0;
		}
		const int before = subject.current_mp;
		subject.current_mp = std::clamp(before + delta, 0, subject.max_mp);
		return subject.current_mp - before; // no stream: a creature's mp has never been on the wire
	}

	void world_runtime::handle_attack(client_session& session, const hb::shared::net::attack_request& request,
	                                  double now)
	{
		namespace game = hb::shared::game;

		// dead: a killed player cannot swing until they revive (the client locks input; enforced here too)
		if (session.dead)
		{
			return;
		}

		// An armed cast is not interrupted by the caster's own swing: the request is dropped.
		if (session.cast_armed)
		{
			return;
		}
		interrupt_station_use(session); // swinging ends a station use (HB-0661)
		interrupt_fishing(session);     // and a line (HB-0715)
		interrupt_gathering(session);   // and a herb pick (HB-0815)
		// A status that blocks attacking answers with status_forbids; the two refusals above stay silent,
		// since the client already renders those states.
		const status_gates attack_gates = gates_of(session.statuses);
		if (attack_gates.blocks_attack)
		{
			log::debug("attack refused: player {} is gated by a status", session.entity.id());
			send_action_notice(session, hb::shared::net::notice_code::status_forbids);
			return;
		}

		// Swing floor: the swing duration less a grace, so a client-paced swing always lands (600 - 150 = 450 ms,
		// the 1999 floor); a melee weapon swung below its STR requirement is longer (HB-0775, the full swing) and a
		// slowing status stretches it. Too soon is dropped silently. A resource strike is gathering, not a swing: it
		// is never slowed, whatever tool swings it (the client plays it at full speed too).
		const bool resource_strike = m_maps.is_resource_node(request.target_id);
		const int slow_pct = resource_strike ? no_swing_slow_pct : swing_slow_pct_of(session);
		// HB-0840: Agile hastes a melee swing and a bow shot alike, never a resource strike
		const int haste_pct = resource_strike ? no_swing_haste_pct : swing_haste_pct_of(session);
		const double swing_seconds = player_swing_seconds(slow_pct, haste_pct);
		const double swing_floor_seconds = player_swing_floor_seconds(attack_gates.speed_scale, slow_pct, haste_pct);
		if (now - session.last_attack_seconds < swing_floor_seconds)
		{
			return;
		}
		// The last swing lands first (HB-0637), its bolt with it, before any target is judged: it may kill this one.
		flush_pending_swing(session.entity.id(), now);

		// HB-0645: a resource node is struck, never fought: its own gates, no permission, no pending swing, and no
		// stance latch (gathering never flips the stance).
		if (resource_strike)
		{
			handle_resource_strike(
				session, request, now,
				player_impact_delay_seconds(attack_gates.speed_scale, swing_floor_seconds, slow_pct));
			return;
		}

		// The per-swing stance latch, a safety net for a lost stance_change_request. After the swing floor (which
		// bounds its broadcasts), before the target checks; an explicit request in play always wins.
		const bool attack_combat_stance = request.stance != stance_peace;
		if (attack_may_latch_stance(session, attack_combat_stance, now))
		{
			adopt_combat_stance(session, attack_combat_stance);
		}

		// A creature first, else another player - never the attacker itself.
		npc* target_npc = find_npc(request.target_id);
		client_session* target_player = nullptr;
		if (target_npc == nullptr && request.target_id != session.entity.id())
		{
			target_player = find_session(request.target_id);
		}
		if (target_npc == nullptr && target_player == nullptr)
		{
			// Logged: a silent drop once made a player swing look like a client bug.
			log::debug("attack dropped: player {} named unresolvable target {}", session.entity.id(),
			           request.target_id);
			return;
		}

		// One flattened view of either kind, so every gate is written once; only the damage branches on kind.
		const bool target_is_player = target_player != nullptr;
		const game::entity& target_entity =
			target_is_player ? static_cast<const game::entity&>(target_player->entity) : target_npc->entity;
		const std::int64_t target_map = target_is_player ? target_player->map_id : target_npc->map_id;
		const bool target_dead = target_is_player ? target_player->dead : target_npc->dead;

		// a corpse is not a target, and neither is anything standing on another map
		if (target_dead || target_map != session.map_id)
		{
			return;
		}

		// Permission, shared with the client's cursor (relationship.h); this side is the authority.
		const game::attack_permission permission = game::attack_permission_of(
			game::identity_of_player(session.entity),
			target_is_player ? game::identity_of_player(target_player->entity)
			                 : game::identity_of_creature(target_npc->entity),
			m_combat.pvp);
		// The Ctrl gate (HB-0378), swings and shots alike: a non-hostile target needs safe mode OFF and Ctrl held.
		const bool safe_mode = hb::shared::net::attack_modes_safe(request.attack_modes);
		const bool force_held = hb::shared::net::attack_modes_force(request.attack_modes);
		session.last_attack_modes = request.attack_modes;
		if (!game::may_strike(permission, safe_mode, force_held))
		{
			log::debug("attack refused: player {} may not strike target {} (permission={}, safe {}, ctrl {})",
			           session.entity.id(), request.target_id, attack_permission_name(permission), safe_mode ? 1 : 0,
			           force_held ? 1 : 0);
			return;
		}

		// dealing combat ends any open NPC conversation (the keeper stops talking to a brawler)
		end_npc_interaction(session, true);

		// A bow fires basic and critical shots, a critical at the bow's full range (user, 2026-10-06); a dash is a
		// melee lunge, so a dash request with a bow is fired as a basic shot. In PEACE a bow does not shoot: any
		// request is the plain melee peace swing at melee reach (user, 2026-10-06), with no ammo, wear or impact.
		const bool peace_attack = request.stance == stance_peace;
		const bool peace_with_bow = peace_attack && equipped_ranged_weapon(session) != nullptr;
		const item_definition* bow = peace_attack ? nullptr : equipped_ranged_weapon(session);
		std::uint8_t attack_type =
			((bow != nullptr && request.attack_type == attack_type_dash) || peace_with_bow) ? attack_type_basic
			                                                                                 : request.attack_type;
		// A critical needs one held (HB-0424) and full mastery in the weapon's skill (HB-0774, user 2026-10-29); lacking
		// either it goes out as a basic swing, seamlessly, and no charge is spent (the spend below keys on attack_type).
		if (attack_type == attack_type_critical &&
		    (session.critical_strikes <= 0 || !special_attack_mastery_full(session, bow)))
		{
			attack_type = attack_type_basic;
		}
		// A dash needs the same full mastery (HB-0777, user 2026-10-29); below it the request is a basic swing: no dash
		// bonuses, and from two tiles it fails the basic reach check below like any out-of-reach swing.
		if (attack_type == attack_type_dash && !special_attack_mastery_full(session, bow))
		{
			attack_type = attack_type_basic;
		}
		// HB-0630 (user, 2026-10-18): a battle staff's critical is reach, not damage - see the reach and the roll below.
		const bool battle_staff = bow == nullptr && on_attack_spell_of(session) != nullptr;
		// A staff critical's reach hangs on the bolt, so a critical decides it here, once; any other swing below.
		const bool bolt_decided_early = battle_staff && attack_type == attack_type_critical;
		std::optional<on_attack_bolt> bolt;
		if (bolt_decided_early)
		{
			bolt = bolt_for_swing(session, peace_attack, target_player, target_npc, target_entity, safe_mode, force_held,
			                      now);
		}
		const int shot_dx = target_entity.tile_x() - session.entity.tile_x();
		const int shot_dy = target_entity.tile_y() - session.entity.tile_y();

		const bool staff_reach = battle_staff && (!battle_staff_reach_needs_bolt || bolt.has_value());
		// HB-0861 E.10: a long-reach weapon (kind 42) lengthens the basic swing and, where longer, the critical's
		const int weapon_reach = bow == nullptr ? combat_profile_of(session).melee_reach_tiles : 0;
		const int basic_reach = std::max(hand_melee_reach_tiles, weapon_reach);
		const int critical_reach =
			std::max(staff_reach ? battle_staff_critical_reach_tiles : m_combat.crit_attack_range, weapon_reach);
		// Reach by attack type (dash and critical already gated on full mastery above): a dash lunges one tile from exactly the dash distance
		// then strikes (1999's DEF_OBJECTATTACKMOVE); a critical reaches crit_attack_range; a basic is adjacent.
		int reach = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(),
		                                     target_entity.tile_x(), target_entity.tile_y());
		if (bow != nullptr)
		{
			// A shot reaches in a straight line inside the shared attack circle; no wall or line-of-sight test (user ruling).
			if (!game::in_ranged_reach(shot_dx, shot_dy, m_combat.ranged.max_range_tiles))
			{
				log::debug("shot dropped: player {} target {} is {},{} tiles away, past the {}-tile reach",
				           session.entity.id(), request.target_id, shot_dx, shot_dy, m_combat.ranged.max_range_tiles);
				return;
			}
		}
		else if (attack_type == attack_type_dash)
		{
			if (reach != dash_distance_tiles)
			{
				return; // a dash is exactly a two-tile lunge; any other distance is not a valid dash
			}
			const int dx = (target_entity.tile_x() > session.entity.tile_x()) -
			               (target_entity.tile_x() < session.entity.tile_x());
			const int dy = (target_entity.tile_y() > session.entity.tile_y()) -
			               (target_entity.tile_y() < session.entity.tile_y());
			const int step_x = session.entity.tile_x() + dx;
			const int step_y = session.entity.tile_y() + dy;
			const game::map_data* map = m_maps.map_of(session.map_id);
			if (map == nullptr || !map->is_passable(step_x, step_y) ||
			    tile_occupied(session.map_id, step_x, step_y, session.entity.id()))
			{
				// Lunge tile blocked: snap back as unspecified, never blocked_*, which would license a re-path.
				hb::shared::net::move_reject snap;
				snap.sequence = 0;
				snap.x = session.entity.tile_x();
				snap.y = session.entity.tile_y();
				snap.direction = session.entity.facing();
				snap.reason = hb::shared::net::move_reject_reason::unspecified;
				session.conn.queue_message(snap.serialize());
				return;
			}
			// the lunge is a real one-tile step, so it records its origin exactly as a walk does (spells.md 4.4b)
			session.step_from_x = session.entity.tile_x();
			session.step_from_y = session.entity.tile_y();
			session.entity.start_move(game::direction_from_delta(dx, dy), false);
			sync_tile(session);
			// Charged to the movement budget like any tile, or a dash chain is a speedhack.
			spend_move_budget(session, now, move_floor_of(session));
			// Still arriving for the swing's duration, so creatures cannot strike it mid-lunge.
			session.settled_at_seconds = now + swing_seconds;
			broadcast_move(session);
			reach = hand_melee_reach_tiles; // now adjacent to the target
		}
		else
		{
			const int max_reach = (attack_type == attack_type_critical) ? critical_reach : basic_reach;
			if (reach < hand_melee_reach_tiles || reach > max_reach)
			{
				return;
			}
		}

		session.last_attack_seconds = now;
		// The swing ends one full swing after this arrival (the length the client retimes its swing to), and the
		// move hold runs from there (HB-0354). Unslowed, as the client plays it; a dash's client-only impact hold is
		// left out, so the server releases a dash a frame early (lenient by agreement).
		hold_movement_after(session, now + swing_seconds);
		// The attacker's output factor (Berserk, spells.md 4.50 item 18), read before the break below, under the
		// statuses on at commit; a swing carries {melee, physical} (spells.md 4.73b), a shot {arrow, physical}.
		const game::aspect_set carried = bow != nullptr ? game::ranged_pass_aspects() : game::melee_pass_aspects();
		// A complete set's physical bonus (HB-0465) folds into the same product, so swing and shot both gain it.
		const double attacker_output_scale = fold_damage_output_factor(
			catalog_damage_output_scale(m_spells, session.statuses, carried), worn_set_bonus(session).physical_damage_factor);
		// The swing is committed (a peace or no-damage swing too), so it breaks a concealment - before the blow,
		// so an enemy is shown the attacker before watching them swing.
		if (break_statuses_on_attack(carrier_of(session), session.statuses))
		{
			log::debug("statuses: player {} broke a status by attacking target {}", session.entity.id(),
			           request.target_id);
			broadcast_status_effects(session.entity.id(), session.statuses, now);
		}
		// face the target so the swing animation points the right way (recomputed after a possible dash step)
		const game::direction face = game::direction_from_delta(
			target_entity.tile_x() - session.entity.tile_x(), target_entity.tile_y() - session.entity.tile_y());
		session.entity.set_direction(static_cast<std::uint8_t>(face));

		// The motion. A swing's damage and killed are stamped by apply_health_delta; a shot's ride ranged_impact.
		hb::shared::net::attack_event event;
		event.attacker_id = session.entity.id();
		event.target_id = target_entity.id();
		event.attack_type = attack_type;
		event.stance = request.stance; // which motion played, not whether it harmed
		event.delivery = static_cast<std::uint8_t>(bow != nullptr ? hb::shared::net::attack_delivery::arrow
		                                                          : hb::shared::net::attack_delivery::melee);
		// A complete worn set plays its visual on every bow or melee attack (HB-0465), the no-ammo draw included.
		event.set_bonus = static_cast<std::uint8_t>(worn_set_bonus(session).visual);
		// HB-0775: observers stretch the wind-up by it; 0 for a shot (no melee weapon is worn with a bow)
		event.swing_slow_pct = static_cast<std::uint8_t>(slow_pct);
		event.swing_haste_pct = static_cast<std::uint8_t>(haste_pct); // HB-0840: observers shorten the motion by it

		// With an ammo weapon a critical IS the ammunition (user, HB-0461): it spends the held critical and no arrow,
		// so it fires from an empty bag. A normal shot with no matching ammunition still plays, so every observer
		// sees the draw: nothing flies, nothing is spent or worn, and the target is not touched (no wake, no aggro).
		const bool critical_shot = bow != nullptr && attack_type == attack_type_critical;
		hb::shared::net::inventory_item* ammo =
			bow != nullptr && !critical_shot ? find_ammo_stack(session, bow->ammo_sub_type) : nullptr;
		if (ammo != nullptr && !session.item_affixes.contains(ammo->id) &&
		    !ledger_covers(bag_of(session.character_id), static_cast<int>(ammo->item_id), 1, cause_of(ledger_sink::ammo)))
		{
			ammo = nullptr; // HB-0887: an arrow the ledger does not hold is not shot
		}
		if (bow != nullptr && !critical_shot && ammo == nullptr)
		{
			log::debug("shot: player {} has no ammunition of sub-type {} for target {}", session.entity.id(),
			           bow->ammo_sub_type, request.target_id);
			event.hit = hb::shared::net::attack_hit_missed;
			event.no_ammo = true;
			broadcast_attack(event);
			return;
		}

		// A peace-stance attack of any type is animation-only (combat_design.md); it still costs the cooldown.
		// Zone gate: no damage on a no-damage map or when either tile is a no-damage pad; the swing still plays.
		const bool zone_blocks =
			!damage_allowed_between(session, session.map_id, target_entity.tile_x(), target_entity.tile_y());
		const bool no_damage = peace_attack || zone_blocks;
		// HB-0630: a wielder whose weapon's spell can be cast strikes with the bolt alone; the blow lands for nothing.
		// A 0 blow fires no on-hit scripts, flinch or retaliation; the bolt's own damage does, a tick later (intended).
		if (!bolt_decided_early && bow == nullptr)
		{
			bolt = bolt_for_swing(session, peace_attack, target_player, target_npc, target_entity, safe_mode, force_held,
			                      now);
		}

		// The attack is accepted: a critical spends the one it holds, and the owner's count moves at once - a bolt
		// swing too, or critical reach would be a free, endless bolt.
		if (attack_type == attack_type_critical)
		{
			if (!m_combat.critical_strikes_unlimited)
			{
				--session.critical_strikes;
				send_player_vitals(session);
			}
		}

		if (bow != nullptr)
		{
			// The draw plays now with no number (user, 2026-10-06: the damage lands as the arrow does). A harmless
			// shot (a combat-stance shot in a no-damage zone; peace never reaches here) spends no arrow, lands nothing.
			event.hit = hb::shared::net::attack_hit_missed;
			broadcast_attack(event);
			if (!no_damage)
			{
				loose_arrow(session, *bow, ammo, target_entity.id(), shot_dx, shot_dy, attack_type,
				            attacker_output_scale, now); // `ammo` (null for a critical) is gone from here
			}
			return;
		}

		// HB-0637: the swing plays now and its harm waits for the impact (land_player_swing), where a flinch, a death,
		// a step or a warp may have cancelled it first. A harmless swing (peace, a no-damage zone) waits too: it can
		// be cancelled like any other, and resolves as a miss.
		event.hit = hb::shared::net::attack_hit_pending;
		broadcast_attack(event);
		pending_swing swing;
		swing.target_id = target_entity.id();
		swing.attack_type = attack_type;
		// A battle staff's critical adds no damage, on the melee fallback too: it rolls as a basic swing.
		swing.rolled_type = battle_staff && attack_type == attack_type_critical ? attack_type_basic : attack_type;
		swing.harmless = no_damage;
		swing.reach_tiles = attack_type == attack_type_critical ? critical_reach
		                    : attack_type == attack_type_dash  ? hand_melee_reach_tiles // E.10: a dash is unchanged
		                                                       : basic_reach;
		swing.weapon_row_id = swung_weapon_row_id(session);
		swing.output_scale = attacker_output_scale;
		double impact_delay =
			player_impact_delay_seconds(attack_gates.speed_scale, swing_floor_seconds, slow_pct, haste_pct);
		// HB-0630: the bolt flies on every bolt swing; the spell path judges its own evade and permission.
		if (bolt.has_value())
		{
			swing.bolt = pending_bolt{
				.staff_row_id = bolt->staff_row_id, .spell_id = bolt->spell->id, .mana_cost = bolt->mana_cost};
			// Fired at the end of the swing less its travel (user, 2026-10-18), never before the blow connects.
			impact_delay = on_attack_bolt_delay_seconds(
				*bolt->spell,
				game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), target_entity.tile_x(),
			                             target_entity.tile_y()),
				swing_floor_seconds, slow_pct, haste_pct);
		}
		swing.resolve_at_seconds = now + impact_delay;
		m_pending_swings.insert_or_assign(session.entity.id(), swing);
	}

	double world_runtime::player_impact_delay_seconds(double speed_scale, double swing_floor_seconds,
	                                                  int slow_pct, int haste_pct) const
	{
		// HB-0775: the whole extra of a slow swing is wind-up, so the impact moves by all of it
		const hb::shared::game::swing_timing timing = hb::shared::game::wind_up_timing(
			player_swing_seconds(no_swing_slow_pct, haste_pct), hb::shared::game::attack_impact_fraction, slow_pct);
		return std::min(timing.impact * speed_scale, swing_floor_seconds);
	}

	int world_runtime::hasted_swing_ms(int haste_pct) const
	{
		return hb::shared::game::hasted_swing_ms(m_combat.attack_swing_ms, haste_pct, m_combat.attack_swing_floor_ms);
	}

	double world_runtime::player_swing_seconds(int slow_pct, int haste_pct) const
	{
		const double full_swing = static_cast<double>(hasted_swing_ms(haste_pct)) / units::milliseconds_per_second;
		return hb::shared::game::wind_up_timing(full_swing, hb::shared::game::attack_impact_fraction, slow_pct).total;
	}

	double world_runtime::player_swing_floor_seconds(double speed_scale, int slow_pct, int haste_pct) const
	{
		return std::max(0.0, player_swing_seconds(slow_pct, haste_pct) - attack_swing_grace_seconds) * speed_scale;
	}

	int world_runtime::swing_haste_pct_of(client_session& session)
	{
		return std::clamp(combat_profile_of(session).haste_pct, no_swing_haste_pct, hb::shared::game::percent_whole);
	}

	int world_runtime::swing_slow_pct_of(const client_session& session) const
	{
		const item_definition* weapon = swung_melee_weapon(session);
		if (weapon == nullptr)
		{
			return no_swing_slow_pct;
		}
		namespace game = hb::shared::game;
		return game::swing_slow_pct(full_stats_of(session).strength, game::requirements_of(*weapon),
		                            m_combat.full_swing_slowest_pct);
	}

	double world_runtime::creature_impact_delay_seconds(const npc& subject, double now) const
	{
		const double animated =
			subject.entity.action_duration(static_cast<std::uint8_t>(hb::shared::game::creature_action::attack));
		const double stretched =
			hb::shared::game::attack_impact_fraction * animated * gates_of(subject.statuses).speed_scale;
		// Never past the creature's next swing (its cadence is charged before this is asked).
		return std::clamp(stretched, 0.0, std::max(0.0, subject.next_attack_time - now));
	}

	std::uint64_t world_runtime::swung_weapon_row_id(const client_session& session) const
	{
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			if (worn.location != location_equipped || (worn.max_durability > 0 && worn.current_durability == 0))
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(worn.item_id));
			if (def != nullptr &&
			    hb::shared::game::is_melee_weapon_slot(static_cast<hb::shared::game::equip_position>(def->equip_position)))
			{
				return worn.id;
			}
		}
		return 0;
	}

	bool world_runtime::delivery_flinches(damage_delivery delivery)
	{
		return delivery != damage_delivery::status_tick && delivery != damage_delivery::field;
	}

	void world_runtime::resolve_pending_swings(double now)
	{
		if (m_pending_swings.empty())
		{
			return;
		}
		// Earliest first, ids breaking ties, so a pass is deterministic. Each is looked up again as it comes: a landing
		// may flinch or kill another attacker whose swing is due in this same pass, and that one is gone.
		std::vector<std::pair<double, std::uint32_t>> due;
		for (const auto& [attacker_id, swing] : m_pending_swings)
		{
			if (swing.resolve_at_seconds <= now)
			{
				due.emplace_back(swing.resolve_at_seconds, attacker_id);
			}
		}
		std::ranges::sort(due);
		for (const auto& [resolve_at, attacker_id] : due)
		{
			flush_pending_swing(attacker_id, now);
		}
	}

	void world_runtime::flush_pending_swing(std::uint32_t attacker_id, double now)
	{
		const auto waiting = m_pending_swings.find(attacker_id);
		if (waiting == m_pending_swings.end())
		{
			return;
		}
		// Taken out first: the landing may kill and save, and nothing it reaches may see this swing still waiting.
		const pending_swing swing = waiting->second;
		m_pending_swings.erase(waiting);
		land_pending_swing(attacker_id, swing, now);
	}

	void world_runtime::cancel_pending_swing(std::uint32_t attacker_id)
	{
		const auto waiting = m_pending_swings.find(attacker_id);
		if (waiting == m_pending_swings.end())
		{
			return;
		}
		const pending_swing swing = waiting->second;
		m_pending_swings.erase(waiting);
		broadcast_swing_without_harm(attacker_id, swing, hb::shared::net::swing_outcome::cancelled);
	}

	void world_runtime::land_pending_swing(std::uint32_t attacker_id, const pending_swing& swing, double now)
	{
		if (swing.resource_strike)
		{
			if (client_session* gatherer = find_session(attacker_id))
			{
				land_resource_strike(*gatherer, swing, now);
			}
			return;
		}
		if (client_session* session = find_session(attacker_id))
		{
			land_player_swing(*session, swing, now);
		}
		else if (npc* subject = find_npc(attacker_id))
		{
			land_creature_swing(*subject, swing, now);
		}
		// An attacker gone resolves silently: no message is needed, since the client keeps no per-swing state.
	}

	void world_runtime::land_player_swing(client_session& session, const pending_swing& swing, double now)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		const std::uint32_t attacker_id = session.entity.id();
		npc* target_npc = find_npc(swing.target_id);
		client_session* target_player = target_npc == nullptr ? find_session(swing.target_id) : nullptr;
		// An attacker gone or dead never reached its impact: cancelled (death cancels it first; this is the backstop).
		if (!session.entered || session.dead)
		{
			broadcast_swing_without_harm(attacker_id, swing, net::swing_outcome::cancelled);
			return;
		}
		// Still swinging the weapon it swung (a swap or a break mid-swing misses).
		const bool weapon_kept = swung_weapon_row_id(session) == swing.weapon_row_id;
		// The target: alive, on the attacker's map, and not loading a map (HB-0151, as creature_attack refuses it).
		const bool target_here =
			target_npc != nullptr ? !target_npc->dead && target_npc->map_id == session.map_id
			                      : target_player != nullptr && target_player->entered && !target_player->dead &&
			                            target_player->map_id == session.map_id && !arrival_protected(*target_player, now);
		if (!weapon_kept || !target_here)
		{
			broadcast_swing_without_harm(attacker_id, swing, net::swing_outcome::missed);
			statistics_note_strike(session, false, false);
			return;
		}
		const game::entity& target =
			target_npc != nullptr ? target_npc->entity : static_cast<const game::entity&>(target_player->entity);
		// A harmless swing wakes what it swung at, as its zero blow always did, and lands nothing.
		if (swing.harmless)
		{
			if (target_npc != nullptr)
			{
				wake_creature(*target_npc, now, scripts::wake_cause::struck);
			}
			broadcast_swing_without_harm(attacker_id, swing, net::swing_outcome::missed);
			return;
		}
		// Still in the swing's reach, on ground that allows damage, and still a target this player may strike.
		const bool in_reach = game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), target.tile_x(),
		                                               target.tile_y()) <= swing.reach_tiles;
		const bool zone_allows = damage_allowed_between(session, session.map_id, target.tile_x(), target.tile_y());
		const game::attack_permission permission = game::attack_permission_of(
			game::identity_of_player(session.entity),
			target_player != nullptr ? game::identity_of_player(target_player->entity)
			                         : game::identity_of_creature(target_npc->entity),
			m_combat.pvp);
		// Under the safe mode and Ctrl the player holds NOW, as the bolt's re-check reads them (HB-0630).
		const bool permitted = game::may_strike(permission, net::attack_modes_safe(session.last_attack_modes),
		                                        net::attack_modes_force(session.last_attack_modes));
		if (!in_reach || !zone_allows || !permitted)
		{
			log::debug("swing missed at impact: player {} target {} (reach {}, zone {}, permitted {})", attacker_id,
			           swing.target_id, in_reach ? 1 : 0, zone_allows ? 1 : 0, permitted ? 1 : 0);
			broadcast_swing_without_harm(attacker_id, swing, net::swing_outcome::missed);
			statistics_note_strike(session, false, false);
			return;
		}

		// The physical resolve (HB-0770), against the gear on NOW. A bolt swing's blow lands for nothing and rolls
		// nothing (HB-0630: the bolt is the damage). A shielded player (god mode, arrival grace, invulnerable), an
		// invulnerable creature and the leash evade decide before the hit roll: the funnel answers them as it always
		// has, with no roll, block, wear or Miss.
		const int mastery_id = melee_mastery_of(session);
		const bool refused = target_player != nullptr
		                         ? player_shields_blow(*target_player, &session, now)
		                         : refuses_harm(*target_npc) || strike_evaded(*target_npc, attacker_id);
		// HB-0857 E.6 / M6: refused by the untouchable ability alone, the attacker's chill / paralyze still lands
		const bool refused_by_untouchable = refused && target_player != nullptr && !player_shields_blow(*target_player, now);
		int damage = 0;
		if (!swing.bolt.has_value())
		{
			// E.11 step 2: the raw roll (with the day / night bonus), then the category percent against a creature
			damage = category_scaled_damage(combat_profile_of(session), target_npc,
			                                roll_swing_damage(session, swing.rolled_type, swing.output_scale));
			if (!refused)
			{
				const physical_blow blow{.raw_damage = damage,
				                         .critical = swing.rolled_type == attack_type_critical,
				                         .from_behind = blow_from_behind(session.entity, target)};
				const physical_outcome result =
					resolve_blow(player_attacker_profile(session, swing.rolled_type, mastery_id, false),
				                 target_player != nullptr ? combat_profile_of(*target_player).defender
				                                          : creature_defender_profile(*target_npc),
				                 blow,
				                 creature_block_ask{.creature = target_npc,
				                                    .attacker_id = attacker_id,
				                                    .delivery = damage_delivery::melee,
				                                    .now = now});
				if (result.result != blow_result::landed)
				{
					// A block met metal (the weapon wears); a dodge met air. Either way a miss trains +1.
					if (result.result == blow_result::blocked)
					{
						apply_weapon_wear(session);
					}
					note_blow_unharmed(target_player, target_npc, struck_by(session), result.result, now);
					broadcast_swing_without_harm(attacker_id, swing,
					                             result.result == blow_result::blocked ? net::swing_outcome::blocked
					                                                                   : net::swing_outcome::dodged);
					static_cast<void>(raise_mastery(session, mastery_id, mastery_units_attempt));
					statistics_note_strike(session, false, false);
					return;
				}
				damage = result.damage;
				// E.11 step 4: the half-health floor against a player (HB-0857 E.3)
				if (target_player != nullptr)
				{
					damage = half_health_strike_damage(session, *target_player, damage, now);
				}
			}
		}
		// Wear on both sides, outside apply_health_delta: metal met metal, which a spell must not inherit. A shielded
		// target (god mode HB-0724, arrival grace, invulnerable) takes no blow, so its armour takes no wear.
		if (target_player != nullptr && !refused)
		{
			apply_armor_wear(*target_player);
		}
		// HB-0840: the swing was made with the unbroken weapon, so its poison is read before the wear can break it
		const std::optional<worn_poison> swung_poison = combat_profile_of(session).poison;
		apply_weapon_wear(session); // plans/completed/shop-dialog.md phase 2a

		net::attack_event event;
		event.attacker_id = attacker_id;
		event.target_id = swing.target_id;
		event.attack_type = swing.attack_type;
		event.hit = net::attack_hit_pending; // the funnel announces it as this swing's resolution
		// The one health path (plans/partial/spells.md sect. 5).
		const health_outcome outcome =
			target_player != nullptr
				? apply_health_delta(*target_player, -damage, struck_by(session), &event, now, damage_delivery::melee)
				: apply_health_delta(*target_npc, -damage, struck_by(session), &event, now, damage_delivery::melee);
		// Gain 0 (HB-0490): an evade is a miss (+1); a landed blow +2.
		static_cast<void>(
			raise_mastery(session, mastery_id, outcome.evaded ? mastery_units_attempt : mastery_units_success));
		statistics_note_strike(session, !outcome.evaded, !outcome.evaded && swing.rolled_type == attack_type_critical);
		if (swing.bolt.has_value())
		{
			static_cast<void>(fire_pending_bolt(session, swing, now));
		}
		else if (!refused && !outcome.evaded && !outcome.killed)
		{
			// E.11 step 6, a landed, living blow: the ability status, the weapon's poison, then the wearer's break
			if (target_player != nullptr)
			{
				apply_ability_status(session, *target_player, now);
			}
			apply_weapon_poison(session, swung_poison, target_player, target_npc, now);
			if (target_player != nullptr)
			{
				apply_ability_weapon_break(session, *target_player, now);
			}
		}
		else if (refused_by_untouchable && !outcome.killed)
		{
			apply_ability_status(session, *target_player, now); // M6: 1999 applied it under the untouchable blow
		}
	}

	void world_runtime::apply_weapon_poison(const client_session& session, const std::optional<worn_poison>& poison,
	                                        client_session* target_player, npc* target_npc, double now)
	{
		constexpr int lowest_chance_draw = 1; // the chance draw is r in [1, 10000], a success at r <= proc_chance (F.9)
		constexpr int lowest_percent_draw = 1; // the resist draw is a d100, [1, 100]
		if (!poison.has_value() ||
		    m_roll.range(lowest_chance_draw, hb::shared::game::affix_roll_chance_scale) > poison->chance)
		{
			return;
		}
		const status_effect_definition* status = m_spells.status_of(poison->status_effect_id);
		if (status == nullptr)
		{
			return;
		}
		std::vector<active_status>& list = target_player != nullptr ? target_player->statuses : target_npc->statuses;
		const status_carrier carrier = target_player != nullptr ? carrier_of(*target_player) : carrier_of(*target_npc);
		const std::uint32_t victim_id = carrier.id;
		// G.5 (1999): an already-poisoned target takes no new poison, and resists one on d100 < its resistance
		const auto same_poison = [status](const active_status& live) { return live.status_effect_id == status->id; };
		if (std::ranges::any_of(list, same_poison))
		{
			return;
		}
		const int resistance = poison_resistance_of(target_player);
		if (m_roll.range(lowest_percent_draw, hb::shared::game::percent_whole) < resistance)
		{
			return;
		}
		// lifetime NULL (0 s) is no expiry; the level is the tick max, a tick rolls tick_min..level
		const int duration_ms = hb::shared::game::poison_duration_ms(poison->seconds); // wide, held inside an int
		const status_source source{.caster_id = session.entity.id()};
		if (!apply_status(carrier, list, *status, poison->tick_max, duration_ms, m_combat.weapon_poison_tick_ms, source,
		                  now, poison->tick_min))
		{
			return;
		}
		const auto landed = std::ranges::find_if(list, same_poison);
		if (landed != list.end())
		{
			landed->shake_pct = poison_shake_pct(resistance);
		}
		if (target_npc != nullptr)
		{
			wake_creature(*target_npc, now, scripts::wake_cause::status_landed);
		}
		broadcast_status_effects(victim_id, list, now);
	}

	int world_runtime::poison_resistance_of(const client_session* player) const
	{
		if (player == nullptr)
		{
			return 0; // a creature has no poison resistance today
		}
		// the mastery alone: gear reads as 0 because no item effect kind grants poison resistance yet
		const int mastery_id = mastery_for_gain(mastery_gain_type::poison);
		return mastery_id == no_mastery ? 0 : mastery_value(*player, mastery_id);
	}

	int world_runtime::poison_shake_pct(int resistance)
	{
		return std::max(poison_shake_floor_pct, resistance - poison_shake_offset_pct);
	}

	void world_runtime::land_creature_swing(npc& subject, const pending_swing& swing, double now)
	{
		namespace game = hb::shared::game;
		const std::uint32_t attacker_id = subject.entity.id();
		npc* target_npc = find_npc(swing.target_id);
		client_session* target_player = target_npc == nullptr ? find_session(swing.target_id) : nullptr;
		const bool target_here =
			target_npc != nullptr ? !target_npc->dead && target_npc->map_id == subject.map_id
			                      : target_player != nullptr && target_player->entered && !target_player->dead &&
			                            target_player->map_id == subject.map_id;
		const game::entity* target = target_npc != nullptr      ? static_cast<const game::entity*>(&target_npc->entity)
		                             : target_player != nullptr ? static_cast<const game::entity*>(&target_player->entity)
		                                                        : nullptr;
		const bool in_reach = target != nullptr &&
		                      game::chebyshev_distance(subject.entity.tile_x(), subject.entity.tile_y(), target->tile_x(),
		                                               target->tile_y()) <= swing.reach_tiles;
		if (subject.dead)
		{
			broadcast_swing_without_harm(attacker_id, swing, hb::shared::net::swing_outcome::cancelled);
			return;
		}
		if (!target_here || !in_reach)
		{
			broadcast_swing_without_harm(attacker_id, swing, hb::shared::net::swing_outcome::missed);
			return;
		}
		if (target_player != nullptr)
		{
			creature_attack(subject, *target_player, now, swing.attack_type, swing.adds_critical_bonus);
		}
		else
		{
			creature_attack_creature(subject, *target_npc, now, swing.attack_type, swing.adds_critical_bonus);
		}
	}

	void world_runtime::broadcast_swing_resolution(const hb::shared::net::swing_resolution& resolution)
	{
		namespace net = hb::shared::net;
		const std::array<std::uint8_t, net::swing_resolution_entry_size> bytes = resolution.encode();
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observes_combat(observer, resolution.attacker_id, resolution.target_id))
			{
				observer.conn.append_batch_entry(static_cast<std::uint16_t>(net::message_id::swing_resolutions), bytes,
				                                 net::max_swing_resolution_entries);
			}
		}
	}

	void world_runtime::broadcast_swing_without_harm(std::uint32_t attacker_id, const pending_swing& swing,
	                                                 hb::shared::net::swing_outcome outcome)
	{
		broadcast_swing_resolution(hb::shared::net::swing_resolution{
			.attacker_id = attacker_id, .target_id = swing.target_id, .outcome = outcome, .attack_type = swing.attack_type});
	}

	void world_runtime::announce_swing(const hb::shared::net::attack_event& swing, bool evaded, int damage, bool killed)
	{
		namespace net = hb::shared::net;
		if (swing.hit == net::attack_hit_pending)
		{
			broadcast_swing_resolution(net::swing_resolution{
				.attacker_id = swing.attacker_id,
				.target_id = swing.target_id,
				.outcome = evaded ? net::swing_outcome::evaded : net::swing_outcome::landed,
				.attack_type = swing.attack_type,
				.damage = evaded ? 0 : damage,
				.killed = static_cast<std::uint8_t>(!evaded && killed)});
			return;
		}
		net::attack_event event = swing;
		event.hit = evaded ? net::attack_hit_evaded : event.hit;
		event.damage = evaded ? 0 : damage;
		event.killed = static_cast<std::uint8_t>(!evaded && killed);
		broadcast_attack(event);
	}

	const hb::shared::net::inventory_item* world_runtime::on_attack_staff_of(const client_session& session) const
	{
		namespace game = hb::shared::game;
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			// A broken weapon swings bare-handed, so it casts nothing either.
			if (worn.location != location_equipped || (worn.max_durability > 0 && worn.current_durability == 0))
			{
				continue;
			}
			// Only the swung weapon casts: a ring or an amulet carrying the effect never does.
			const item_definition* def = m_items.definition_of(static_cast<int>(worn.item_id));
			if (def == nullptr || !game::is_melee_weapon_slot(static_cast<game::equip_position>(def->equip_position)))
			{
				continue;
			}
			const effect_definition* fired = m_items.effect_fired_on(*def, game::effect_trigger::on_attack);
			if (fired != nullptr && fired->kind == static_cast<int>(game::item_effect::cast_on_attack))
			{
				return &worn;
			}
		}
		return nullptr;
	}

	const effect_definition* world_runtime::on_attack_effect_of(const client_session& session) const
	{
		const hb::shared::net::inventory_item* staff = on_attack_staff_of(session);
		const item_definition* def = staff != nullptr ? m_items.definition_of(static_cast<int>(staff->item_id)) : nullptr;
		return def != nullptr ? m_items.effect_fired_on(*def, hb::shared::game::effect_trigger::on_attack) : nullptr;
	}

	const spell_definition* world_runtime::on_attack_spell_of(const client_session& session) const
	{
		namespace game = hb::shared::game;
		const effect_definition* effect = on_attack_effect_of(session);
		if (effect == nullptr)
		{
			return nullptr;
		}
		// The boot refuses an uncastable one (item_effects_resolve); a live content push could still race it.
		const spell_definition* spell = m_spells.definition_of(effect->spell_id);
		return spell != nullptr && spell->behaviour != static_cast<int>(game::spell_behaviour::unimplemented) ? spell
		                                                                                                    : nullptr;
	}

	int world_runtime::on_attack_bolt_mana(const client_session& session) const
	{
		const effect_definition* effect = on_attack_effect_of(session);
		return effect != nullptr ? mana_cost_after_worn_save(session, effect->mana_cost) : 0;
	}

	std::optional<world_runtime::on_attack_bolt> world_runtime::bolt_for_swing(
		client_session& session, bool peace_attack, client_session* target_player, npc* target_npc,
		const hb::shared::game::entity& target, bool safe_attack, bool force_held, double now)
	{
		const bool harmless =
			peace_attack || !damage_allowed_between(session, session.map_id, target.tile_x(), target.tile_y());
		return harmless ? std::nullopt
		                : choose_on_attack_bolt(session, target_player, target_npc, safe_attack, force_held, now);
	}

	bool world_runtime::bolt_gates_pass(client_session& session, const spell_definition& spell, int mana_cost,
	                                    const client_session* target_player, const npc* target_npc, bool safe_attack,
	                                    bool force_held, double now)
	{
		namespace game = hb::shared::game;
		if (cast_stat_gate(session, spell).has_value() || gates_of(session.statuses).blocks_cast ||
		    zone_refuses_cast_here(session, spell) || session.current_mp < mana_cost)
		{
			return false;
		}
		// The release's own target gates, at the struck target's tile, so the bolt is never chosen and then refused.
		const game::entity& target = target_player != nullptr ? static_cast<const game::entity&>(target_player->entity)
		                                                      : target_npc->entity;
		const bool entity_aimed = spell.target_kind == static_cast<int>(game::spell_target::entity);
		return !release_target_refusal(session, spell, target_player, target_npc, entity_aimed, target.tile_x(),
		                               target.tile_y(), safe_attack, force_held, now)
		            .has_value();
	}

	std::optional<world_runtime::on_attack_bolt> world_runtime::choose_on_attack_bolt(
		client_session& session, const client_session* target_player, const npc* target_npc, bool safe_attack,
		bool force_held, double now)
	{
		const spell_definition* spell = on_attack_spell_of(session);
		// One bolt per swing: handle_attack has landed the last swing (flush_pending_swing), so bolts never stack.
		if (spell == nullptr)
		{
			return std::nullopt;
		}
		// Priced once, here; paid when the bolt fires mid-swing (HB-0630).
		const int mana_cost = payable_mana(on_attack_bolt_mana(session));
		if (!bolt_gates_pass(session, *spell, mana_cost, target_player, target_npc, safe_attack, force_held, now))
		{
			return std::nullopt;
		}
		// PLACEHOLDER (untested while the chance is 100): the spell's own casting chance replaces the constant.
		// A certain cast draws no roll.
		if constexpr (on_attack_cast_chance_percent < spell_success_max_pct)
		{
			if (m_roll.range(1, spell_success_max_pct) > on_attack_cast_chance_percent)
			{
				return std::nullopt;
			}
		}
		return on_attack_bolt{.spell = spell, .mana_cost = mana_cost, .staff_row_id = on_attack_staff_of(session)->id};
	}

	double world_runtime::on_attack_bolt_delay_seconds(const spell_definition& spell, int reach_tiles,
	                                                    double swing_floor_seconds, int slow_pct, int haste_pct) const
	{
		const double full_swing_seconds = player_swing_seconds(no_swing_slow_pct, haste_pct);
		// HB-0775: a slow swing's extra is all wind-up, so both points move by the whole of it
		const double wind_up_extra = player_swing_seconds(slow_pct, haste_pct) - full_swing_seconds;
		// Due before the next swing can start, so every swing bolts (user, 2026-10-18).
		const double end_point =
			std::min(on_attack_bolt_swing_fraction * full_swing_seconds + wind_up_extra, swing_floor_seconds);
		const double impact_point =
			std::min(hb::shared::game::attack_impact_fraction * full_swing_seconds + wind_up_extra, end_point);
		const double travel = static_cast<double>(spell_travel_ms(spell, reach_tiles)) / units::milliseconds_per_second;
		return std::clamp(end_point - travel, impact_point, end_point);
	}

	bool world_runtime::fire_pending_bolt(client_session& session, const pending_swing& pending, double now)
	{
		namespace game = hb::shared::game;
		if (!pending.bolt.has_value())
		{
			return false;
		}
		const pending_bolt& bolt = *pending.bolt;
		// The wielder: alive, still swinging the same unbroken staff.
		const hb::shared::net::inventory_item* staff = on_attack_staff_of(session);
		const spell_definition* spell = m_spells.definition_of(bolt.spell_id);
		if (!session.entered || session.dead || staff == nullptr || staff->id != bolt.staff_row_id ||
		    spell == nullptr || on_attack_spell_of(session) != spell)
		{
			return false;
		}
		// The target: alive, on the wielder's map and still within the swing's reach.
		npc* target_npc = find_npc(pending.target_id);
		client_session* target_player = target_npc == nullptr ? find_session(pending.target_id) : nullptr;
		const bool target_alive = target_npc != nullptr ? !target_npc->dead && target_npc->map_id == session.map_id
		                          : target_player != nullptr
		                              ? target_player->entered && !target_player->dead && target_player->map_id == session.map_id
		                              : false;
		if (!target_alive)
		{
			return false;
		}
		const game::entity& target = target_npc != nullptr ? target_npc->entity
		                                                   : static_cast<const game::entity&>(target_player->entity);
		if (game::chebyshev_distance(session.entity.tile_x(), session.entity.tile_y(), target.tile_x(), target.tile_y()) >
		    pending.reach_tiles)
		{
			return false;
		}
		// The zone again: a target that stepped onto a no-damage pad is spared, as the swing would have spared it.
		if (!damage_allowed_between(session, session.map_id, target.tile_x(), target.tile_y()))
		{
			return false;
		}
		// Every cast gate again, the mana still there, under the safe mode and Ctrl the player holds NOW.
		const bool safe_attack = hb::shared::net::attack_modes_safe(session.last_attack_modes);
		const bool force_held = hb::shared::net::attack_modes_force(session.last_attack_modes);
		if (!bolt_gates_pass(session, *spell, bolt.mana_cost, target_player, target_npc, safe_attack, force_held, now))
		{
			return false;
		}
		fire_on_attack_cast(session, *spell, bolt.mana_cost, target, safe_attack, force_held, now);
		return true;
	}

	void world_runtime::fire_on_attack_cast(client_session& session, const spell_definition& spell, int mana_cost,
	                                        const hb::shared::game::entity& target, bool safe_attack, bool force_held,
	                                        double now)
	{
		// No arm is touched, no wind-up or cooldown; the mana priced at the choice is paid as a released cast pays.
		// The bolt deliberately skips hook_player_on_cast: it is the weapon's effect, not a cast the player made.
		if (mana_cost > 0)
		{
			spend_cast_mana(session, mana_cost); // a free bolt sends no vitals
		}
		const cast_caster caster =
			player_cast_caster(session, safe_attack, force_held, on_attack_cast_applies_worn_gear);
		schedule_spell_cast(caster, &session, spell, target.tile_x(), target.tile_y(), m_next_cast_id++,
		                    std::string_view(), now);
		log::debug("on-attack cast: player {} cast '{}' at target {}", session.entity.id(), spell.spell_name,
		           target.id());
	}

	int world_runtime::roll_swing_damage(client_session& session, std::uint8_t attack_type, double output_scale)
	{
		// The worn melee weapon's range replaces the bare-hand range (not additive); a ranged weapon is never one,
		// and a broken weapon swings as a bare hand (the rule build_combat_profile states).
		const item_definition* weapon_def = swung_melee_weapon(session);
		// HB-0840: a weapon_damage_bonus widens the weapon's range at both ends, and G.6's dice sides (Sharp, Ancient)
		// raise its max once per die; never the hand's
		const session_combat_profile& profile = combat_profile_of(session);
		const int full_strength = full_stats_of(session).strength;
		// A weapon rolls as 1999 dice and scales by 1 + full STR x str_damage_per_point (STR / 500; HB-0873). Bare
		// hands roll one die of STR / 12 sides with no multiplier (1999, Game.cpp:53441). Then the dash bonus; a
		// critical's bonus, the hit roll and every cut are the resolve's (HB-0770).
		int total = 0;
		if (weapon_def != nullptr)
		{
			const hb::shared::game::affix_damage_range range = hb::shared::game::affixed_damage_range(
				weapon_def->damage_min, weapon_def->damage_max, profile.weapon_damage_bonus,
				profile.weapon_dice_sides, weapon_def->damage_dice);
			const int dice_roll = hb::shared::game::roll_damage_dice(
				m_roll, hb::shared::game::make_damage_dice_shape(range.min, range.max, weapon_def->damage_dice));
			total = static_cast<int>(std::lround(
				dice_roll * hb::shared::game::melee_str_multiplier(full_strength, m_combat.str_damage_per_point)));
		}
		else
		{
			total = hb::shared::game::roll_hand_damage(m_roll, full_strength, m_combat.hand_str_per_damage_side,
			                                           m_combat.hand_damage_floor);
		}
		if (attack_type == attack_type_dash)
		{
			total += m_combat.dash_flat_bonus;
		}
		// HB-0860 E.8: a day or night weapon adds its flat damage in its phase of the sky clock, before the scale
		total += day_night_damage_bonus(profile);
		// Berserk scales the raw total, the dash bonus included, before the resolve - a boon, not armour-piercing.
		return scale_damage_output(total, output_scale);
	}

	void world_runtime::loose_arrow(client_session& session, const item_definition& bow,
	                                hb::shared::net::inventory_item* ammo, std::uint32_t target_id, int dx, int dy,
	                                std::uint8_t attack_type, double output_scale, double now)
	{
		// A critical shot stands in for the arrow: no arrowhead roll and nothing consumed. find_ammo_stack only
		// returns a stack with a definition, so a normal shot's arrow is always known here.
		const item_definition* arrow =
			ammo != nullptr ? m_items.definition_of(static_cast<int>(ammo->item_id)) : nullptr;
		pending_arrow flight;
		flight.attacker_id = session.entity.id();
		flight.target_id = target_id;
		flight.map_id = session.map_id;
		flight.mastery_id = bow.mastery_id;
		flight.attack_type = attack_type;
		flight.raw_damage = roll_shot_damage(bow, arrow, dx, dy, full_stats_of(session).agility, output_scale,
		                                     combat_profile_of(session).weapon_damage_bonus,
		                                     combat_profile_of(session).weapon_dice_sides,
		                                     day_night_damage_bonus(combat_profile_of(session)));
		flight.shooter_facing = session.entity.facing();
		flight.impact_at_seconds =
			now + hb::shared::game::arrow_impact_delay_ms(hasted_swing_ms(swing_haste_pct_of(session)), dx, dy) /
			          units::milliseconds_per_second;
		m_pending_arrows.push_back(flight);
		if (ammo != nullptr)
		{
			consume_ammo_unit(session, *ammo);
		}
		apply_bow_shot_wear(session); // HB-0779: a bow wears once per combat.durability.bow_shots_per_wear shots
	}

	int world_runtime::roll_shot_damage(const item_definition& bow, const item_definition* arrow, int dx, int dy,
	                                    int full_agility, double output_scale, int damage_bonus, int dice_sides,
	                                    int flat_bonus)
	{
		namespace game = hb::shared::game;

		// The bow's roll falls off with the distance at the click, the arrowhead's does not. AGI scales the shot (user,
		// 2026-10-29, HB-0775: "Agility should increase dodge, and bow damage"; it replaces 2026-10-06's "no stat
		// scales a shot"), as STR scales a swing. The hit roll and a critical's bonus are the resolve's (HB-0770).
		const double distance = game::ranged_distance_tiles(dx, dy);
		const double falloff = game::ranged_falloff(distance, m_combat.ranged.max_range_tiles,
		                                            m_combat.ranged.min_damage_pct, m_combat.ranged.falloff_exponent);
		const hb::shared::game::affix_damage_range bow_range =
			hb::shared::game::affixed_damage_range(bow.damage_min, bow.damage_max, damage_bonus, dice_sides,
			                                       bow.damage_dice);
		const int bow_roll = hb::shared::game::roll_damage_dice(
			m_roll, hb::shared::game::make_damage_dice_shape(bow_range.min, bow_range.max, bow.damage_dice));
		const int arrow_roll = arrow != nullptr ? m_roll.range(arrow->damage_min, arrow->damage_max) : 0;
		const int raw = ranged_raw_damage(bow_roll, arrow_roll, falloff);
		// +0% at the base floor to +agi_damage_bonus_max at the cap, after the falloff and before Berserk
		const double agi_frac = stat_ramp(full_agility) * m_combat.agi_damage_bonus_max;
		const int agile = static_cast<int>(std::lround(raw * (1.0 + agi_frac))) + flat_bonus;
		return scale_damage_output(agile, output_scale); // Berserk, before the target's armour
	}

	void world_runtime::resolve_pending_arrows(double now)
	{
		if (m_pending_arrows.empty())
		{
			return;
		}
		// Taken out before landing: a landing kills and saves, and nothing it reaches may see a half-walked list.
		std::vector<pending_arrow> due;
		std::erase_if(m_pending_arrows, [&due, now](const pending_arrow& arrow)
		{
			if (arrow.impact_at_seconds > now)
			{
				return false;
			}
			due.push_back(arrow);
			return true;
		});
		for (const pending_arrow& arrow : due)
		{
			land_arrow(arrow, now);
		}
	}

	bool world_runtime::damage_allowed_between(const client_session& attacker, std::int64_t target_map_id,
	                                           int target_x, int target_y) const
	{
		if (!m_maps.damage_allowed(attacker.map_id) || !m_maps.damage_allowed(target_map_id))
		{
			return false;
		}
		const hb::shared::game::map_data* attacker_map = m_maps.map_of(attacker.map_id);
		const hb::shared::game::map_data* target_map = m_maps.map_of(target_map_id);
		const bool attacker_on_pad =
			attacker_map != nullptr && hb::shared::game::is_no_damage_tile(*attacker_map, attacker.entity.tile_x(), attacker.entity.tile_y());
		const bool target_on_pad = target_map != nullptr && hb::shared::game::is_no_damage_tile(*target_map, target_x, target_y);
		return !attacker_on_pad && !target_on_pad;
	}

	void world_runtime::land_arrow(const pending_arrow& arrow, double now)
	{
		namespace game = hb::shared::game;
		// The target wherever it now stands (a fake homing: no range re-check); gone, dead or off the shot's map
		// and the arrow is wasted, with nothing sent.
		npc* target_npc = find_npc(arrow.target_id);
		client_session* target_player = target_npc == nullptr ? find_session(arrow.target_id) : nullptr;
		const bool npc_alive = target_npc != nullptr && !target_npc->dead && target_npc->map_id == arrow.map_id;
		const bool player_alive = target_player != nullptr && target_player->entered && !target_player->dead &&
		                          target_player->map_id == arrow.map_id;
		if (!npc_alive && !player_alive)
		{
			log::debug("arrow from {} at {} wasted: the target is gone, dead or off the map", arrow.attacker_id,
			           arrow.target_id);
			return;
		}
		// A shooter who logged out meanwhile wastes the arrow, as a cast's gone caster does: a null source cannot
		// be branded, so disconnecting must not make a PvP kill free.
		client_session* shooter = find_session(arrow.attacker_id);
		if (shooter == nullptr || !shooter->entered)
		{
			log::debug("arrow from {} at {} wasted: the shooter is gone", arrow.attacker_id, arrow.target_id);
			return;
		}
		const game::entity& target_entity =
			player_alive ? static_cast<const game::entity&>(target_player->entity) : target_npc->entity;
		// The click's zone gate again, where both stand now: a target that stepped onto a no-damage pad is spared.
		if (!damage_allowed_between(*shooter, arrow.map_id, target_entity.tile_x(), target_entity.tile_y()))
		{
			log::debug("arrow from {} at {} wasted: a no-damage zone at impact", arrow.attacker_id, arrow.target_id);
			return;
		}
		// HB-0638: an invulnerable creature is no target; the arrow is wasted, nothing woken or sent.
		if (npc_alive && refuses_harm(*target_npc))
		{
			return;
		}
		const health_source source = struck_by(*shooter);

		hb::shared::net::ranged_impact impact;
		impact.attacker_id = arrow.attacker_id;
		impact.target_id = arrow.target_id;
		impact.attack_type = arrow.attack_type;
		// A creature heading back after a leash pull evades a blow from outside its leash, as a swing would; the
		// arrow still wakes it, as any blow does.
		if (npc_alive)
		{
			wake_creature(*target_npc, now, scripts::wake_cause::struck);
		}
		if (npc_alive && strike_evaded(*target_npc, arrow.attacker_id))
		{
			impact.hit = hb::shared::net::attack_hit_evaded;
			broadcast_ranged_impact(impact);
			static_cast<void>(raise_mastery(*shooter, arrow.mastery_id, mastery_units_attempt)); // gain 0: a miss
			statistics_note_strike(*shooter, false, false);
			return;
		}
		// The physical resolve (HB-0770) against the gear as it stands when the arrow arrives; a shielded player (god
		// mode HB-0724, arrival grace, invulnerable) decides before the hit roll, as the funnel answers it. The arrow
		// is spent whatever the outcome.
		// HB-0862 E.9: the category percent against the creature the arrow reaches, on the raw shot
		const int raw_damage =
			category_scaled_damage(combat_profile_of(*shooter), player_alive ? nullptr : target_npc, arrow.raw_damage);
		int landed = raw_damage;
		const bool refused = player_alive && player_shields_blow(*target_player, shooter, now);
		// HB-0857 M6: refused by the untouchable ability alone, the shooter's chill / paralyze still lands
		const bool refused_by_untouchable = refused && !player_shields_blow(*target_player, now);
		if (!refused)
		{
			const physical_blow blow{.raw_damage = raw_damage,
			                         .critical = arrow.attack_type == attack_type_critical,
			                         .from_behind = arrow.shooter_facing == target_entity.facing()};
			const physical_outcome result = resolve_blow(
				player_attacker_profile(*shooter, arrow.attack_type, arrow.mastery_id, true),
				player_alive ? combat_profile_of(*target_player).defender : creature_defender_profile(*target_npc),
				blow,
				creature_block_ask{.creature = player_alive ? nullptr : target_npc,
				                   .attacker_id = arrow.attacker_id,
				                   .delivery = damage_delivery::arrow,
				                   .now = now});
			if (result.result != blow_result::landed)
			{
				note_blow_unharmed(player_alive ? target_player : nullptr, player_alive ? nullptr : target_npc, source,
				                   result.result, now);
				impact.hit = result.result == blow_result::blocked ? hb::shared::net::attack_hit_blocked
				                                                   : hb::shared::net::attack_hit_dodged;
				broadcast_ranged_impact(impact);
				static_cast<void>(raise_mastery(*shooter, arrow.mastery_id, mastery_units_attempt)); // a miss
				statistics_note_strike(*shooter, false, false);
				return;
			}
			landed = result.damage;
		}
		// Then the target's protection on {arrow, physical} with no floor (Arrow Protection), so a full ward leaves
		// nothing; the number shown is what the funnel let through (an arriving player's grace shows 0).
		const std::vector<active_status>& wards = player_alive ? target_player->statuses : target_npc->statuses;
		landed = protection_scaled_damage(
			landed, catalog_protection_scale(m_spells, wards, hb::shared::game::ranged_pass_aspects()));
		// A full ward is a refusal for the floor, the status and the break: only a shot that still carries damage counts
		const bool got_through = !refused && landed > 0;
		// E.11 step 4: the half-health floor against a player, on a shot that got through (HB-0857 E.3)
		if (player_alive && got_through)
		{
			landed = half_health_strike_damage(*shooter, *target_player, landed, now);
		}
		health_outcome outcome;
		if (player_alive)
		{
			if (!refused)
			{
				apply_armor_wear(*target_player); // a shielded target takes no blow, so no wear
			}
			outcome = apply_health_delta(*target_player, -landed, source, nullptr, now, damage_delivery::arrow);
		}
		else
		{
			outcome = apply_health_delta(*target_npc, -landed, source, nullptr, now, damage_delivery::arrow);
		}
		// After the health path, as a spell's hit is: the number and, for a creature, its death.
		impact.hit = hb::shared::net::attack_hit_landed;
		impact.damage = outcome.damage;
		impact.killed = outcome.killed ? 1 : 0;
		broadcast_ranged_impact(impact);
		// E.11 step 6 on a landed, living shot at a player: the ability status, then the wearer's break (a shot carries
		// no weapon poison); an untouchable refusal still takes the status (M6)
		if (player_alive && !outcome.killed && (got_through || refused_by_untouchable))
		{
			apply_ability_status(*shooter, *target_player, now);
		}
		if (player_alive && got_through && !outcome.killed)
		{
			apply_ability_weapon_break(*shooter, *target_player, now);
		}
		static_cast<void>(raise_mastery(*shooter, arrow.mastery_id, mastery_units_success)); // gain 0: a hit
		statistics_note_strike(*shooter, true, arrow.attack_type == attack_type_critical);
	}

	int world_runtime::ranged_raw_damage(int bow_roll, int arrow_roll, double falloff)
	{
		return static_cast<int>(std::lround(static_cast<double>(bow_roll) * falloff)) + arrow_roll;
	}

	const item_definition* world_runtime::equipped_ranged_weapon(const client_session& session) const
	{
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			if (worn.location != location_equipped)
			{
				continue;
			}
			// A broken bow is no bow: it is auto-unequipped as it breaks, so this only guards the rule.
			if (worn.max_durability > 0 && worn.current_durability == 0)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(worn.item_id));
			if (def != nullptr && hb::shared::game::is_ranged_weapon(def->item_type, def->ammo_sub_type))
			{
				return def;
			}
		}
		return nullptr;
	}

	hb::shared::net::inventory_item* world_runtime::find_ammo_stack(client_session& session, int weapon_ammo_sub_type)
	{
		// Any ammunition of the weapon's sub-type serves; of several stacks the lowest row id goes first (HB-0464), so
		// the choice never depends on the bag's in-memory order.
		hb::shared::net::inventory_item* chosen = nullptr;
		for (hb::shared::net::inventory_item& held : session.inventory)
		{
			if (held.location != location_inventory || held.quantity == 0)
			{
				continue;
			}
			const item_definition* def = m_items.definition_of(static_cast<int>(held.item_id));
			if (def != nullptr &&
			    hb::shared::game::is_ammunition_for(def->item_type, def->item_sub_type, weapon_ammo_sub_type) &&
			    (chosen == nullptr || held.id < chosen->id))
			{
				chosen = &held;
			}
		}
		return chosen;
	}

	bool world_runtime::item_serves_faction(const client_session& session, const item_definition& def)
	{
		return hb::shared::game::faction_can_use(def.faction_restriction,
		                                         static_cast<int>(session.entity.get_faction()));
	}

	bool world_runtime::item_may_leave(const item_definition& def, const hb::shared::net::inventory_item& instance)
	{
		// Trade, warehouse and mail will ask this too when they exist. Selling stays allowed (user, HB-0502).
		namespace game = hb::shared::game;
		const bool bound_by_type = def.bind_type == static_cast<int>(game::item_bind::soulbound_on_pickup) ||
		                           def.bind_type == static_cast<int>(game::item_bind::account_bound);
		// No GM bypass (HB-0511): a bound item stays until the GM unbind command (HB-0505) clears it.
		return !bound_by_type && instance.is_soulbound == 0;
	}

	bool world_runtime::item_may_obtain(const client_session& session, const item_definition& def)
	{
		if (session.gm_mode || !def.is_unique)
		{
			return true;
		}
		return std::ranges::none_of(session.inventory, [&def](const hb::shared::net::inventory_item& held)
		                            { return static_cast<int>(held.item_id) == def.id; });
	}

	bool world_runtime::item_may_wear_another(const client_session& session, const item_definition& def)
	{
		if (session.gm_mode || def.unique_equipped_limit <= 0)
		{
			return true;
		}
		const auto worn = std::ranges::count_if(session.inventory, [&def](const hb::shared::net::inventory_item& held)
		                                        { return held.location == location_equipped &&
		                                                 static_cast<int>(held.item_id) == def.id; });
		return worn < def.unique_equipped_limit;
	}

	worn_set_bonuses world_runtime::worn_set_bonus(const client_session& session) const
	{
		std::vector<int> worn_item_ids;
		for (const hb::shared::net::inventory_item& worn : session.inventory)
		{
			if (worn.location == location_equipped)
			{
				worn_item_ids.push_back(static_cast<int>(worn.item_id));
			}
		}
		return item_service::complete_set_bonuses(m_items.sets(), worn_item_ids);
	}

	void world_runtime::consume_ammo_unit(client_session& session, hb::shared::net::inventory_item& stack)
	{
		// One write per shot, queued write-behind (never on the tick), as a potion's use is.
		const std::uint64_t row_id = stack.id; // copied first: the erase below invalidates `stack`
		const std::int64_t stamped = unix_time::to_db(unix_time::now_unix_seconds());
		write_unit unit = atomic_unit(unit_ammo_spent);
		if (!session.item_affixes.contains(row_id))
		{
			ledger_burn(unit, bag_of(session.character_id), static_cast<int>(stack.item_id), 1, ledger_sink::ammo); // HB-0887
		}
		if (stack.quantity > 1)
		{
			stack.quantity = static_cast<std::uint32_t>(stack.quantity - 1);
			unit.ops.push_back(item_row_update(row_id, {{"quantity", static_cast<std::int64_t>(stack.quantity)},
			                                          {"last_updated", stamped}}));
		}
		else
		{
			unit.ops.push_back(item_row_remove(row_id));
			erase_inventory_item(session, row_id);
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		send_inventory_snapshot(session);
	}

	double world_runtime::creature_swing_rest_seconds(int attack_delay_ms, int variance_ms, double min_rest_seconds,
	                                                  int tick_ms, double speed_scale)
	{
		return action_beat_seconds(attack_delay_ms, variance_ms, min_rest_seconds, tick_ms) * speed_scale;
	}

	void world_runtime::charge_attack_cadence(npc& subject, double now)
	{
		// Cadence: a slowing status stretches it exactly as it stretches a player's floors.
		const int variance_ms = m_roll.range(0, m_creature_tuning.attack_variance_ms);
		subject.next_attack_time =
			now + creature_swing_rest_seconds(subject.attack_delay_ms + subject.action_jitter_ms, variance_ms,
			                                  m_creature_tuning.attack_min_seconds, action_tick_ms_of(subject),
			                                  gates_of(subject.statuses).speed_scale);
	}

	void world_runtime::begin_creature_swing(npc& subject, const hb::shared::game::entity& victim, double now)
	{
		namespace game = hb::shared::game;

		charge_attack_cadence(subject, now);
		// One action per beat (HB-0394): the swing's beat holds the next step back too.
		if (subject.move_delay_ms > 0)
		{
			subject.swing_beat_until = subject.next_attack_time;
		}
		subject.chase_progress_time = std::max(subject.chase_progress_time, now); // a strike attempted is progress
		// face the victim so the swing reads correctly on observers
		const game::direction face = game::direction_from_delta(victim.tile_x() - subject.entity.tile_x(),
		                                                        victim.tile_y() - subject.entity.tile_y());
		subject.entity.set_direction(static_cast<std::uint8_t>(face));
	}

	int world_runtime::scaled_creature_damage(int rolled, double damage_factor)
	{
		return static_cast<int>(std::lround(static_cast<double>(rolled) * damage_factor));
	}

	int world_runtime::roll_creature_damage(const npc& subject)
	{
		return scaled_creature_damage(m_roll.range(subject.damage_min, subject.damage_max),
		                              m_creature_tuning.damage_factor);
	}

	int world_runtime::creature_outgoing_damage(const npc& subject)
	{
		namespace game = hb::shared::game;
		// The template roll scaled like every melee site ({melee, physical}); the resolve cuts it (HB-0770). A creature
		// critical adds no damage (user, 2026-10-28: any bonus comes through its script).
		return scale_damage_output(roll_creature_damage(subject),
		                           catalog_damage_output_scale(m_spells, subject.statuses, game::melee_pass_aspects()));
	}

	int world_runtime::attacker_damage_buff(const health_source& source, scripts::victim_kind victim,
	                                        std::uint32_t victim_id, int damage, damage_delivery delivery,
	                                        bool critical, double now)
	{
		// Looked up by id, so a field or a status tick of a caster still online (or a creature still alive) is
		// counted too. Self-harm is no attack.
		if (source.id == 0 || source.id == victim_id)
		{
			return damage;
		}
		const int base_damage = damage;
		if (source.player != nullptr || m_scripts.has_listener<scripts::hook_player_on_attack>())
		{
			client_session* attacker = source.player != nullptr ? source.player : find_session(source.id);
			if (attacker != nullptr)
			{
				static_cast<void>(fire_hook<scripts::hook_player_on_attack>(
					*attacker, now,
					[&](const scripts::hook_context& context)
					{
						return scripts::hook_player_on_attack{.context = context,
						                                      .player_id = attacker->entity.id(),
						                                      .victim = victim,
						                                      .victim_id = victim_id,
						                                      .delivery = delivery_kind_of(delivery),
						                                      .base_damage = base_damage,
						                                      .damage = damage};
					}));
				return std::max(0, damage);
			}
		}
		// A creature's harm, every delivery (Q4, HB-0405), as a player's: user 2026-10-07 via the PM.
		if (const npc* attacker = source.player == nullptr ? find_npc(source.id) : nullptr; attacker != nullptr)
		{
			static_cast<void>(fire_hook<scripts::hook_creature_on_attack>(
				*attacker, now,
				[&](const scripts::hook_context& context)
				{
					return scripts::hook_creature_on_attack{.context = context,
					                                        .victim = victim,
					                                        .victim_id = victim_id,
					                                        .delivery = delivery_kind_of(delivery),
					                                        .critical = critical,
					                                        .base_damage = base_damage,
					                                        .damage = damage};
				}));
		}
		return std::max(0, damage);
	}

	void world_runtime::note_creature_attack_landed(const health_source& source, scripts::victim_kind victim,
	                                                std::uint32_t victim_id, damage_delivery delivery, int damage,
	                                                bool killed, double now)
	{
		if (source.player != nullptr || source.id == 0 || source.id == victim_id)
		{
			return;
		}
		const npc* attacker = find_npc(source.id);
		if (attacker == nullptr)
		{
			return;
		}
		static_cast<void>(fire_hook<scripts::hook_creature_after_attack>(
			*attacker, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_after_attack{.context = context,
				                                           .victim = victim,
				                                           .victim_id = victim_id,
				                                           .delivery = delivery_kind_of(delivery),
				                                           .damage = damage,
				                                           .killed = killed};
			}));
	}

	int world_runtime::scripted_damage(client_session& victim, const health_source& source, int damage,
	                                   damage_delivery delivery, bool critical, double now)
	{
		int amount = attacker_damage_buff(source, scripts::victim_kind::player, victim.entity.id(), damage, delivery,
		                                  critical, now);
		const int base_damage = amount;
		static_cast<void>(fire_hook<scripts::hook_player_on_hit>(
			victim, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_player_on_hit{.context = context,
				                                   .player_id = victim.entity.id(),
				                                   .attacker_id = source.id,
				                                   .delivery = delivery_kind_of(delivery),
				                                   .hp_before = victim.current_hp,
				                                   .base_damage = base_damage,
				                                   .damage = amount};
			}));
		return std::max(0, amount);
	}

	int world_runtime::scripted_damage(const npc& victim, const health_source& source, int damage,
	                                   damage_delivery delivery, bool critical, double now)
	{
		int amount = attacker_damage_buff(source, scripts::victim_kind::creature, victim.entity.id(), damage, delivery,
		                                  critical, now);
		const int base_damage = amount;
		static_cast<void>(fire_hook<scripts::hook_creature_on_hit>(
			victim, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_on_hit{.context = context,
				                                     .attacker_id = source.id,
				                                     .delivery = delivery_kind_of(delivery),
				                                     .hp_before = victim.current_hp,
				                                     .base_damage = base_damage,
				                                     .damage = amount};
			}));
		return std::max(0, amount);
	}

	void world_runtime::credit_creature_kill(client_session& killer, const npc& victim, std::uint64_t award,
	                                         double now)
	{
		const std::uint32_t killer_id = killer.entity.id();
		// the kill statistics are counted by the damage funnel's kill block for every player kill (HB-0880)
		std::uint64_t experience = award;
		static_cast<void>(fire_hook<scripts::hook_creature_on_death>(
			victim, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_on_death{
					.context = context, .killer_id = killer_id, .base_experience = award, .experience = experience};
			}));
		if (experience > 0)
		{
			grant_experience(killer, experience, experience_source::creature_kill);
		}
		const std::uint32_t killed_id = victim.entity.id();
		const int killed_type_id = victim.creature_id;
		static_cast<void>(fire_hook<scripts::hook_player_after_kill>(
			killer, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_player_after_kill{.context = context,
				                                       .player_id = killer_id,
				                                       .killed_creature_id = killed_id,
				                                       .killed_creature_type_id = killed_type_id};
			}));
	}

	void world_runtime::cast_death_spell(npc& subject, std::uint32_t killer_id, double now)
	{
		std::int32_t spell_id = 0;
		scripts::spell_hits hits = scripts::spell_hits::enemies_only;
		static_cast<void>(fire_hook<scripts::hook_creature_before_death>(
			subject, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_creature_before_death{
					.context = context, .killer_id = killer_id, .death_spell_id = spell_id, .death_spell_hits = hits};
			}));
		if (spell_id == 0)
		{
			return;
		}
		const spell_definition* spell = m_spells.definition_of(spell_id);
		const std::optional<scripts::cast_refusal> refused =
			spell != nullptr ? try_creature_cast(subject, *spell, subject.entity.tile_x(), subject.entity.tile_y(),
			                                     cast_rule_of(hits), now, creature_cast_swing{})
			                 : std::optional<scripts::cast_refusal>(scripts::cast_refusal::unknown_spell);
		if (refused.has_value())
		{
			refuse_creature_cast(subject, spell_id, *refused, scripts::hook_id::creature_before_death, now);
		}
	}

	hb::shared::net::attack_event world_runtime::creature_swing_event(const npc& subject, std::uint32_t target_id,
	                                                                 std::uint8_t attack_type)
	{
		hb::shared::net::attack_event event;
		event.attacker_id = subject.entity.id();
		event.target_id = target_id;
		event.attack_type = attack_type;
		event.hit = hb::shared::net::attack_hit_pending; // HB-0637: the harm follows as a swing resolution
		return event;
	}

	void world_runtime::creature_attack(npc& subject, client_session& target, double now, std::uint8_t attack_type,
	                                    bool adds_critical_bonus)
	{
		// A target that started loading a map mid-swing (HB-0151) or went into god mode (HB-0724): no blow, no armour
		// wear.
		if (shuns_creatures(target, now))
		{
			broadcast_swing_resolution(hb::shared::net::swing_resolution{.attacker_id = subject.entity.id(),
			                                                             .target_id = target.entity.id(),
			                                                             .outcome = hb::shared::net::swing_outcome::missed,
			                                                             .attack_type = attack_type});
			return;
		}

		// The physical resolve (HB-0770): a creature critical adds no damage, only its hit ratio bonus. An
		// invulnerable target (HB-0568) decides before the hit roll: the funnel lands it as nothing.
		int damage = creature_outgoing_damage(subject);
		const bool refused = player_shields_blow(target, now);
		if (!refused)
		{
			const physical_blow blow{.raw_damage = damage, .from_behind = blow_from_behind(subject.entity, target.entity)};
			const physical_outcome result = resolve_blow(
				creature_attacker_profile(subject, attack_type, adds_critical_bonus), combat_profile_of(target).defender,
				blow, creature_block_ask{}); // a player blocks with the shield its profile carries
			if (result.result != blow_result::landed)
			{
				note_blow_unharmed(&target, nullptr, struck_by(subject), result.result, now);
				broadcast_creature_blow_unharmed(subject, target.entity.id(), attack_type, result.result);
				return;
			}
			damage = result.damage;
			apply_armor_wear(target); // outside the health path, as in handle_attack
		}

		// creature_on_attack runs in the funnel (HB-0405), as for every other delivery
		const hb::shared::net::attack_event event = creature_swing_event(subject, target.entity.id(), attack_type);
		apply_health_delta(target, -damage, struck_by(subject), &event, now, damage_delivery::melee);
	}

	void world_runtime::creature_attack_creature(npc& subject, npc& victim, double now, std::uint8_t attack_type,
	                                             bool adds_critical_bonus)
	{
		int damage = creature_outgoing_damage(subject);
		// An invulnerable victim and the leash evade decide before the hit roll; the funnel answers them.
		if (!refuses_harm(victim) && !strike_evaded(victim, subject.entity.id()))
		{
			const physical_blow blow{.raw_damage = damage, .from_behind = blow_from_behind(subject.entity, victim.entity)};
			const physical_outcome result =
				resolve_blow(creature_attacker_profile(subject, attack_type, adds_critical_bonus),
			                 creature_defender_profile(victim), blow,
			                 creature_block_ask{.creature = &victim,
			                                    .attacker_id = subject.entity.id(),
			                                    .delivery = damage_delivery::melee,
			                                    .now = now});
			if (result.result != blow_result::landed)
			{
				note_blow_unharmed(nullptr, &victim, struck_by(subject), result.result, now);
				broadcast_creature_blow_unharmed(subject, victim.entity.id(), attack_type, result.result);
				return;
			}
			damage = result.damage;
		}
		const hb::shared::net::attack_event event = creature_swing_event(subject, victim.entity.id(), attack_type);
		// the victim retaliates in there
		apply_health_delta(victim, -damage, struck_by(subject), &event, now, damage_delivery::melee);
	}

	void world_runtime::broadcast_creature_blow_unharmed(const npc& subject, std::uint32_t target_id,
	                                                     std::uint8_t attack_type, blow_result result)
	{
		namespace net = hb::shared::net;
		broadcast_swing_resolution(net::swing_resolution{
			.attacker_id = subject.entity.id(),
			.target_id = target_id,
			.outcome = result == blow_result::blocked ? net::swing_outcome::blocked : net::swing_outcome::dodged,
			.attack_type = attack_type});
	}

	void world_runtime::creature_strike(npc& subject, const creature_victim& victim, double now, int reach_tiles,
	                                    std::uint8_t attack_type, bool adds_critical_bonus)
	{
		// The last swing lands first, so none is dropped, before this victim is judged: it may have killed it.
		flush_pending_swing(subject.entity.id(), now);
		using entity_view = const hb::shared::game::entity*;
		const entity_view target = victim.player != nullptr     ? static_cast<entity_view>(&victim.player->entity)
		                           : victim.creature != nullptr ? static_cast<entity_view>(&victim.creature->entity)
		                                                        : nullptr;
		const bool victim_dead = victim.player != nullptr ? victim.player->dead
		                         : victim.creature != nullptr ? victim.creature->dead
		                                                      : true;
		if (target == nullptr || victim_dead)
		{
			return;
		}
		// A target still loading the map (HB-0151) or in god mode (HB-0724) is not swung at: no swing, no cadence; the
		// next decision drops it.
		if (victim.player != nullptr && shuns_creatures(*victim.player, now))
		{
			return;
		}
		// HB-0767: the health funnel already lands 0 on a no-damage map; this only saves the swing (animation,
		// cadence, pending swing) a creature would spend on a target it cannot hurt.
		if (victim.player != nullptr && !m_maps.damage_allowed(victim.player->map_id))
		{
			return;
		}
		// Cadence and facing, the same for either kind of victim.
		begin_creature_swing(subject, *target, now);
		broadcast_attack(creature_swing_event(subject, target->id(), attack_type));
		pending_swing swing;
		swing.target_id = target->id();
		swing.attack_type = attack_type;
		swing.adds_critical_bonus = adds_critical_bonus;
		swing.reach_tiles = reach_tiles;
		swing.resolve_at_seconds = now + creature_impact_delay_seconds(subject, now);
		m_pending_swings.insert_or_assign(subject.entity.id(), swing);
	}

	void world_runtime::broadcast_attack(const hb::shared::net::attack_event& event)
	{
		broadcast_to_combatants(event.serialize(), event.attacker_id, event.target_id);
	}

	void world_runtime::broadcast_ranged_impact(const hb::shared::net::ranged_impact& impact)
	{
		broadcast_to_combatants(impact.serialize(), impact.attacker_id, impact.target_id);
	}

	void world_runtime::broadcast_to_combatants(const hb::shared::net::message& packed, std::uint32_t attacker_id,
	                                            std::uint32_t target_id)
	{
		// The union of two streamed sets, not a geometric test, so no observer hears of an attacker it never saw.
		for (client_session& observer : m_clients)
		{
			if (observer.entered && observes_combat(observer, attacker_id, target_id))
			{
				observer.conn.queue_message(packed);
			}
		}
	}

	bool world_runtime::observes_combat(const client_session& observer, std::uint32_t attacker_id,
	                                    std::uint32_t target_id)
	{
		// Participants by identity (not in their own known_ids); attacker 0 reaches the target's observers.
		const std::uint32_t self = observer.entity.id();
		return self == attacker_id || self == target_id || known_contains(observer.known_ids, attacker_id) ||
		       known_contains(observer.known_ids, target_id);
	}

	void world_runtime::kill_creature(npc& subject, double now, std::uint32_t killer_id)
	{
		if (!subject.dead)
		{
			cast_death_spell(subject, killer_id, now); // creature_before_death, before it is marked dead (HB-0395)
		}
		lay_creature_dead(subject, now);
	}

	void world_runtime::lay_creature_dead(npc& subject, double now)
	{
		// Stop the AI and pose it dying; the corpse stays streamed until reap_dead_creatures retires it.
		// Off the awake list and onto the corpses'; its spawn is one short from now, not from the reaping.
		if (!subject.dead)
		{
			m_activity.mark_dead(subject);
			count_alive(subject, -1);
		}
		subject.dead = true;
		sync_tile(subject); // a corpse holds no tile
		subject.dead_since = now;
		subject.target_id = 0;
		subject.leash_pulled = false;
		subject.ignored_target_id = 0;
		subject.ignore_ends_at_home = false;
		subject.evade_logged_ids.clear();
		subject.cast_cooldowns.clear(); // its cast cooldowns die with it (HB-0404)
		subject.state = npc::ai_state::wander;
		subject.path.clear();
		subject.path_index = 0;
		subject.moving_streamed = false;
		subject.entity.start_action(hb::shared::game::creature_action::dying);
		cancel_pending_swing(subject.entity.id()); // a corpse lands no blow (HB-0637)
		// Statuses die with it, except those flagged persists_through_death (spells.md 4.79) - the same shed
		// kill_player makes. Broadcast only when the set changed.
		if (end_statuses_at_death(carrier_of(subject), subject.statuses))
		{
			broadcast_status_effects(subject.entity.id(), subject.statuses, now);
		}
		// a dead NPC stops mid-sentence: force-end every conversation held with it
		end_npc_interactions_with(subject.entity.id());
	}
} // namespace hb::server
