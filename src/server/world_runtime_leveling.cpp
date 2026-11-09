#include "world_runtime.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

// The world runtime's progression: experience, levels, stat allocation and player regeneration.
// Members declared in world_runtime.h.

namespace hb::server
{

	namespace units = hb::shared::units;

	// HB-0788: the letter a level's gold travels in when the bag is full. Stored text, so it cannot be localized.
	constexpr std::string_view level_gold_mail_subject = "Level reward";
	constexpr std::string_view level_gold_mail_body = "Your bag was full, so your level reward comes by mail.";
	// An action_notice carries a u16; a larger amount is clamped in the notice only (the grant is never clamped).
	constexpr std::int64_t notice_value_max = std::numeric_limits<std::uint16_t>::max();

	std::uint64_t world_runtime::creature_experience_award(const npc& subject, const creature_template& tmpl) const
	{
		// An authored experience_max of 0 grants nothing (bugs/0018): it returns before the floor of 1 below.
		if (tmpl.experience_max == 0)
		{
			return 0;
		}

		// Only hp and dodge (once defense, HB-0770) roll per instance, so difficulty is effective hp, placed in the
		// template's band.
		const auto effective_hp = [softness = m_leveling.creature_defense_softness](double hp, double dodge)
		{
			return std::max(1.0, hp) * (1.0 + std::max(0.0, dodge) / softness);
		};
		const double ehp = effective_hp(subject.max_hp, subject.dodge);
		const double ehp_min = effective_hp(tmpl.hp_min, tmpl.dodge_min);
		const double ehp_max = effective_hp(tmpl.hp_max, tmpl.dodge_max);

		// Position in [0,1] (a zero-width band is its floor), mapped into the band, scaled; at least 1.
		double position = 0.0;
		if (ehp_max > ehp_min)
			position = std::clamp((ehp - ehp_min) / (ehp_max - ehp_min), 0.0, 1.0);
		const double span = static_cast<double>(std::max(0, tmpl.experience_max - tmpl.experience_min));
		const double base = static_cast<double>(tmpl.experience_min) + position * span;
		// HB-0780: a creature that rolled an entity modifier pays experience.modifier_bonus times more.
		const double bonus = subject.modifier != scripts::entity_modifier_id{} ? m_leveling.modifier_bonus : 1.0;
		const std::int64_t award = std::llround(base * m_leveling.gained_factor * bonus);
		return static_cast<std::uint64_t>(std::max<std::int64_t>(1, award));
	}

	void world_runtime::recompute_max_pools(client_session& session)
	{
		session.max_hp = m_combat.max_hp.evaluate(session.stats);
		// HB-0863 E.7: a worn Blood weapon removes its percent of max HP (integer); the share-of-max regen follows it
		session.max_hp_penalty_applied_pct = worn_max_hp_penalty_pct(session);
		session.max_hp -= session.max_hp * session.max_hp_penalty_applied_pct / hb::shared::game::percent_whole;
		session.max_mp = m_combat.max_mp.evaluate(session.stats);
		session.max_sp = m_combat.max_sp.evaluate(session.stats);
		invalidate_combat_profile(session); // HB-0770: dodge, hit ratio and the critical flat read the same stats
	}

