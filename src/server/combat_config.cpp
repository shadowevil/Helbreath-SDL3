#include "combat_config.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>

namespace hb::server
{

	// parse_combat_config's readers: this file implements free functions only, and none of these is shared.
	namespace
	{

		// A key is known when stat_term_value resolves it or it is the flat base - the vocabulary is defined there and read
		// here, so the parser can never accept a term the evaluators go on to ignore.
		[[nodiscard]] bool is_known_term(const std::string& key)
		{
			return key == flat_base_term || stat_term_value(key, stat_block{}).has_value();
		}

		using term_map = std::unordered_map<std::string, double>;

		// Reads a {term: multiplier} object, skipping (with a warning) unknown terms, non-numeric or negative
		// values. Shared by the pool formulas and the regen weight maps - one vocabulary, one parser.
		[[nodiscard]] term_map read_terms(const nlohmann::json& obj, const term_map& fallback)
		{
			if (!obj.is_object())
			{
				return fallback;
			}
			term_map terms;
			for (auto it = obj.begin(); it != obj.end(); ++it)
			{
				const std::string key = it.key();
				if (!is_known_term(key))
				{
					hb::log::warning("combat config: unknown stat term '{}' in a pool formula - skipping", key);
					continue;
				}
				if (!it.value().is_number())
				{
					hb::log::warning("combat config: non-numeric multiplier for '{}' - skipping", key);
					continue;
				}
				const double multiplier = it.value().get<double>();
				if (multiplier < 0.0)
				{
					hb::log::warning("combat config: negative multiplier for '{}' - skipping", key);
					continue;
				}
				terms[key] = multiplier;
			}
			return terms.empty() ? fallback : terms;
		}

		[[nodiscard]] pool_formula read_formula(const nlohmann::json& obj, const pool_formula& fallback)
		{
			pool_formula formula;
			formula.terms = read_terms(obj, fallback.terms);
			return formula;
		}

		// The hit location names, in game::hit_location order (the combat.location.weights keys).
		constexpr std::array<std::string_view, hb::shared::game::hit_location_count> location_names = {
			"body", "legs", "arms", "head", "shield"};

		// HB-0770: combat.hit / .location / .absorb / .block / .critical. The key table has already checked types and
		// ranges; a missing key keeps its seeded default.
		void read_physical_rules(const nlohmann::json& combat, physical_rules& rules)
		{
			if (combat.contains("hit") && combat["hit"].is_object())
			{
				const auto& hit = combat["hit"];
				rules.chance_min_pct = hit.value("chance_min_pct", rules.chance_min_pct);
				rules.chance_max_pct = hit.value("chance_max_pct", rules.chance_max_pct);
				rules.ratio_scale = hit.value("ratio_scale", rules.ratio_scale);
				rules.base_hit_ratio = hit.value("base_hit_ratio", rules.base_hit_ratio);
				rules.dex_bonus_above = hit.value("dex_bonus_above", rules.dex_bonus_above);
				rules.dex_bonus_per_point = hit.value("dex_bonus_per_point", rules.dex_bonus_per_point);
				if (hit.contains("dodge"))
				{
					rules.dodge = read_formula(hit["dodge"], rules.dodge);
				}
				rules.dash_hit_ratio_bonus = hit.value("dash_hit_ratio_bonus", rules.dash_hit_ratio_bonus);
				rules.critical_hit_ratio_bonus = hit.value("critical_hit_ratio_bonus", rules.critical_hit_ratio_bonus);
				rules.bow_critical_hit_ratio_bonus =
					hit.value("bow_critical_hit_ratio_bonus", rules.bow_critical_hit_ratio_bonus);
				rules.behind_dodge_divisor = std::max(1, hit.value("behind_dodge_divisor", rules.behind_dodge_divisor));
			}
			if (combat.contains("location") && combat["location"].is_object())
			{
				const auto& location = combat["location"];
				if (location.contains("weights") && location["weights"].is_object())
				{
					const auto& weights = location["weights"];
					for (std::size_t at = 0; at < location_names.size(); ++at)
					{
						const std::string name(location_names[at]);
						rules.location_weights[at] =
							std::max(0, static_cast<int>(weights.value(name, static_cast<double>(rules.location_weights[at]))));
					}
				}
				rules.shield_off_location_pct = location.value("shield_off_location_pct", rules.shield_off_location_pct);
			}
			if (combat.contains("absorb") && combat["absorb"].is_object())
			{
				rules.absorb_cap_pct = combat["absorb"].value("cap_pct", rules.absorb_cap_pct);
			}
			if (combat.contains("defense") && combat["defense"].is_object())
			{
				const auto& defense = combat["defense"];
				rules.defense_roll_min_pct = defense.value("roll_min_pct", rules.defense_roll_min_pct);
				rules.defense_flat_cap_pct = defense.value("flat_cap_pct", rules.defense_flat_cap_pct);
			}
			if (combat.contains("block") && combat["block"].is_object())
			{
				const auto& block = combat["block"];
				rules.block_skill_bonus_pct = block.value("skill_bonus_pct", rules.block_skill_bonus_pct);
				rules.block_hard_cap_pct = block.value("hard_cap_pct", rules.block_hard_cap_pct);
				rules.block_from_behind = block.value("from_behind", rules.block_from_behind);
			}
			if (combat.contains("critical") && combat["critical"].is_object())
			{
				const auto& critical = combat["critical"];
				rules.critical_flat_min = critical.value("flat_min", rules.critical_flat_min);
				rules.critical_flat_level_divisor =
					std::max(1, critical.value("flat_level_divisor", rules.critical_flat_level_divisor));
			}
		}

	} // namespace

