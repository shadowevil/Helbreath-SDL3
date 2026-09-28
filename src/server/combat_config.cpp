#include "combat_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace hb::server
{

	namespace
	{

		// A key is known exactly when stat_term_value can resolve it - the vocabulary is defined there and read
		// here, so the parser can never accept a term the evaluators go on to ignore.
		[[nodiscard]] bool is_known_term(const std::string& key)
		{
			return stat_term_value(key, stat_block{}).has_value();
		}

		using term_map = std::unordered_map<std::string, double>;

		// reads a {term: multiplier} object into a term map, skipping (with a warning) unknown stat terms,
		// non-numeric values, and negative multipliers. Returns the fallback if the object yields no valid term.
		// Shared by the pool formulas (max_hp/mp/sp) and the regen weight maps - one vocabulary, one parser.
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

		// A regen weight map's shares are PERCENTAGES OF A CAP, so they are meant to sum to 1.0 - that is the only
		// thing keeping amount_bonus_max / interval_cut_max honest as ceilings. Evaluation clamps the total either
		// way, so a bad sum cannot break the cap; it just quietly stops meaning what the field says. Say so once,
		// at boot, naming the pool and axis, rather than leaving an operator to wonder why 0.65 stopped being 65%.
		constexpr double regen_weight_sum_epsilon = 0.001;

		[[nodiscard]] regen_weights read_regen_weights(const nlohmann::json& obj, const regen_weights& fallback,
		                                               std::string_view pool, std::string_view axis)
		{
			regen_weights weights;
			weights.terms = read_terms(obj, fallback.terms);
			double sum = 0.0;
			for (const auto& [term, share] : weights.terms)
			{
				sum += share;
			}
			if (std::abs(sum - 1.0) > regen_weight_sum_epsilon)
			{
				hb::log::warning("combat config: regen.{}.{} weights sum to {:.3f}, not 1.0 - the shares no longer "
				                 "read as percentages of the cap (the total is still clamped to it)",
				                 pool, axis, sum);
			}
			return weights;
		}

	} // namespace

	std::optional<int> stat_term_value(std::string_view term, const stat_block& stats)
	{
		if (term == "str") return stats.strength;
		if (term == "vit") return stats.vitality;
		if (term == "dex") return stats.dexterity;
		if (term == "int") return stats.intelligence;
		if (term == "mag") return stats.magic;
		if (term == "spi") return stats.spirit;
		if (term == "agi") return stats.agility;
		if (term == "level") return stats.level;
		return std::nullopt;
	}

	int pool_formula::evaluate(const stat_block& stats) const
	{
		double sum = 0.0;
		for (const auto& [term, multiplier] : terms)
		{
			const std::optional<int> value = stat_term_value(term, stats);
			if (!value.has_value())
			{
				continue; // unrecognized (parse already warned); contributes nothing
			}
			sum += static_cast<double>(*value) * multiplier;
		}
		// floor to match the original's integer math, and never let a pool drop below 1
		return std::max(1, static_cast<int>(std::floor(sum)));
	}

	combat_config parse_combat_config(const nlohmann::json& combat)
	{
		combat_config config;
		// pool weights: each stat contributes its share of the pool (HP is VIT-major, MP MAG-major, SP Spirit-major),
		// plus a flat per-Level bonus so leveling alone still grows the pools. Fully data-driven from worldserver.json.
		config.max_hp.terms = {{"vit", 3.0}, {"str", 1.8}, {"spi", 1.2}, {"level", 2.0}};
		config.max_mp.terms = {{"mag", 3.0}, {"int", 1.0}, {"spi", 1.0}, {"level", 2.0}};
		config.max_sp.terms = {{"spi", 3.0}, {"str", 0.5}, {"vit", 1.0}, {"level", 2.0}};
		// per-pool regen defaults {interval_min_ms, interval_max_ms, amount_min, amount_max, amount_bonus_max,
		// interval_cut_max}. SP regenerates faster + heavier (boosted) since running drains it.
		config.regen_hp = {11000, 19000, 2, 5, 2.0, 0.40};
		config.regen_mp = {15000, 25000, 1, 3, 2.0, 0.40};
		config.regen_sp = {6000, 10000, 5, 9, 2.0, 0.20};
		// WHO DRIVES EACH POOL'S TWO REGEN AXES (see regen_weights). Shares are percentages of that axis's cap
		// and sum to 1.0.
		//
		// MP is the authored one: MAG 65% of the amount and Spirit 25%, with the remaining 10% in INT and level
		// (the user's ruling, .claude/design/decisions/progression-and-stats.md). The INTERVAL map is that map with MAG
		// and Spirit SWAPPED - so Spirit leads the frequency in exactly the proportion MAG leads the amount,
		// which is the whole "Spirit controls both, but more on the frequency" rule in one readable line. INT
		// takes slightly more of the 10% than level does because INT is SPENT from the level-up pool - a point
		// the player chose not to put in MAG - while a level arrives on its own; a chosen stat should pay a
		// little better than an inevitable one.
		config.regen_mp.amount.terms = {{"mag", 0.65}, {"spi", 0.25}, {"int", 0.06}, {"level", 0.04}};
		config.regen_mp.interval.terms = {{"spi", 0.65}, {"mag", 0.25}, {"int", 0.06}, {"level", 0.04}};
		// HP and SP are seeded to reproduce their PRE-MAP behaviour exactly, not rebalanced: the maps are a new
		// vocabulary here, not a new curve. HP's old rule was "VIT alone scales the amount; VIT and Spirit each
		// cut the interval by up to interval_cut_max", and {vit 0.5, spi 0.5} against the now-doubled 0.40 cut is
		// that same arithmetic for every possible stat pair. SP's only regen stat is Spirit, so it is a one-entry
		// map against an UNdoubled 0.20 cut - which is likewise exactly what it did before. A single-stat pool
		// needs no special case: there is simply nothing else in the map to share with.
		config.regen_hp.amount.terms = {{"vit", 1.0}};
		config.regen_hp.interval.terms = {{"vit", 0.5}, {"spi", 0.5}};
		config.regen_sp.amount.terms = {{"spi", 1.0}};
		config.regen_sp.interval.terms = {{"spi", 1.0}};

		if (!combat.is_object())
		{
			return config;
		}

		// hand-combat block: bare-hand base damage + the (hand-only) critical reach. Weapon stats are separate
		// once items land. Tolerant of a missing block (keeps the defaults).
		if (combat.contains("hand") && combat["hand"].is_object())
		{
			const auto& hand = combat["hand"];
			if (hand.contains("base_damage") && hand["base_damage"].is_object())
			{
				config.hand_damage_min = hand["base_damage"].value("min", config.hand_damage_min);
				config.hand_damage_max = hand["base_damage"].value("max", config.hand_damage_max);
			}
			config.crit_attack_range = hand.value("crit_attack_range", config.crit_attack_range);
		}
		config.attack_swing_ms = combat.value("attack_swing_ms", config.attack_swing_ms);
		config.dash_flat_bonus = combat.value("dash_flat_bonus", config.dash_flat_bonus);
		config.critical_flat_bonus = combat.value("critical_flat_bonus", config.critical_flat_bonus);
		config.corpse_linger_seconds = combat.value("corpse_linger_seconds", config.corpse_linger_seconds);
		if (combat.contains("max_hp")) config.max_hp = read_formula(combat["max_hp"], config.max_hp);
		if (combat.contains("max_mp")) config.max_mp = read_formula(combat["max_mp"], config.max_mp);
		if (combat.contains("max_sp")) config.max_sp = read_formula(combat["max_sp"], config.max_sp);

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
			const auto read_pool = [](const nlohmann::json& pool, regen_config& out, std::string_view name)
			{
				if (!pool.is_object())
				{
					return;
				}
				out.interval_min_ms = pool.value("interval_min_ms", out.interval_min_ms);
				out.interval_max_ms = pool.value("interval_max_ms", out.interval_max_ms);
				out.amount_min = pool.value("amount_min", out.amount_min);
				out.amount_max = pool.value("amount_max", out.amount_max);
				out.amount_bonus_max = pool.value("amount_bonus_max", out.amount_bonus_max);
				const double seeded_interval_cut_max = out.interval_cut_max;
				out.interval_cut_max = pool.value("interval_cut_max", out.interval_cut_max);
				// the two {stat: share} maps. Absent = keep the seeded split, so an older worldserver.json that
				// predates the maps still runs, on the numbers this build seeds rather than on an empty map.
				if (pool.contains("amount"))
				{
					out.amount = read_regen_weights(pool["amount"], out.amount, name, "amount");
				}
				if (pool.contains("interval"))
				{
					out.interval = read_regen_weights(pool["interval"], out.interval, name, "interval");
				}
				// THE ONE FIELD WHOSE MEANING MOVED. interval_cut_max used to be applied once PER regen stat, so a
				// two-stat pool reached twice it; with the weight maps it is the TOTAL, and the seeded values for
				// the two-stat pools doubled to match. A worldserver.json written before the maps therefore carries
				// a number that now buys HALF what it used to, and it fails silently - as a pool that regenerates a
				// little less often than whoever tuned it intended.
				//
				// The stale config cannot be spotted by a missing weight map, because config::load_or_create fills
				// missing keys from the defaults before this ever sees the json: an old file arrives here already
				// wearing this build's maps, with only its own interval_cut_max surviving. So the fingerprint is
				// the VALUE - a multi-stat pool authored below what this build seeds - which is also the honest
				// thing to say to an operator who lowered it deliberately.
				if (out.interval.terms.size() > 1 && out.interval_cut_max < seeded_interval_cut_max)
				{
					hb::log::warning("combat config: regen.{} authors interval_cut_max {:.2f}, below the {:.2f} "
					                 "this build seeds. That field is now the TOTAL cut across the pool's stats, "
					                 "not a per-stat one - if this config predates the regen weight maps, double "
					                 "it to keep the old behaviour. Using it as written.",
					                 name, out.interval_cut_max, seeded_interval_cut_max);
				}
			};
			if (regen.contains("hp")) read_pool(regen["hp"], config.regen_hp, "hp");
			if (regen.contains("mp")) read_pool(regen["mp"], config.regen_mp, "mp");
			if (regen.contains("sp")) read_pool(regen["sp"], config.regen_sp, "sp");
		}
		if (combat.contains("stat_caps") && combat["stat_caps"].is_object())
		{
			const auto& caps = combat["stat_caps"];
			config.stat_cap_per = caps.value("per_stat", config.stat_cap_per);
			config.stat_cap_total = caps.value("total", config.stat_cap_total);
		}
		// the two PvP damage gates (traveler immunity + the civilian opt-out). Both symmetric, both default
		// on; an operator can lift either without a rebuild. Creature combat ignores them entirely.
		if (combat.contains("pvp") && combat["pvp"].is_object())
		{
			const auto& pvp = combat["pvp"];
			config.pvp.traveler_immunity = pvp.value("traveler_immunity", config.pvp.traveler_immunity);
			config.pvp.civilian_immunity = pvp.value("civilian_immunity", config.pvp.civilian_immunity);
		}
		// the criminal brand: how long an aggression mark exempts a retaliator, how far one kill moves the
		// counter, and whether dying sheds a count. A non-positive window would make every retaliation a crime,
		// so it is floored at zero and a negative authored value is refused with a warning rather than silently
		// inverting the rule.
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
		// the spell-outcome dials (see spell_tuning). Every one is RANGE-CHECKED and a bad value KEEPS THE
		// SEEDED ONE with a warning rather than being clamped silently, for the reason the criminal block gives:
		// a number that quietly became something else is a tuning session spent chasing the wrong dial. The
		// bounds are not taste - each one names an outcome that would be a bug rather than a balance choice.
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
			const int summon_lifetime = spells.value("summon_default_lifetime_ms",
			                                         config.spells.summon_default_lifetime_ms);
			if (summon_lifetime <= 0)
			{
				// A non-positive FALLBACK is the permanent-summon accumulation the cap exists to prevent, read
				// from the other end: an un-authored row would retire on the tick it was conjured, or never.
				hb::log::warning("combat config: combat.spells.summon_default_lifetime_ms must be positive (got "
				                 "{}) - keeping {}",
				                 summon_lifetime, config.spells.summon_default_lifetime_ms);
			}
			else
			{
				config.spells.summon_default_lifetime_ms = summon_lifetime;
			}
			const int placement_radius = spells.value("summon_placement_radius_tiles",
			                                          config.spells.summon_placement_radius_tiles);
			if (placement_radius <= 0)
			{
				// A radius of 0 searches no tiles at all, so every summon cast would be refused at the gate on
				// perfectly open ground - a spell switched off by a number that reads like a tight setting.
				// summon_max_per_caster 0 is the honest way to disable summoning and says so in its own name.
				hb::log::warning("combat config: combat.spells.summon_placement_radius_tiles must be positive "
				                 "(got {}) - keeping {}",
				                 placement_radius, config.spells.summon_placement_radius_tiles);
			}
			else
			{
				config.spells.summon_placement_radius_tiles = placement_radius;
			}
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
				// Above 1.0 stands a player up past their own maximum, which no other path in the server can
				// do; at or below 0 the floor of 1 hp makes the spell raise people at one hit point, which
				// reads in play as a bug rather than as a hard setting.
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
		// STR melee scaling + percentage defense mitigation (the 80% cap lives here so it retunes without a rebuild)
		config.str_damage_bonus_max = combat.value("str_damage_bonus_max", config.str_damage_bonus_max);
		if (combat.contains("defense") && combat["defense"].is_object())
		{
			const auto& defense = combat["defense"];
			config.defense_k = defense.value("k", config.defense_k);
			config.defense_cap = std::clamp(defense.value("cap", config.defense_cap), 0.0, 1.0);
		}
		return config;
	}

} // namespace hb::server
