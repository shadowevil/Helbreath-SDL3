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

constexpr std::array<std::string_view, 7> known_terms{"str", "vit", "dex", "int", "mag", "chr", "level"};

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
		else if (term == "chr") value = stats.charisma;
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
	// defaults mirror the verified original formulas (AngelicXXX item bonuses + the curse term excluded)
	config.max_hp.terms = {{"vit", 3.0}, {"level", 2.0}, {"str", 0.5}};
	config.max_mp.terms = {{"mag", 2.0}, {"level", 2.0}, {"int", 0.5}};
	config.max_sp.terms = {{"str", 2.0}, {"level", 2.0}};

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

	if (combat.contains("regen") && combat["regen"].is_object())
	{
		const auto& regen = combat["regen"];
		config.regen_hp_interval_ms = regen.value("hp_interval_ms", config.regen_hp_interval_ms);
		config.regen_mp_interval_ms = regen.value("mp_interval_ms", config.regen_mp_interval_ms);
		config.regen_sp_interval_ms = regen.value("sp_interval_ms", config.regen_sp_interval_ms);
	}
	if (combat.contains("stat_caps") && combat["stat_caps"].is_object())
	{
		const auto& caps = combat["stat_caps"];
		config.stat_cap_per = caps.value("per_stat", config.stat_cap_per);
		config.stat_cap_total = caps.value("total", config.stat_cap_total);
	}
	return config;
}

} // namespace hb::server