	void world_runtime::grant_experience(client_session& session, std::uint64_t amount, experience_source source)
	{
		// player_on_gain_experience (HB-0395): a script cutting it to 0 grants nothing (and sends nothing).
		std::uint64_t granted = amount;
		static_cast<void>(fire_hook<scripts::hook_player_on_gain_experience>(
			session, m_now_seconds,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_player_on_gain_experience{
					.context = context,
					.player_id = session.entity.id(),
					.source = source == experience_source::creature_kill ? scripts::experience_from::creature_kill
					                                                     : scripts::experience_from::other,
					.base_experience = amount,
					.experience = granted};
			}));
		if (granted == 0 && amount > 0)
		{
			return;
		}
		std::uint64_t banked = 0;
		const int level_before = session.stats.level;
		const bool leveled = advance_experience(session, granted, &banked);
		// HB-0794: what play banked; a GM or test grant (source other) is not the player's doing.
		if (source != experience_source::other)
		{
			m_statistics.add(session.character_id, statistic::experience_gained, banked);
			if (session.stats.level > level_before)
			{
				m_statistics.add(session.character_id, statistic::levels_gained,
				             static_cast<std::uint64_t>(session.stats.level - level_before));
			}
		}
		// always push the result: the bar moves on every kill, and a level-up also carries the new vital pools.
		constexpr std::uint64_t gained_max = std::numeric_limits<std::uint32_t>::max(); // the wire field is a u32
		send_experience(session, static_cast<std::uint32_t>(std::min(banked, gained_max)));
		// The unspent pool is not on the exp message, so a level-up also pushes the stats.
		if (leveled)
		{
			send_stats_updated(session);
		}
	}

	std::int64_t world_runtime::level_gold_for(int old_level, int new_level) const
	{
		// Levels old_level+1 .. new_level that are at or under the last paying level; a jump pays each one.
		const int paying_levels = std::min(new_level, m_leveling.level_gold_last_level) - old_level;
		return static_cast<std::int64_t>(std::max(0, paying_levels)) * m_leveling.level_gold;
	}

	void world_runtime::pay_level_gold(client_session& session, std::int64_t amount, bool send_snapshot)
	{
		write_unit unit = atomic_unit(unit_level_gold);
		unit.ops.push_back(character_row_update(session.character_id,
		                                        {{"level", static_cast<std::int64_t>(session.stats.level)},
		                                         {"experience", static_cast<std::int64_t>(session.experience)}}));
		unit.ops.push_back(stats_statement(session));
		bool paid = false;
		const bool mail_instead = !gold_fits(session, amount);
		const bag_mark before = mark_bag(session); // HB-0845: a refused unit takes the gold back out of the purse
		if (!mail_instead)
		{
			const std::int64_t level_gold = grant_gold(session, amount, gold_source::granted, unit);
			ledger_mint(unit, bag_of(session.character_id), m_items.gold_item_id(), level_gold,
			            ledger_source::level_gold); // HB-0887
			paid = level_gold > 0;
			// HB-0794: level gold is earned by play, unlike a world control's grant of the same source.
			m_statistics.add(session.character_id, statistic::gold_gained,
			             static_cast<std::uint64_t>(std::max<std::int64_t>(0, level_gold)));
			if (!paid)
			{
				log::warning("level gold: character {} ('{}') earned {} gold at level {} and a script refused it",
				             session.character_id, session.name, amount, session.stats.level);
			}
		}
		const std::uint16_t notice_gold = static_cast<std::uint16_t>(std::min<std::int64_t>(amount, notice_value_max));
		std::int64_t letter_id = 0;
		if (mail_instead)
		{
			// A full purse: the letter's insert joins the level unit, so the level and its gold commit or fail together.
			const std::int64_t character_id = session.character_id;
			letter_id = attach_system_gold_letter(
				unit, character_id, std::string(level_gold_mail_subject), std::string(level_gold_mail_body), amount,
				[character_id, amount](bool landed)
				{
					if (!landed)
					{
						log::error("level gold: the mail of {} gold to character {} did not land", amount, character_id);
					}
				});
			if (letter_id == 0)
			{
				log::error("level gold: character {} ('{}') earned {} gold at level {} and it fits no purse and no "
				           "single letter - not paid",
				           session.character_id, session.name, amount, session.stats.level);
			}
		}
		if (letter_id != 0)
		{
			static_cast<void>(enqueue_mail_unit(std::move(unit), {session.character_id}, {session.character_id}, letter_id));
			send_action_notice(session, hb::shared::net::notice_code::level_gold_mailed, 0, notice_gold);
		}
		else
		{
			undo_bag_on_refusal(unit, session, before);
			enqueue_player_unit(session.character_id, std::move(unit));
		}
		if (!mail_instead && paid)
		{
			send_action_notice(session, hb::shared::net::notice_code::level_gold_paid, 0, notice_gold);
		}
		if (send_snapshot)
		{
			send_inventory_snapshot(session);
		}
	}

	int world_runtime::earned_stat_points(int level, int points_per_level)
	{
		return hb::shared::net::character_creation_points + points_per_level * std::max(0, level - 1);
	}

	std::array<int*, hb::shared::game::primary_stat_count> world_runtime::primary_stat_fields(stat_block& stats)
	{
		return {&stats.strength, &stats.vitality, &stats.dexterity, &stats.intelligence,
		        &stats.magic,    &stats.spirit,   &stats.agility};
	}

	void world_runtime::refresh_max_pools_no_heal(client_session& session)
	{
		recompute_max_pools(session);
		session.current_hp = std::min(session.current_hp, session.max_hp);
		session.current_mp = std::min(session.current_mp, session.max_mp);
		session.current_sp = std::min(session.current_sp, session.max_sp);
	}

	int world_runtime::allocated_stat_points(const stat_block& stats)
	{
		int sum = 0;
		for (const int stat : primary_stats_of(stats))
		{
			sum += stat;
		}
		return sum - stat_base_total;
	}

	int world_runtime::level_ceiling_of(const client_session& session) const
	{
		const bool traveler = session.entity.get_faction() == hb::shared::game::faction::traveler;
		return traveler ? std::min(m_levels.max_level(), hb::shared::game::traveler_level_cap) : m_levels.max_level();
	}

	world_runtime::stat_check world_runtime::check_entry_stats(stat_block& stats, int stat_cap_per,
	                                                           int points_per_level)
	{
		namespace net = hb::shared::net;
		stat_check result;
		result.earned = earned_stat_points(stats.level, points_per_level);
		const std::array<int*, hb::shared::game::primary_stat_count> fields = primary_stat_fields(stats);
		bool over_cap = false;
		bool under_base = false;
		for (const int* field : fields)
		{
			over_cap = over_cap || *field > stat_cap_per;
			under_base = under_base || *field < net::character_stat_base;
		}
		result.allocated = allocated_stat_points(stats);
		const bool over_spent = result.allocated > result.earned;
		const auto note = [&result](bool failed, std::string_view reason)
		{
			if (failed)
			{
				result.reasons += result.reasons.empty() ? std::string(reason) : ", " + std::string(reason);
			}
		};
		note(over_cap, std::format("a stat over the cap {}", stat_cap_per));
		note(under_base, std::format("a stat under the base {}", net::character_stat_base));
		note(over_spent, std::format("{} point(s) spent of {} earned", result.allocated, result.earned));
		if (!result.reasons.empty())
		{
			for (int* field : fields)
			{
				*field = net::character_stat_base;
			}
			result.allocated = 0;
		}
		result.unspent = std::max(0, result.earned - result.allocated);
		return result;
	}

	bool world_runtime::settle_level(client_session& session)
	{
		// Below the cap only: at it, advance_experience drops the experience held into the level.
		if (session.stats.level >= m_levels.max_level())
		{
			return false;
		}
		return advance_experience(session, 0);
	}

	void world_runtime::notify_traveler_cap(client_session& session)
	{
		if (m_now_seconds < session.next_traveler_cap_notice_seconds)
		{
			return;
		}
		session.next_traveler_cap_notice_seconds = m_now_seconds + m_leveling.traveler_cap_notice_seconds;
		send_action_notice(session, hb::shared::net::notice_code::traveler_level_cap, 0,
		                   static_cast<std::uint16_t>(hb::shared::game::traveler_level_cap + 1));
	}

	bool world_runtime::advance_experience(client_session& session, std::uint64_t amount, std::uint64_t* banked)
	{
		const int old_level = session.stats.level;
		const std::uint64_t old_into = session.experience;
		int level = session.stats.level;
		std::uint64_t into = session.experience + amount;
		std::uint64_t dropped = 0; // what a cap threw away of this grant
		bool bank_filled = false;
		bool leveled = false;

		// A traveler stops at traveler_level_cap until it becomes a citizen (HB-0515).
		const int level_ceiling = level_ceiling_of(session);

		// Cross every level the total reaches; bracket() is 0 at the cap, which stops the loop.
		for (std::uint64_t need = m_levels.bracket(level); level < level_ceiling && need > 0 && into >= need;
		     need = m_levels.bracket(level))
		{
			into -= need;
			++level;
			leveled = true;
		}
		if (level >= m_levels.max_level())
		{
			level = m_levels.max_level();
			dropped = std::min(amount, into);
			into = 0; // a capped character banks no overflow - the bar sits full with nothing more to earn
		}
		else if (level >= level_ceiling)
		{
			// A traveler at its cap banks up to the full next bracket; citizenship then settles the level.
			const std::uint64_t next = m_levels.bracket(level);
			const std::uint64_t kept = next > 0 ? std::min(into, next) : 0;
			dropped = std::min(amount, into - kept);
			bank_filled = next > 0 && kept == next && (level != old_level || old_into < next);
			into = kept;
		}

		session.stats.level = level;
		session.experience = into;
		if (banked != nullptr)
		{
			*banked = amount - dropped;
		}
		// HB-0790: the bank just filled, or a grant's experience was dropped at the traveler cap.
		if (amount > 0 && (bank_filled || (dropped > 0 && level < m_levels.max_level())))
		{
			notify_traveler_cap(session);
		}

		if (leveled)
		{
			// New maxes, and a level-up full-heals (as in 1999) unless experience.level_up_full_heal is off; a corpse
			// levelled by a reloaded curve stays a corpse.
			recompute_max_pools(session);
			if (m_leveling.level_up_full_heal && old_level + 1 <= m_leveling.level_up_full_heal_last_level && !session.dead)
			{
				session.current_hp = session.max_hp;
				session.current_mp = session.max_mp;
				session.current_sp = session.max_sp;
			}
			m_held.raise(session.stats);
			// grant the level-up stat points for every level actually gained (a multi-level jump grants them all).
			session.unspent_stat_points += (level - old_level) * m_leveling.points_per_level;
			log::info("player {} ({}) reached level {} (hp {} mp {} sp {}, +{} stat points -> {} unspent)",
			          session.entity.id(), session.name, level, session.max_hp, session.max_mp, session.max_sp,
			          (level - old_level) * m_leveling.points_per_level, session.unspent_stat_points);
			// HB-0782: every path that gains a level (a kill, citizenship, a curve reload, a world enter) pays here.
			const std::int64_t gold = level_gold_for(old_level, level);
			if (gold > 0 && session.defer_level_gold)
			{
				session.level_gold_owed += gold; // the bag is not loaded yet: the world enter pays it
			}
			else if (gold > 0)
			{
				pay_level_gold(session, gold, true);
			}
		}

		return leveled;
	}

	void world_runtime::send_experience(client_session& session, std::uint32_t gained)
	{
		hb::shared::net::entity_experience update;
		update.experience_gained = gained;
		update.object_id = session.entity.id();
		update.level = static_cast<std::uint16_t>(session.stats.level);
		update.experience = session.experience;
		update.experience_next = m_levels.bracket(session.stats.level);
		update.hp = session.current_hp;
		update.max_hp = session.max_hp;
		update.mp = session.current_mp;
		update.max_mp = session.max_mp;
		update.sp = session.current_sp;
		update.max_sp = session.max_sp;
		session.conn.queue_message(update.serialize());
	}

	void world_runtime::send_stats_updated(client_session& session)
	{
		hb::shared::net::stats_updated update;
		update.stats = to_wire_stats(session.stats);
		update.unspent_stat_points = static_cast<std::uint16_t>(std::max(0, session.unspent_stat_points));
		update.hp = session.current_hp;
		update.max_hp = session.max_hp;
		update.mp = session.current_mp;
		update.max_mp = session.max_mp;
		update.sp = session.current_sp;
		update.max_sp = session.max_sp;
		session.conn.queue_message(update.serialize());
	}

	void world_runtime::handle_allocate_stats(client_session& session,
	                                          const hb::shared::net::allocate_stats_request& request)
	{
		// A dead player cannot allocate (they can do nothing until revived); silently ignore.
		if (session.dead)
		{
			return;
		}
		// The deltas in canonical stat order, bound to the live fields.
		const std::array<int*, hb::shared::game::primary_stat_count> targets = primary_stat_fields(session.stats);

		// All-or-nothing: a negative delta (respec not enabled), an over-cap stat or an overspend rejects the
		// batch and re-sends the unchanged truth. The unspent pool is what bounds the sum (HB-0312).
		int spent = 0;
		bool valid = true;
		for (std::size_t i = 0; i < hb::shared::net::character_stat_count; ++i)
		{
			const int delta = request.deltas[i];
			if (delta < 0)
			{
				valid = false; // refund/respec not enabled yet
				break;
			}
			if (*targets[i] + delta > m_combat.stat_cap_per)
			{
				valid = false; // would exceed the per-stat cap
				break;
			}
			spent += delta;
		}
		if (!valid || spent > session.unspent_stat_points)
		{
			log::warning("player {} ({}) sent an invalid stat allocation (spent {}, unspent {}) - rejected",
			             session.entity.id(), session.name, spent, session.unspent_stat_points);
			send_stats_updated(session); // re-sync the client to the unchanged authoritative state
			return;
		}
		if (spent == 0)
		{
			return; // an empty batch: nothing to do, and no need to churn the wire
		}

		// Apply, then recompute the maxes; current pools are preserved, not topped up.
		for (std::size_t i = 0; i < hb::shared::net::character_stat_count; ++i)
		{
			*targets[i] += request.deltas[i];
		}
		session.unspent_stat_points -= spent;
		// HB-0794: the points allocated, as the statistics counts them.
		m_statistics.add(session.character_id, statistic::stat_points_spent, static_cast<std::uint64_t>(std::max(0, spent)));
		refresh_max_pools_no_heal(session);

		// persist immediately so a spend survives a crash before the next cadence save, then push the new truth.
		persist_stats(session);
		send_stats_updated(session);
		log::info("player {} ({}) allocated {} stat point(s); {} unspent remain", session.entity.id(), session.name,
		          spent, session.unspent_stat_points);
	}

	double world_runtime::ramp_fraction(int value, int floor_value, int cap_value)
	{
		// Normalize onto 0..1 between a floor and a cap; the span floors at 1 so a degenerate config is a step.
		const double span = static_cast<double>(std::max(1, cap_value - floor_value));
		return std::clamp((value - floor_value) / span, 0.0, 1.0);
	}

	double world_runtime::stat_ramp(int stat) const
	{
		// A stat onto 0..1 from the base floor to the per-stat cap (STR melee and AGI bow scaling, and regen).
		return ramp_fraction(stat, hb::shared::net::character_stat_base, m_combat.stat_cap_per);
	}

	hb::shared::game::requirement_stats world_runtime::full_stats_of(const client_session& session) const
	{
		const hb::shared::game::requirement_stats base{.level = session.stats.level,
		                                               .strength = session.stats.strength,
		                                               .vitality = session.stats.vitality,
		                                               .dexterity = session.stats.dexterity,
		                                               .intelligence = session.stats.intelligence,
		                                               .magic = session.stats.magic,
		                                               .spirit = session.stats.spirit,
		                                               .agility = session.stats.agility};
		// HB-0776: worn stat-bonus effects; no status grants a stat yet (HB-0775), its sum joins here when one does.
		if (session.combat_profile_stale)
		{
			session.combat_profile = build_combat_profile(session);
			session.combat_profile_stale = false;
		}
		const hb::shared::game::requirement_stats& gear_bonus = session.combat_profile.gear_stats;
		constexpr hb::shared::game::requirement_stats no_status_bonus{};
		return hb::shared::game::full_stats(base, gear_bonus, no_status_bonus);
	}

	world_runtime::regen_slot world_runtime::regen_slot_of(client_session& session, hb::shared::game::stat_pool pool)
	{
		namespace game = hb::shared::game;
		switch (pool)
		{
		case game::stat_pool::hp:
			return {&session.current_hp, session.max_hp, &m_combat.regen_hp, &session.hp_regen};
		case game::stat_pool::mp:
			return {&session.current_mp, session.max_mp, &m_combat.regen_mp, &session.mp_regen};
		case game::stat_pool::sp:
			return {&session.current_sp, session.max_sp, &m_combat.regen_sp, &session.sp_regen};
		case game::stat_pool::none:
			break;
		}
		return {};
	}

	double world_runtime::regen_full_seconds(const regen_config& config, double spirit_ramp)
	{
		const double ramp = std::clamp(spirit_ramp, 0.0, 1.0);
		return config.empty_to_full_seconds +
		       (config.empty_to_full_seconds_max_spirit - config.empty_to_full_seconds) * ramp;
	}

	double world_runtime::regen_average_share(const regen_config& config, double spirit_ramp)
	{
		const double interval_seconds =
			std::max(regen_interval_floor_seconds, config.interval_ms / units::milliseconds_per_second);
		// A refill shorter than one wait (a config the cross-check refuses) restores the whole pool per tick at most.
		const double full_seconds = std::max(interval_seconds, regen_full_seconds(config, spirit_ramp));
		return interval_seconds / full_seconds;
	}

	double world_runtime::regen_rolled_share(const regen_config& config, double spirit_ramp, double unit_roll)
	{
		const double average = regen_average_share(config, spirit_ramp);
		const double variety = std::clamp(config.tick_variety_percent / regen_percent_divisor, 0.0, 1.0);
		const double spot = std::clamp(unit_roll, 0.0, 1.0);
		constexpr double both_sides = 2.0; // the share spans variety below the average and variety above it
		return average * ((1.0 - variety) + both_sides * variety * spot);
	}

	double world_runtime::regen_tick_points(int max_pool, double share, double recovery_percent)
	{
		return std::max(0, max_pool) * share * (1.0 + recovery_percent / regen_percent_divisor);
	}

	int world_runtime::regen_take_whole_points(double& carry, double points)
	{
		carry += std::max(0.0, points);
		const double whole = std::floor(carry);
		carry -= whole;
		return static_cast<int>(whole);
	}

	double world_runtime::recovery_percent_of(client_session& session, hb::shared::game::stat_pool pool)
	{
		// HB-0846: the worn recovery affixes of the pool, summed in the combat profile
		const session_combat_profile& profile = combat_profile_of(session);
		switch (pool)
		{
		case hb::shared::game::stat_pool::hp:
			return profile.recovery_pct[recovery_hp_index];
		case hb::shared::game::stat_pool::mp:
			return profile.recovery_pct[recovery_mp_index];
		case hb::shared::game::stat_pool::sp:
			return profile.recovery_pct[recovery_sp_index];
		default:
			return 0.0;
		}
	}

	bool world_runtime::in_combat(const client_session& session, double now)
	{
		return now < session.combat_until_seconds;
	}

	void world_runtime::note_in_combat(client_session& session, double now)
	{
		const double pause = m_combat.hp_combat_pause_seconds;
		if (pause <= 0.0)
		{
			return;
		}
		if (!in_combat(session, now))
		{
			session.combat_from_seconds = now; // a fresh fight: the freeze starts here, not at the last visit
		}
		session.combat_until_seconds = std::max(session.combat_until_seconds, now + pause);
	}

	void world_runtime::note_in_combat(const health_source& source, double now)
	{
		// An id-only source (a DoT whose caster is not held by pointer) is looked up only below creature_guid_base:
		// sessions count up from 1 and creatures start at the base, so a creature id never resolves to a player.
		const bool id_may_be_player = source.id != 0 && source.id < creature_guid_base;
		client_session* player =
			source.player != nullptr ? source.player : (id_may_be_player ? find_session(source.id) : nullptr);
		if (player != nullptr)
		{
			note_in_combat(*player, now);
		}
	}

	bool world_runtime::regen_pool(client_session& session, hb::shared::game::stat_pool pool, double now)
	{
		const regen_slot slot = regen_slot_of(session, pool);
		if (slot.config == nullptr)
		{
			return false;
		}
		int& current = *slot.current;
		const int max = slot.maximum;
		const regen_config& cfg = *slot.config;
		client_session::regen_clock& clock = *slot.clock;
		if (cfg.interval_ms <= 0)
		{
			return false;
		}
		// HB-0853: a fixed wait; the first visit seeds it so a fresh enter waits a full interval before its first tick.
		const double wait_seconds =
			std::max(regen_interval_floor_seconds, cfg.interval_ms / units::milliseconds_per_second);
		if (clock.due_seconds == 0.0)
		{
			clock.due_seconds = now + wait_seconds;
			return false;
		}
		if (now < clock.due_seconds)
		{
			return false;
		}
		clock.due_seconds = now + wait_seconds;
		if (current >= max)
		{
			// Already full: no fraction kept. An empty pool (0) still regenerates; HP skips the dead in regen_players.
			clock.carry = 0.0;
			return false;
		}
		const double spirit_ramp = stat_ramp(session.stats.spirit);
		const double share = regen_rolled_share(cfg, spirit_ramp, m_roll.range_real(0.0, 1.0));
		const double points = regen_tick_points(max, share, recovery_percent_of(session, pool));
		const int base_amount = regen_take_whole_points(clock.carry, points);
		if (base_amount <= 0)
		{
			return false; // a small pool: the fraction waits in the carry for the next tick
		}
		// player_on_regen (HB-0395), at the gain: nothing left to gain gains nothing this time.
		int amount = base_amount;
		static_cast<void>(fire_hook<scripts::hook_player_on_regen>(
			session, now,
			[&](const scripts::hook_context& context)
			{
				return scripts::hook_player_on_regen{.context = context,
				                                     .player_id = session.entity.id(),
				                                     .pool = pool_kind_of(pool),
				                                     .base_amount = base_amount,
				                                     .amount = amount};
			}));
		if (amount <= 0)
		{
			// A script's refusal or cut is a decision, not a deferral: the points are not handed back to the carry.
			return false;
		}
		current = std::min(max, current + amount);
		if (current >= max)
		{
			clock.carry = 0.0; // capped: a full pool keeps no fraction
		}
		return true;
	}

	int world_runtime::critical_strike_cap(int level) const
	{
		if (m_combat.critical_strike_cap_override > 0)
		{
			return m_combat.critical_strike_cap_override;
		}
		return std::max(0, level) / levels_per_critical_strike;
	}

	int world_runtime::critical_strike_cap(client_session& session)
	{
		constexpr int wire_cap = std::numeric_limits<std::uint8_t>::max(); // vitals_update carries a u8
		const int capacity = std::max(0, combat_profile_of(session).critical_capacity);
		return std::clamp(critical_strike_cap(session.stats.level) + capacity, 0, wire_cap);
	}

	void world_runtime::clamp_critical_strikes(client_session& session)
	{
		const int cap = critical_strike_cap(session);
		session.critical_strikes = m_combat.critical_strikes_unlimited ? cap : std::clamp(session.critical_strikes, 0, cap);
		if (session.entered &&
		    (session.critical_strikes != session.sent_critical_strikes || cap != session.sent_max_critical_strikes))
		{
			send_player_vitals(session);
		}
	}

	void world_runtime::settle_critical_strikes()
	{
		for (client_session& session : m_clients)
		{
			if (!session.critical_strikes_stale || !session.entered)
			{
				continue; // an entry clamps once its bag is loaded
			}
			session.critical_strikes_stale = false;
			clamp_critical_strikes(session);
		}
	}

	void world_runtime::regen_critical_strikes(client_session& session, double now)
	{
		const int cap = critical_strike_cap(session);
		session.critical_strikes = std::clamp(session.critical_strikes, 0, cap);
		if (m_combat.critical_strikes_unlimited)
		{
			session.critical_strikes = cap;
		}
		else if (now >= session.next_critical_strike_seconds)
		{
			session.next_critical_strike_seconds = now + critical_strike_regen_seconds;
			session.critical_strikes = std::min(cap, session.critical_strikes + 1);
		}
		if (session.critical_strikes != session.sent_critical_strikes || cap != session.sent_max_critical_strikes)
		{
			send_player_vitals(session);
		}
	}

	void world_runtime::regen_players(double now)
	{
		// SP regen pauses briefly after a running step; the window is config-driven
		const double run_regen_pause_seconds = m_combat.run_regen_pause_seconds;
		for (client_session& session : m_clients)
		{
			if (!session.entered)
			{
				continue;
			}
			regen_critical_strikes(session, now); // alive or dead (user, 2026-10-10)
			namespace game = hb::shared::game;
			// Which stats drive each pool is config (combat.regen.<pool>). HP streams via entity_hp and skips the
			// dead; restored_any records whether any pool gained this tick, for the hunger cost.
			bool restored_any = false;
			// HB-0852: while in combat the HP countdown is frozen and resumes where it stopped, so the seconds this
			// visit spent in combat (since the later of the last visit and the fight's start) push the due time out.
			if (session.last_regen_visit_seconds > 0.0 && session.hp_regen.due_seconds > 0.0)
			{
				const double frozen_from = std::max(session.last_regen_visit_seconds, session.combat_from_seconds);
				const double frozen_to = std::min(now, session.combat_until_seconds);
				if (frozen_to > frozen_from)
				{
					session.hp_regen.due_seconds += frozen_to - frozen_from;
				}
			}
			session.last_regen_visit_seconds = now;
			if (!session.dead && !in_combat(session, now) && regen_pool(session, game::stat_pool::hp, now))
			{
				broadcast_entity_hp(session);
				restored_any = true;
			}
			// MP and SP stream via vitals_update; SP only while not running; both refill from 0.
			bool vitals_changed = regen_pool(session, game::stat_pool::mp, now);
			if (now - session.last_run_seconds >= run_regen_pause_seconds)
			{
				vitals_changed |= regen_pool(session, game::stat_pool::sp, now);
			}
			restored_any |= vitals_changed;
			// Recovery costs hunger: regen_hunger_percent of max, once per tick that restored anything, never
			// below 0.
			if (restored_any && session.hunger > 0)
			{
				const int regen_hunger_cost =
					static_cast<int>(session.max_hunger * m_combat.regen_hunger_percent / hunger_percent_divisor);
				if (regen_hunger_cost > 0)
				{
					session.hunger = std::max(0, session.hunger - regen_hunger_cost);
					vitals_changed = true; // hunger dropped -> stream it, even if only HP regenerated this tick
				}
			}
			if (vitals_changed)
			{
				send_player_vitals(session);
			}
		}
	}
} // namespace hb::server
