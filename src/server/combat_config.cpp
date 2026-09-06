#include "combat_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace hb::server
{

namespace
{

constexpr std::array<std::string_view, 8> known_terms{"str", "vit", "dex", "int", "mag", "spi", "agi", "level"};

[[nodiscard]] bool is_known_term(const std::string& key)
{
	return std::find(known_terms.begin(), known_terms.end(), key) != known_terms.end();
}

// reads a {term: multiplier} object into a pool_formula, skipping (with a warning) unknown stat terms,
// non-numeric values, and negative multipliers. Returns the fallback if the object yields no valid term.
[[nodiscard]] pool_formula read_formula(const nlohmann::json& obj, const pool_formula& fallback)
{
	if (!obj.is_object())
	{
		return fallback;
	}
	pool_formula formula;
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
		formula.terms[key] = multiplier;
	}
	return formula.terms.empty() ? fallback : formula;
}

} // namespace

int pool_formula::evaluate(const stat_block& stats) const
{
	double sum = 0.0;
	for (const auto& [term, multiplier] : terms)
	{
		int value = 0;
		if (term == "str") value = stats.strength;
		else if (term == "vit") value = stats.vitality;
		else if (term == "dex") value = stats.dexterity;
		else if (term == "int") value = stats.intelligence;
		else if (term == "mag") value = stats.magic;
		else if (term == "spi") value = stats.spirit;
		else if (term == "agi") value = stats.agility;
		else if (term == "level") value = stats.level;
		else continue; // unrecognized (parse already warned); contributes nothing
		sum += static_cast<double>(value) * multiplier;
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
	config.regen_hp = {11000, 19000, 2, 5, 2.0, 0.20};
	config.regen_mp = {15000, 25000, 1, 3, 2.0, 0.20};
	config.regen_sp = {6000, 10000, 5, 9, 2.0, 0.20};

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
		const auto read_pool = [](const nlohmann::json& pool, regen_config& out)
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
			out.interval_cut_max = pool.value("interval_cut_max", out.interval_cut_max);
		};
		if (regen.contains("hp")) read_pool(regen["hp"], config.regen_hp);
		if (regen.contains("mp")) read_pool(regen["mp"], config.regen_mp);
		if (regen.contains("sp")) read_pool(regen["sp"], config.regen_sp);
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
