#include "combat_config.h"

#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace hb::server
{

	// parse_combat_config's readers: this file implements free functions only, and none of these is shared.
	namespace
	{

		// A key is known exactly when stat_term_value can resolve it - the vocabulary is defined there and read
		// here, so the parser can never accept a term the evaluators go on to ignore.
		[[nodiscard]] bool is_known_term(const std::string& key)
		{
			return stat_term_value(key, stat_block{}).has_value();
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

		[[nodiscard]] regen_weights read_regen_weights(const nlohmann::json& obj, const regen_weights& fallback,
		                                               std::string_view pool, std::string_view axis)
		{
			// A bad sum is warned about once at boot rather than silently changing what the field means.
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

		// Appends `path` + key for each key of `parent[name]` (of `parent` itself when `name` is empty) that
		// `known` does not list. A missing or non-object child adds nothing: the parser keeps its defaults.
		void collect_unknown_keys(const nlohmann::json& parent, std::string_view name, std::string_view path,
		                          std::span<const std::string_view> known, std::vector<std::string>& unknown)
		{
			const nlohmann::json* scope = &parent;
			if (!name.empty())
			{
				const auto child = parent.find(name);
				if (child == parent.end())
				{
					return;
				}
				scope = &*child;
			}
			if (!scope->is_object())
			{
				return;
			}
			for (auto it = scope->begin(); it != scope->end(); ++it)
			{
				if (std::find(known.begin(), known.end(), it.key()) == known.end())
				{
					unknown.push_back(std::string{path} + it.key());
				}
			}
		}

	} // namespace

	std::vector<std::string> unknown_combat_keys(const nlohmann::json& combat)
	{
		// THE KEYS parse_combat_config READS, one list per object. The pool formulas and the regen amount /
		// interval maps are not here: they are stat-term maps, and read_terms already warns on those.
		static constexpr std::array<std::string_view, 21> combat_keys = {
			"hand",      "attack_swing_ms", "dash_flat_bonus", "critical_flat_bonus",  "corpse_linger_seconds",
			"max_hp",    "max_mp",          "max_sp",          "hunger_max",           "stamina",
			"regen",     "stat_caps",       "pvp",             "criminal",             "spells",
			"defense",   "str_damage_bonus_max",               "creature_min_sight_range_tiles",
			"creature_post_retry_seconds",        "creature_chase_give_up_seconds",
			"creature_give_up_ignore_seconds"};
		static constexpr std::array<std::string_view, 2> hand_keys = {"base_damage", "crit_attack_range"};
		static constexpr std::array<std::string_view, 2> base_damage_keys = {"min", "max"};
		static constexpr std::array<std::string_view, 4> stamina_keys = {"run_cost_per_tile", "hunger_percent_per_stamina",
		                                                                 "regen_hunger_percent", "regen_pause_seconds"};
		static constexpr std::array<std::string_view, 3> regen_keys = {"hp", "mp", "sp"};
		static constexpr std::array<std::string_view, 8> regen_pool_keys = {
			"interval_min_ms",  "interval_max_ms",  "amount_min", "amount_max",
			"amount_bonus_max", "interval_cut_max", "amount",     "interval"};
		static constexpr std::array<std::string_view, 2> stat_caps_keys = {"per_stat", "total"};
		static constexpr std::array<std::string_view, 2> pvp_keys = {"traveler_immunity", "civilian_immunity"};
		static constexpr std::array<std::string_view, 3> criminal_keys = {"mutual_combat_window_seconds", "brand_per_kill",
		                                                                  "decay_on_death"};
		static constexpr std::array<std::string_view, 9> spells_keys = {
			"summon_max_per_caster",        "summon_default_lifetime_ms", "summon_placement_radius_tiles",
			"summon_follow_distance_tiles", "summon_leash_tiles",         "summon_retarget_delay_ms",
			"summon_defends_summoner",      "resurrect_hp_fraction",      "resurrect_offer_ms"};
		static constexpr std::array<std::string_view, 2> defense_keys = {"k", "cap"};

		std::vector<std::string> unknown;
		if (!combat.is_object())
		{
			return unknown;
		}
		collect_unknown_keys(combat, "", "", combat_keys, unknown);
		collect_unknown_keys(combat, "hand", "hand.", hand_keys, unknown);
		if (combat.contains("hand") && combat["hand"].is_object())
		{
			collect_unknown_keys(combat["hand"], "base_damage", "hand.base_damage.", base_damage_keys, unknown);
		}
		collect_unknown_keys(combat, "stamina", "stamina.", stamina_keys, unknown);
		collect_unknown_keys(combat, "regen", "regen.", regen_keys, unknown);
		if (combat.contains("regen") && combat["regen"].is_object())
		{
			for (const std::string_view pool : regen_keys)
			{
				collect_unknown_keys(combat["regen"], pool, "regen." + std::string{pool} + ".", regen_pool_keys,
				                     unknown);
			}
		}
		collect_unknown_keys(combat, "stat_caps", "stat_caps.", stat_caps_keys, unknown);
		collect_unknown_keys(combat, "pvp", "pvp.", pvp_keys, unknown);
		collect_unknown_keys(combat, "criminal", "criminal.", criminal_keys, unknown);
		collect_unknown_keys(combat, "spells", "spells.", spells_keys, unknown);
		collect_unknown_keys(combat, "defense", "defense.", defense_keys, unknown);
		return unknown;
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
		// Who drives each pool's regen axes (see regen_weights), shares summing to 1.0; MP's interval map is its
		// amount map with MAG and Spirit swapped (decisions/server-tuning.md).
		config.regen_mp.amount.terms = {{"mag", 0.65}, {"spi", 0.25}, {"int", 0.06}, {"level", 0.04}};
		config.regen_mp.interval.terms = {{"spi", 0.65}, {"mag", 0.25}, {"int", 0.06}, {"level", 0.04}};
		// HP and SP are seeded to reproduce their pre-map behaviour exactly, not rebalanced
		// (decisions/server-tuning.md).
		config.regen_hp.amount.terms = {{"vit", 1.0}};
		config.regen_hp.interval.terms = {{"vit", 0.5}, {"spi", 0.5}};
		config.regen_sp.amount.terms = {{"spi", 1.0}};
		config.regen_sp.interval.terms = {{"spi", 1.0}};

		if (!combat.is_object())
		{
			return config;
		}
		// A key nothing reads is a setting that silently does nothing (three were found by hand before this).
		for (const std::string& key : unknown_combat_keys(combat))
		{
			hb::log::warning("combat config: unknown key 'combat.{}' - nothing reads it, check the spelling and "
			                 "nesting",
			                 key);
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
				// interval_cut_max is a TOTAL across a pool's stats, so older configs hold half: detected by VALUE
				// (missing keys are pre-filled from doubled defaults; decisions/server-tuning.md).
				if (out.interval.terms.size() > 1 && out.interval_cut_max < seeded_interval_cut_max)
				{
					hb::log::warning("combat config: regen.{} authors interval_cut_max {:.2f}, below the {:.2f} "
					                 "this build seeds. That field is now the TOTAL cut across the pool's stats, "
					                 "not a per-stat one - if this config predates the regen weight maps, double "
					                 "it to keep the old behaviour. Using it as written.",
					                 name, out.interval_cut_max, seeded_interval_cut_max);
				}
			};
			if (regen.contains("hp"))
				read_pool(regen["hp"], config.regen_hp, "hp");
			if (regen.contains("mp"))
				read_pool(regen["mp"], config.regen_mp, "mp");
			if (regen.contains("sp"))
				read_pool(regen["sp"], config.regen_sp, "sp");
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

		// UNKNOWN KEYS: the default block has none, and a stray key is named with its full path at any depth.
		check(unknown_combat_keys(default_combat).empty(), "combat config: the default block has no unknown key");
		const nlohmann::json stray = {{"hand_damage", 5},
		                              {"hand", {{"base_damage", {{"min", 1}, {"maximum", 5}}}}},
		                              {"regen", {{"mp", {{"interval_ms", 1000}}}, {"rage", nlohmann::json::object()}}},
		                              {"max_hp", {{"vit", 3.0}}}};
		const std::vector<std::string> named = unknown_combat_keys(stray);
		const auto names = [&named](std::string_view key)
		{
			return std::find(named.begin(), named.end(), key) != named.end();
		};
		constexpr std::size_t stray_key_count = 4;
		check(named.size() == stray_key_count && names("hand_damage") && names("hand.base_damage.maximum") &&
		          names("regen.mp.interval_ms") && names("regen.rage"),
		      "combat config: each stray key is named by its path, and a stat-term map is left to its own check");
		check(unknown_combat_keys(nlohmann::json::array()).empty(),
		      "combat config: a non-object block names nothing");
		// an unknown key changes nothing else: the stray block still parses its one real value
		check(parse_combat_config(stray).max_hp.terms.size() == 1, "combat config: unknown keys do not stop the parse");
		return check.ok();
	}
#endif

} // namespace hb::server