	std::string_view hit_location_name(hb::shared::game::hit_location location)
	{
		return location_names[static_cast<std::size_t>(location)];
	}

	std::optional<int> stat_term_value(std::string_view term, const stat_block& stats)
	{
		if (term == "str")
			return stats.strength;
		if (term == "vit")
			return stats.vitality;
		if (term == "dex")
			return stats.dexterity;
		if (term == "int")
			return stats.intelligence;
		if (term == "mag")
			return stats.magic;
		if (term == "spi")
			return stats.spirit;
		if (term == "agi")
			return stats.agility;
		if (term == "level")
			return stats.level;
		return std::nullopt;
	}

	int pool_formula::evaluate(const stat_block& stats) const
	{
		// never let a pool drop below 1
		return std::max(1, evaluate_unclamped(stats));
	}

	int pool_formula::evaluate_unclamped(const stat_block& stats) const
	{
		double sum = 0.0;
		for (const auto& [term, multiplier] : terms)
		{
			if (term == flat_base_term)
			{
				sum += multiplier;
				continue;
			}
			const std::optional<int> value = stat_term_value(term, stats);
			if (!value.has_value())
			{
				continue; // unrecognized (parse already warned); contributes nothing
			}
			sum += static_cast<double>(*value) * multiplier;
		}
		// floor to match the original's integer math
		return static_cast<int>(std::floor(sum));
	}

	combat_config parse_combat_config(const nlohmann::json& combat)
	{
		combat_config config;
		// pool weights: each stat contributes its share of the pool (HP is VIT-major, MP MAG-major, SP Spirit-major),
		// plus a flat per-Level bonus so leveling alone still grows the pools. Fully data-driven from worldserver.json.
		config.max_hp.terms = {{"vit", 4.0}, {"str", 2.0}, {"level", 3.0}};
		config.max_mp.terms = {{"mag", 4.0}, {"int", 0.75}, {"spi", 1.0}, {"level", 3.0}};
		// The flat base lifts level 1 with every stat at 10 from 13.25 to 22.25, floored 22 - the 1999 level-1 SP.
		constexpr double max_sp_flat_base = 9.0;
		config.max_sp.terms = {{"agi", 0.5}, {"dex", 0.15}, {"str", 0.5}, {"vit", 0.025}, {"level", 1.5},
		                       {std::string(flat_base_term), max_sp_flat_base}};
		// per-pool regen defaults {interval_ms, empty_to_full_seconds, empty_to_full_seconds_max_spirit,
		// tick_variety_percent} (HB-0853).
		config.regen_hp = {15000, 220.0, 180.0, 15.0};
		config.regen_mp = {20000, 200.0, 180.0, 50.0};
		config.regen_sp = {8000, 120.0, 120.0, 50.0};
		config.physical.dodge.terms = {{"agi", 2.0}}; // HB-0770: Agility drives dodge (user, 2026-10-28)

		if (!combat.is_object())
		{
			return config;
		}
		// hand-combat block: bare-hand base damage + the (hand-only) critical reach. Weapon stats are separate
		// once items land. Tolerant of a missing block (keeps the defaults).
		if (combat.contains("hand") && combat["hand"].is_object())
		{
			const auto& hand = combat["hand"];
			config.hand_damage_floor = hand.value("damage_floor", config.hand_damage_floor);
			config.hand_str_per_damage_side = hand.value("str_per_damage_side", config.hand_str_per_damage_side);
			config.crit_attack_range = hand.value("crit_attack_range", config.crit_attack_range);
		}
		config.attack_swing_ms = combat.value("attack_swing_ms", config.attack_swing_ms);
		config.attack_swing_floor_ms = combat.value("attack_swing_floor_ms", config.attack_swing_floor_ms); // HB-0840
		config.weapon_poison_tick_ms = combat.value("weapon_poison_tick_ms", config.weapon_poison_tick_ms); // G.5
		config.damage_to_mana_cap_pct = combat.value("damage_to_mana_cap_pct", config.damage_to_mana_cap_pct); // HB-0846
		if (combat.contains("full_swing") && combat["full_swing"].is_object())
		{
			// HB-0775: a percent, clamped as the shared rule clamps it
			config.full_swing_slowest_pct =
				std::clamp(combat["full_swing"].value("slowest_pct", config.full_swing_slowest_pct), 0,
				           hb::shared::game::percent_whole);
		}
		config.dash_flat_bonus = combat.value("dash_flat_bonus", config.dash_flat_bonus);
		config.corpse_linger_seconds = combat.value("corpse_linger_seconds", config.corpse_linger_seconds);
		const int min_sight = combat.value("creature_min_sight_range_tiles", config.creature_min_sight_range_tiles);
		if (min_sight < 0)
		{
			// 0 is legal and means "no floor: every creature sees as far as its template says".
			hb::log::warning("combat config: negative combat.creature_min_sight_range_tiles ({}) - keeping {}",
			                 min_sight, config.creature_min_sight_range_tiles);
		}
		else
		{
			config.creature_min_sight_range_tiles = min_sight;
		}
		const double post_retry = combat.value("creature_post_retry_seconds", config.creature_post_retry_seconds);
		if (post_retry <= 0.0)
		{
			// 0 would be a path search on every beat: the thing the wait exists to prevent.
			hb::log::warning("combat config: combat.creature_post_retry_seconds must be positive ({}) - keeping {}",
			                 post_retry, config.creature_post_retry_seconds);
		}
		else
		{
			config.creature_post_retry_seconds = post_retry;
		}
		const double give_up = combat.value("creature_chase_give_up_seconds", config.creature_chase_give_up_seconds);
		if (give_up <= 0.0)
		{
			// 0 would end every chase at its first decision.
			hb::log::warning("combat config: combat.creature_chase_give_up_seconds must be positive ({}) - keeping {}",
			                 give_up, config.creature_chase_give_up_seconds);
		}
		else
		{
			config.creature_chase_give_up_seconds = give_up;
		}
		const double give_up_ignore =
			combat.value("creature_give_up_ignore_seconds", config.creature_give_up_ignore_seconds);
		if (give_up_ignore <= 0.0)
		{
			// 0 would take the given-up target back at the same decision.
			hb::log::warning("combat config: combat.creature_give_up_ignore_seconds must be positive ({}) - keeping {}",
			                 give_up_ignore, config.creature_give_up_ignore_seconds);
		}
		else
		{
			config.creature_give_up_ignore_seconds = give_up_ignore;
		}
		if (combat.contains("max_hp"))
			config.max_hp = read_formula(combat["max_hp"], config.max_hp);
		if (combat.contains("max_mp"))
			config.max_mp = read_formula(combat["max_mp"], config.max_mp);
		if (combat.contains("max_sp"))
			config.max_sp = read_formula(combat["max_sp"], config.max_sp);

		config.hunger_max = combat.value("hunger_max", config.hunger_max);
		if (combat.contains("stamina") && combat["stamina"].is_object())
		{
			const auto& stamina = combat["stamina"];
			config.run_stamina_per_tile = stamina.value("run_cost_per_tile", config.run_stamina_per_tile);
			config.hunger_percent_per_stamina =
				stamina.value("hunger_percent_per_stamina", config.hunger_percent_per_stamina);
			config.regen_hunger_percent =
				stamina.value("regen_hunger_percent", config.regen_hunger_percent);
			config.run_regen_pause_seconds =
				stamina.value("regen_pause_seconds", config.run_regen_pause_seconds);
		}

		if (combat.contains("regen") && combat["regen"].is_object())
		{
			const auto& regen = combat["regen"];
			const auto read_pool = [](const nlohmann::json& pool, regen_config& out)
			{
				if (!pool.is_object())
				{
					return;
				}
				out.interval_ms = pool.value("interval_ms", out.interval_ms);
				out.empty_to_full_seconds = pool.value("empty_to_full_seconds", out.empty_to_full_seconds);
				out.empty_to_full_seconds_max_spirit =
					pool.value("empty_to_full_seconds_max_spirit", out.empty_to_full_seconds_max_spirit);
				out.tick_variety_percent = pool.value("tick_variety_percent", out.tick_variety_percent);
			};
			if (regen.contains("hp"))
			{
				read_pool(regen["hp"], config.regen_hp);
				if (regen["hp"].is_object())
				{
					config.hp_combat_pause_seconds =
						regen["hp"].value("combat_pause_seconds", config.hp_combat_pause_seconds);
				}
			}
			if (regen.contains("mp"))
				read_pool(regen["mp"], config.regen_mp);
			if (regen.contains("sp"))
				read_pool(regen["sp"], config.regen_sp);
		}
		if (combat.contains("stat_caps") && combat["stat_caps"].is_object())
		{
			const auto& caps = combat["stat_caps"];
			config.stat_cap_per = caps.value("per_stat", config.stat_cap_per);
		}
		// the two PvP damage gates (traveler immunity + the civilian opt-out). Both symmetric, both default
		// on; an operator can lift either without a rebuild. Creature combat ignores them entirely.
		if (combat.contains("pvp") && combat["pvp"].is_object())
		{
			const auto& pvp = combat["pvp"];
			config.pvp.traveler_immunity = pvp.value("traveler_immunity", config.pvp.traveler_immunity);
			config.pvp.civilian_immunity = pvp.value("civilian_immunity", config.pvp.civilian_immunity);
		}
		// A negative window/count is refused with a warning rather than silently inverting the rule.
		if (combat.contains("criminal") && combat["criminal"].is_object())
		{
			const auto& criminal = combat["criminal"];
			const double window = criminal.value("mutual_combat_window_seconds",
			                                     config.criminal.mutual_combat_window_seconds);
			if (window < 0.0)
			{
				hb::log::warning("combat config: negative criminal.mutual_combat_window_seconds ({}) - keeping {}",
				                 window, config.criminal.mutual_combat_window_seconds);
			}
			else
			{
				config.criminal.mutual_combat_window_seconds = window;
			}
			const int per_kill = criminal.value("brand_per_kill", config.criminal.brand_per_kill);
			if (per_kill < 0)
			{
				hb::log::warning("combat config: negative criminal.brand_per_kill ({}) - keeping {}", per_kill,
				                 config.criminal.brand_per_kill);
			}
			else
			{
				config.criminal.brand_per_kill = per_kill;
			}
			config.criminal.decay_on_death = criminal.value("decay_on_death", config.criminal.decay_on_death);
		}
		// Every spell-outcome dial (see spell_tuning) is range-checked; a bad value keeps the seeded one with a
		// warning rather than being clamped silently.
		if (combat.contains("spells") && combat["spells"].is_object())
		{
			const auto& spells = combat["spells"];
			const int summon_cap = spells.value("summon_max_per_caster", config.spells.summon_max_per_caster);
			if (summon_cap < 0)
			{
				// 0 is legal and means "summoning is off"; below zero is not a stricter cap, it is nonsense.
				hb::log::warning("combat config: negative combat.spells.summon_max_per_caster ({}) - keeping {}",
				                 summon_cap, config.spells.summon_max_per_caster);
			}
			else
			{
				config.spells.summon_max_per_caster = summon_cap;
			}
			const int placement_radius = spells.value("summon_placement_radius_tiles",
			                                          config.spells.summon_placement_radius_tiles);
			if (placement_radius <= 0)
			{
				// A radius of 0 searches no tiles, so every summon is refused on open ground - a spell switched off
				// by a number that reads like a tight setting; summon_max_per_caster 0 is the honest disable.
				hb::log::warning("combat config: combat.spells.summon_placement_radius_tiles must be positive "
				                 "(got {}) - keeping {}",
				                 placement_radius, config.spells.summon_placement_radius_tiles);
			}
			else
			{
				config.spells.summon_placement_radius_tiles = placement_radius;
			}
			config.spells.ignore_int_requirement =
				spells.value("ignore_int_requirement", config.spells.ignore_int_requirement);
			config.spells.unlimited_mana = spells.value("unlimited_mana", config.spells.unlimited_mana);
			const int follow_distance = spells.value("summon_follow_distance_tiles",
			                                         config.spells.summon_follow_distance_tiles);
			if (follow_distance < 0)
			{
				// 0 is legal - "heel as close as the one-body-per-tile rule allows" - but a negative distance
				// is a gap no pet can ever be inside, so the summon would close forever and never stop.
				hb::log::warning("combat config: negative combat.spells.summon_follow_distance_tiles ({}) - "
				                 "keeping {}",
				                 follow_distance, config.spells.summon_follow_distance_tiles);
			}
			else
			{
				config.spells.summon_follow_distance_tiles = follow_distance;
			}
			const int summon_leash = spells.value("summon_leash_tiles", config.spells.summon_leash_tiles);
			if (summon_leash <= 0)
			{
				// A leash of 0 or less breaks the chase off on the tick it starts, so the summon would twitch
				// at a target and never reach it - which reads as a pet that refuses to fight.
				hb::log::warning("combat config: combat.spells.summon_leash_tiles must be positive (got {}) - "
				                 "keeping {}",
				                 summon_leash, config.spells.summon_leash_tiles);
			}
			else
			{
				config.spells.summon_leash_tiles = summon_leash;
			}
			const int retarget_ms = spells.value("summon_retarget_delay_ms",
			                                     config.spells.summon_retarget_delay_ms);
			if (retarget_ms < 0)
			{
				// 0 is legal and means "always take the newest thing my owner touched"; below zero is not a
				// twitchier setting, it is nonsense.
				hb::log::warning("combat config: negative combat.spells.summon_retarget_delay_ms ({}) - "
				                 "keeping {}",
				                 retarget_ms, config.spells.summon_retarget_delay_ms);
			}
			else
			{
				config.spells.summon_retarget_delay_ms = retarget_ms;
			}
			config.spells.summon_defends_summoner = spells.value("summon_defends_summoner",
			                                                     config.spells.summon_defends_summoner);
			const double revive_fraction = spells.value("resurrect_hp_fraction",
			                                            config.spells.resurrect_hp_fraction);
			if (revive_fraction <= 0.0 || revive_fraction > 1.0)
			{
				// Above 1.0 stands a player up past their own maximum, which no other path can do; at or below 0 the
				// 1 hp floor raises people at one hit point, which reads in play as a bug rather than a hard setting.
				hb::log::warning("combat config: combat.spells.resurrect_hp_fraction must be in (0, 1] (got "
				                 "{}) - keeping {}",
				                 revive_fraction, config.spells.resurrect_hp_fraction);
			}
			else
			{
				config.spells.resurrect_hp_fraction = revive_fraction;
			}
			const int offer_ms = spells.value("resurrect_offer_ms", config.spells.resurrect_offer_ms);
			if (offer_ms <= 0)
			{
				// A non-positive window lapses the offer on the sweep that follows the cast, so the prompt is
				// answered by nobody and the spell silently does nothing at all.
				hb::log::warning("combat config: combat.spells.resurrect_offer_ms must be positive (got {}) - "
				                 "keeping {}",
				                 offer_ms, config.spells.resurrect_offer_ms);
			}
			else
			{
				config.spells.resurrect_offer_ms = offer_ms;
			}
		}
		// The bow's dials (HB-0375); their ranges are the key table's, which refuses a file outside them.
		if (combat.contains("ranged") && combat["ranged"].is_object())
		{
			const auto& ranged = combat["ranged"];
			config.ranged.min_damage_pct = ranged.value("min_damage_pct", config.ranged.min_damage_pct);
			config.ranged.max_range_tiles = ranged.value("max_range_tiles", config.ranged.max_range_tiles);
			config.ranged.falloff_exponent = ranged.value("falloff_exponent", config.ranged.falloff_exponent);
		}
		// HB-0875: the drop dials; their ranges are the key table's
		if (combat.contains("drops") && combat["drops"].is_object())
		{
			const auto& drops = combat["drops"];
			config.drops.gold_chance_multiplier =
				drops.value("gold_chance_multiplier", config.drops.gold_chance_multiplier);
			config.drops.item_chance_multiplier =
				drops.value("item_chance_multiplier", config.drops.item_chance_multiplier);
			config.drops.spiral_ring_limit = drops.value("spiral_ring_limit", config.drops.spiral_ring_limit);
			config.drops.secondary_delay_min_ms =
				drops.value("secondary_delay_min_ms", config.drops.secondary_delay_min_ms);
			config.drops.secondary_delay_max_ms =
				drops.value("secondary_delay_max_ms", config.drops.secondary_delay_max_ms);
		}
		if (combat.contains("durability") && combat["durability"].is_object())
		{
			const auto& durability = combat["durability"];
			config.weapon_wear_per_hit = durability.value("weapon_wear_per_hit", config.weapon_wear_per_hit);
			config.armor_wear_per_hit = durability.value("armor_wear_per_hit", config.armor_wear_per_hit);
			config.bow_shots_per_wear =
				std::max(min_bow_shots_per_wear, durability.value("bow_shots_per_wear", config.bow_shots_per_wear));
		}
		if (combat.contains("death") && combat["death"].is_object())
		{
			config.revive_hp_fraction = combat["death"].value("revive_hp_fraction", config.revive_hp_fraction);
		}
		if (combat.contains("critical_strikes") && combat["critical_strikes"].is_object())
		{
			const auto& strikes = combat["critical_strikes"];
			config.critical_strike_cap_override = strikes.value("cap_override", config.critical_strike_cap_override);
			config.critical_strikes_unlimited = strikes.value("unlimited", config.critical_strikes_unlimited);
		}
		// STR melee scaling
		config.str_damage_per_point = combat.value("str_damage_per_point", config.str_damage_per_point);
		// AGI bow scaling (HB-0775)
		config.agi_damage_bonus_max = combat.value("agi_damage_bonus_max", config.agi_damage_bonus_max);
		read_physical_rules(combat, config.physical);
		return config;
	}

#ifdef DEF_CLAUDE_TESTING
	bool self_test_combat_config(const nlohmann::json& default_combat)
	{
		hb::shared::util::self_test_checks check;

		// ROUND TRIP: the block a fresh worldserver.json is written with parses to exactly what the parser seeds,
		// compared part by part first so a failure names the part (the hunger default once differed).
		const combat_config seeded = parse_combat_config(nlohmann::json::object());
		const combat_config parsed = parse_combat_config(default_combat);
		check(default_combat.is_object() && !default_combat.empty(),
		      "combat config: the default block is a filled object");
		check(parsed.max_hp == seeded.max_hp && parsed.max_mp == seeded.max_mp && parsed.max_sp == seeded.max_sp,
		      "combat config round trip: the three pool formulas");
		check(parsed.regen_hp == seeded.regen_hp, "combat config round trip: hp regen");
		check(parsed.regen_mp == seeded.regen_mp, "combat config round trip: mp regen");
		check(parsed.regen_sp == seeded.regen_sp, "combat config round trip: sp regen");
		check(parsed.pvp == seeded.pvp && parsed.criminal == seeded.criminal,
		      "combat config round trip: the pvp gates and the criminal brand");
		check(parsed.spells == seeded.spells, "combat config round trip: the spell dials");
		check(parsed.ranged == seeded.ranged && default_combat.contains("ranged"),
		      "combat config round trip: the bow's range and falloff dials, written in the default block");
		check(parsed.drops == seeded.drops && default_combat.contains("drops"),
		      "combat config round trip: the creature drop dials, written in the default block");
		check(parsed == seeded, "combat config round trip: every field of the default block equals the seeded default");

		// THE SIGHT FLOOR (HB-0265): seeded at 4, 0 switches it off, and a negative value keeps the seeded one.
		constexpr int seeded_sight_floor = 4;
		constexpr int authored_sight_floor = 6;
		const auto sight_floor_of = [](int authored)
		{
			return parse_combat_config(nlohmann::json{{"creature_min_sight_range_tiles", authored}})
				.creature_min_sight_range_tiles;
		};
		check(seeded.creature_min_sight_range_tiles == seeded_sight_floor &&
		          default_combat.contains("creature_min_sight_range_tiles") &&
		          sight_floor_of(authored_sight_floor) == authored_sight_floor && sight_floor_of(0) == 0 &&
		          sight_floor_of(-1) == seeded_sight_floor,
		      "combat config: the creature sight floor is seeded at 4, written in the default block, takes 0 and "
		      "refuses a negative");

		// THE POST RETRY (HB-0274): seeded at 30 s, and only a positive value replaces it.
		constexpr double seeded_post_retry_seconds = 30.0;
		constexpr double authored_post_retry_seconds = 12.5;
		const auto post_retry_of = [](double authored)
		{
			return parse_combat_config(nlohmann::json{{"creature_post_retry_seconds", authored}})
				.creature_post_retry_seconds;
		};
		check(seeded.creature_post_retry_seconds == seeded_post_retry_seconds &&
		          default_combat.contains("creature_post_retry_seconds") &&
		          post_retry_of(authored_post_retry_seconds) == authored_post_retry_seconds &&
		          post_retry_of(0.0) == seeded_post_retry_seconds && post_retry_of(-1.0) == seeded_post_retry_seconds,
		      "combat config: the posted creature's retry is seeded at 30 s, written in the default block, and "
		      "refuses zero and a negative");

		// THE CHASE GIVE-UP (HB-0278): seeded at 10 s, and only a positive value replaces it.
		constexpr double seeded_give_up_seconds = 10.0;
		constexpr double authored_give_up_seconds = 22.5;
		const auto give_up_of = [](double authored)
		{
			return parse_combat_config(nlohmann::json{{"creature_chase_give_up_seconds", authored}})
				.creature_chase_give_up_seconds;
		};
		check(seeded.creature_chase_give_up_seconds == seeded_give_up_seconds &&
		          default_combat.contains("creature_chase_give_up_seconds") &&
		          give_up_of(authored_give_up_seconds) == authored_give_up_seconds &&
		          give_up_of(0.0) == seeded_give_up_seconds && give_up_of(-1.0) == seeded_give_up_seconds,
		      "combat config: the chase give-up is seeded at 10 s, written in the default block, and refuses zero "
		      "and a negative");
		constexpr double seeded_ignore_seconds = 30.0;
		constexpr double authored_ignore_seconds = 45.5;
		const auto ignore_of = [](double authored)
		{
			return parse_combat_config(nlohmann::json{{"creature_give_up_ignore_seconds", authored}})
				.creature_give_up_ignore_seconds;
		};
		check(seeded.creature_give_up_ignore_seconds == seeded_ignore_seconds &&
		          default_combat.contains("creature_give_up_ignore_seconds") &&
		          ignore_of(authored_ignore_seconds) == authored_ignore_seconds &&
		          ignore_of(0.0) == seeded_ignore_seconds && ignore_of(-1.0) == seeded_ignore_seconds,
		      "combat config: the given-up target's ignore time is seeded at 30 s, written in the default block, and "
		      "refuses zero and a negative");

		return check.ok();
	}
#endif

} // namespace hb::server
