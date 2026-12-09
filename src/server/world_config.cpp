#include "world_config.h"

#include "shared/game/attack_reach.h"
#include "shared/net/ports.h"
#include "shared/net/protocol.h"
#include "shared/util/database_config.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"
#include "shared/util/version.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string_view>
#include <system_error>
#include <unordered_map>

namespace hb::server
{

	// The table's row builders and bounds: free functions no other file calls.
	namespace
	{

		namespace config = hb::shared::config;
		using config::key_spec;
		using config::reload_class;
		using config::value_kind;

		// --- bounds the rows share; each is a sanity limit on a hand-edited file, not a tested engine limit ---
		constexpr double port_low = 1.0;
		constexpr double port_high = 65535.0;
		constexpr double one_hour_seconds = 3600.0;
		constexpr double one_day_seconds = 86400.0;
		constexpr double one_hour_ms = 3'600'000.0;
		constexpr double one_day_ms = 86'400'000.0;
		constexpr double one_day_minutes = 1440.0;
		constexpr double whole = 1.0;           // a fraction or a chance tops out here
		constexpr double percent_whole = 100.0; // and a percent here
		constexpr double hand_str_per_side_high = 100.0; // the bare-hand die key's ceiling (1999 uses 12)
		constexpr double str_damage_per_point_high = 0.01; // HB-0873: five times 1999's STR / 500, the key's ceiling
		constexpr double amount_high = 1'000'000.0;  // points, damage, counts
		constexpr double block_skill_bonus_high = 1000.0; // a shield's block may be raised up to ten-fold by skill
		constexpr double factor_low = 0.01;          // a factor that divides may not be zero
		constexpr double factor_high = 1000.0;
		constexpr double tiles_high = 200.0;         // no map distance is longer
		constexpr double view_tiles_high = 30.0;     // the bound on a sight or summon radius (not a streaming radius)
		constexpr double regen_interval_low_ms = 500.0; // the regen tick's own floor
		constexpr double combat_pause_high_seconds = 60.0; // past a minute the HP regen would seem broken
		constexpr double regen_full_low_seconds = 0.5; // a refill is never quicker than the interval's own floor
		constexpr double weight_high = 1000.0;       // a pool-formula multiplier
		constexpr double crit_range_high = 6.0;
		// A bow cannot outreach the shared attack circle (shared/game/attack_reach.h).
		constexpr double ranged_range_high = static_cast<double>(hb::shared::game::attack_reach_tiles);
		constexpr double ranged_exponent_high = 10.0; // past it the curve is a cliff at max range
		constexpr double drop_chance_multiplier_high = 100.0; // HB-0875: a 0.01 chance made certain, and no further
		constexpr double drop_ring_limit_high = 12.0;          // HB-0875: 25 x 25 tiles, past any boss's pass count
		constexpr double drop_secondary_delay_high_ms = 30'000.0; // HB-0875: past it the corpse would seem stuck
		constexpr double swing_low_ms = 100.0;
		constexpr double poison_tick_low_ms = 1000.0; // HB-0840 G.5: a weapon poison ticks at most once a second
		constexpr double swing_high_ms = 5000.0;
		constexpr double creature_rest_low_seconds = 0.1; // below it a creature swings every other tick
		constexpr double activation_percent_low = 100.0;  // below the view range creatures would pop in
		constexpr double activation_percent_high = 400.0;
		constexpr double players_high = 100'000.0;
		constexpr double level_high = 10'000.0;
		// A stat travels as a u16 (world_enter_response.stats, stats_updated): no cap above it can be shown (HB-0313).
		constexpr double stat_cap_per_high = static_cast<double>(std::numeric_limits<std::uint16_t>::max());
		constexpr double shop_rate_high = 10.0;
		constexpr double experience_base_high = 1.0e9;
		constexpr double chat_period_low_seconds = 0.1;
		constexpr double link_cache_low_seconds = 1.0; // 0 would read the database on every hover
		constexpr double state_save_low_seconds = 5.0; // below it every script state file is rewritten near constantly
		constexpr double statistics_flush_low_seconds = 5.0; // below it every online statistics is rewritten near constantly
		constexpr double statistics_sessions_kept_high = 100.0; // each kept session is a whole block in the player's file
		constexpr double statistics_push_low_seconds = 1.0;  // play time moves in whole seconds: faster shows nothing new
		constexpr double statistics_push_high_seconds = 60.0; // past a minute an open tab reads as stale
		constexpr double ground_lifetime_low_ms = 1000.0;
		// The limit's top (user, 2026-10-14): what one inventory snapshot frame carries (HB-0282).
		constexpr double bag_slots_high = static_cast<double>(hb::shared::net::max_inventory_items);
		// HB-0537: the buy-back cap's top is the rows one shop message carries in its u8 count.
		static_assert(hb::shared::net::max_shop_sold <= std::numeric_limits<std::uint8_t>::max() &&
		                  world_config::default_buyback_pool_max <= static_cast<int>(hb::shared::net::max_shop_sold),
		              "the buy-back cap must fit the shop message's sold rows");
		// A stat cap below what a level-1 character can reach (base + every creation point, e.g. after a reset spends its
		// pool on one stat) would refuse that character.
		constexpr double stat_cap_per_low =
			static_cast<double>(hb::shared::net::character_stat_base + hb::shared::net::character_creation_points);

		// The keys a reload treats specially.
		constexpr std::string_view stat_cap_per_path = "combat.stat_caps.per_stat";
		constexpr std::string_view max_level_path = "experience.max_level";
		constexpr std::string_view points_per_level_path = "experience.points_per_level";

		[[nodiscard]] key_spec make_key(std::string_view path, value_kind kind, nlohmann::json fallback,
		                                reload_class reload, std::string_view description)
		{
			key_spec spec;
			spec.path = std::string(path);
			spec.kind = kind;
			spec.fallback = std::move(fallback);
			spec.reload = reload;
			spec.description = std::string(description);
			return spec;
		}

		[[nodiscard]] key_spec integer_key(std::string_view path, std::int64_t fallback, double low, double high,
		                                   reload_class reload, std::string_view description,
		                                   std::string_view unit = {})
		{
			key_spec spec = make_key(path, value_kind::integer, fallback, reload, description);
			spec.low = low;
			spec.high = high;
			spec.unit = std::string(unit);
			return spec;
		}

		[[nodiscard]] key_spec number_key(std::string_view path, double fallback, double low, double high,
		                                  reload_class reload, std::string_view description, std::string_view unit = {})
		{
			key_spec spec = make_key(path, value_kind::number, fallback, reload, description);
			spec.low = low;
			spec.high = high;
			spec.unit = std::string(unit);
			return spec;
		}

		[[nodiscard]] key_spec switch_key(std::string_view path, bool fallback, reload_class reload,
		                                  std::string_view description)
		{
			return make_key(path, value_kind::boolean, fallback, reload, description);
		}

		[[nodiscard]] key_spec text_key(std::string_view path, nlohmann::json fallback, reload_class reload,
		                                std::string_view description)
		{
			return make_key(path, value_kind::text, std::move(fallback), reload, description);
		}

		// A {stat, level or base: number} map in the formula vocabulary; base is a flat amount added before flooring.
		[[nodiscard]] key_spec stat_map_key(std::string_view path, const std::unordered_map<std::string, double>& terms,
		                                    double high, reload_class reload, std::string_view description)
		{
			key_spec spec = make_key(path, value_kind::number_map, terms, reload, description);
			spec.low = 0.0;
			spec.high = high;
			spec.map_terms = {"str", "vit", "dex", "int", "mag", "spi", "agi", "level", "base"};
			return spec;
		}

		[[nodiscard]] key_spec weights_key(std::string_view path, std::span<const double> weights,
		                                   std::string_view description)
		{
			key_spec spec = make_key(path, value_kind::number_list, std::vector<double>(weights.begin(), weights.end()),
			                         reload_class::live, description);
			spec.low = 0.0;
			spec.high = amount_high;
			spec.list_size = weights.size();
			return spec;
		}

		// The lower bound itself is not allowed.
		[[nodiscard]] key_spec above(key_spec spec)
		{
			spec.low_exclusive = true;
			return spec;
		}

		// Applies on reload to things made after it; `scope` names them.
		[[nodiscard]] key_spec for_new(key_spec spec, std::string_view scope)
		{
			spec.reload = reload_class::new_only;
			spec.new_scope = std::string(scope);
			return spec;
		}

		// A per-mille shop rate as the number the file holds (1150 -> 1.15), and back, rounded to 0.001.
		[[nodiscard]] double rate_of(std::int32_t per_mille)
		{
			return static_cast<double>(per_mille) / static_cast<double>(hb::shared::game::shop_per_mille_unit);
		}

		[[nodiscard]] std::int32_t per_mille_of(double rate)
		{
			return static_cast<std::int32_t>(
				std::llround(rate * static_cast<double>(hb::shared::game::shop_per_mille_unit)));
		}

		void add_process_keys(std::vector<key_spec>& keys)
		{
			keys.push_back(text_key("bind_address", "0.0.0.0", reload_class::restart,
			                        "The interface both listeners bind; 0.0.0.0 is every interface."));
			keys.push_back(integer_key("port", hb::shared::net::game_server_port, port_low, port_high,
			                           reload_class::restart, "The port game clients connect to."));
			keys.push_back(integer_key("interserver_port", hb::shared::net::world_interserver_port, port_low, port_high,
			                           reload_class::restart, "The login server's private link; never client-facing."));
			keys.push_back(integer_key("max_players", static_cast<std::int64_t>(world_config{}.max_players), 1.0,
			                           players_high, reload_class::live,
			                           "Most players in the world at once; a full world refuses new entries only."));
			keys.push_back(text_key("assets_dir", ".", reload_class::restart,
			                        "Where db/ and maps/ are read from; . is the server's own folder."));

			config::append_database_keys(keys, hb::shared::channel());
#ifdef DEF_CLAUDE_TESTING
			// Measurement overrides app.cpp reads on a Debug build; never written to the file.
			key_spec testing = make_key("claude_testing_persistence", value_kind::block, nlohmann::json{},
			                            reload_class::restart, "Debug measurement overrides.");
			testing.in_template = false;
			keys.push_back(std::move(testing));
#endif
		}

		void add_regen_keys(std::vector<key_spec>& keys, std::string_view pool, const regen_config& seeded)
		{
			const std::string prefix = std::format("combat.regen.{}.", pool);
			keys.push_back(integer_key(prefix + "interval_ms", seeded.interval_ms, regen_interval_low_ms, one_hour_ms,
			                           reload_class::live,
			                           "The fixed wait between regen ticks; a wait already running finishes first.", "ms"));
			keys.push_back(number_key(prefix + "empty_to_full_seconds", seeded.empty_to_full_seconds, regen_full_low_seconds,
			                          one_day_seconds, reload_class::live,
			                          "How long the pool takes to refill from empty at Spirit 10, the base stat; at least "
			                          "the interval.",
			                          "seconds"));
			keys.push_back(number_key(prefix + "empty_to_full_seconds_max_spirit", seeded.empty_to_full_seconds_max_spirit,
			                          regen_full_low_seconds, one_day_seconds, reload_class::live,
			                          "The same refill time at the Spirit cap (combat.stat_caps.per_stat); Spirit between "
			                          "the two is blended in a straight line. At least the interval.",
			                          "seconds"));
			keys.push_back(number_key(prefix + "tick_variety_percent", seeded.tick_variety_percent, 0.0, percent_whole,
			                          reload_class::live,
			                          "Each tick restores the average share of the pool, plus or minus up to this percent "
			                          "of it (50 = from half to one and a half times); the average is unchanged.",
			                          "percent"));
			if (pool == "hp")
			{
				keys.push_back(number_key(prefix + "combat_pause_seconds", combat_config{}.hp_combat_pause_seconds, 0.0,
				                          combat_pause_high_seconds, reload_class::live,
				                          "After dealing or taking damage (poison and other damage over time included) the "
				                          "HP regen countdown freezes this long, then resumes where it stopped; 0 = no "
				                          "pause. MP and SP never pause.",
				                          "seconds"));
			}
		}

		// HB-0770: the physical blow rules (combat_stats_contract.md sect. 2.2).
		void add_physical_keys(std::vector<key_spec>& keys, const physical_rules& seeded)
		{
			keys.push_back(integer_key("combat.hit.chance_min_pct", seeded.chance_min_pct, 0.0, percent_whole,
			                           reload_class::live, "The least chance a blow has to hit, whatever the dodge.", "%"));
			keys.push_back(integer_key("combat.hit.chance_max_pct", seeded.chance_max_pct, 0.0, percent_whole,
			                           reload_class::live, "The most chance a blow has to hit; 100 = a sure hit.", "%"));
			keys.push_back(above(integer_key("combat.hit.ratio_scale", seeded.ratio_scale, 0.0, amount_high,
			                                 reload_class::live,
			                                 "Hit chance = hit ratio / dodge x this (equal ratio and dodge hit this often).",
			                                 "%")));
			keys.push_back(integer_key("combat.hit.base_hit_ratio", seeded.base_hit_ratio, 0.0, amount_high,
			                           reload_class::live, "The hit ratio every player swings with before skill and gear."));
			keys.push_back(integer_key("combat.hit.dex_bonus_above", seeded.dex_bonus_above, 0.0, stat_cap_per_high,
			                           reload_class::live, "DEX above this adds to hit ratio."));
			keys.push_back(number_key("combat.hit.dex_bonus_per_point", seeded.dex_bonus_per_point, 0.0, weight_high,
			                          reload_class::live, "Hit ratio per DEX point above the threshold."));
			keys.push_back(stat_map_key("combat.hit.dodge", seeded.dodge.terms, weight_high, reload_class::live,
			                            "Player dodge = sum of (stat, level or base) x weight, floored; gear adds to it and the total is at least 1."));
			keys.push_back(integer_key("combat.hit.dash_hit_ratio_bonus", seeded.dash_hit_ratio_bonus, 0.0, amount_high,
			                           reload_class::live, "Hit ratio a dash adds."));
			keys.push_back(integer_key("combat.hit.critical_hit_ratio_bonus", seeded.critical_hit_ratio_bonus, 0.0,
			                           amount_high, reload_class::live, "Hit ratio a melee critical adds."));
			keys.push_back(integer_key("combat.hit.bow_critical_hit_ratio_bonus", seeded.bow_critical_hit_ratio_bonus,
			                           0.0, amount_high, reload_class::live, "Hit ratio a critical bow shot adds."));
			keys.push_back(integer_key("combat.hit.behind_dodge_divisor", seeded.behind_dodge_divisor, 1.0, percent_whole,
			                           reload_class::live, "A blow from behind (both facing one way) divides dodge by this."));
			key_spec weights = make_key("combat.location.weights", value_kind::number_map, nlohmann::json::object(),
			                            reload_class::live,
			                            "How often each place is struck on a player; the shield joins only when one is "
			                            "worn, and the others share its part.");
			for (std::size_t at = 0; at < seeded.location_weights.size(); ++at)
			{
				const std::string name(hit_location_name(static_cast<hb::shared::game::hit_location>(at)));
				weights.fallback[name] = seeded.location_weights[at];
				weights.map_terms.push_back(name);
			}
			weights.low = 0.0;
			weights.high = amount_high;
			keys.push_back(std::move(weights));
			keys.push_back(integer_key("combat.location.shield_off_location_pct", seeded.shield_off_location_pct, 0.0,
			                           percent_whole, reload_class::live,
			                           "The share of a worn shield's defense that guards every other place struck.", "%"));
			keys.push_back(integer_key("combat.absorb.cap_pct", seeded.absorb_cap_pct, 0.0, percent_whole,
			                           reload_class::live, "The most of a blow item and status absorb take, together.",
			                           "%"));
			keys.push_back(integer_key("combat.defense.roll_min_pct", seeded.defense_roll_min_pct, 0.0, percent_whole,
			                           reload_class::live,
			                           "A blow's flat defense is rolled between this share of the cut and all of it.", "%"));
			keys.push_back(integer_key("combat.defense.flat_cap_pct", seeded.defense_flat_cap_pct, 0.0, percent_whole,
			                           reload_class::live, "The most of a blow's damage the flat defense can take.", "%"));
			keys.push_back(integer_key("combat.block.skill_bonus_pct", seeded.block_skill_bonus_pct, 0.0,
			                           block_skill_bonus_high, reload_class::live,
			                           "How much Shield skill raises a shield's own block chance at full skill.",
			                           "% of the shield's value"));
			keys.push_back(integer_key("combat.block.hard_cap_pct", seeded.block_hard_cap_pct, 0.0, percent_whole,
			                           reload_class::live, "The most block chance ever reaches, bonuses included.", "%"));
			keys.push_back(switch_key("combat.block.from_behind", seeded.block_from_behind, reload_class::live,
			                          "Whether a blow from behind can be blocked."));
			keys.push_back(integer_key("combat.critical.flat_min", seeded.critical_flat_min, 0.0, amount_high,
			                           reload_class::live, "The least flat damage a player's critical adds.", "HP"));
			keys.push_back(integer_key("combat.critical.flat_level_divisor", seeded.critical_flat_level_divisor, 1.0,
			                           amount_high, reload_class::live,
			                           "A player's critical adds level / this, when that beats the minimum."));
		}

		void add_combat_keys(std::vector<key_spec>& keys)
		{
			const combat_config seeded = parse_combat_config(nlohmann::json::object());
			keys.push_back(integer_key("combat.hand.damage_floor", seeded.hand_damage_floor, 0.0, amount_high,
			                           reload_class::live, "The least a bare-hand blow deals.", "HP"));
			keys.push_back(integer_key("combat.hand.str_per_damage_side", seeded.hand_str_per_damage_side, 1.0,
			                           hand_str_per_side_high, reload_class::live,
			                           "Bare hands roll one die with one side per this many points of STR.", "STR"));
			keys.push_back(integer_key("combat.hand.crit_attack_range", seeded.crit_attack_range, 1.0, crit_range_high,
			                           reload_class::live, "How far a critical strike reaches (a basic attack reaches 1).",
			                           "tiles"));
			keys.push_back(integer_key("combat.attack_swing_ms", seeded.attack_swing_ms, swing_low_ms, swing_high_ms,
			                           reload_class::live, "One melee swing, and the least time between two swings.",
			                           "ms"));
			keys.push_back(integer_key("combat.attack_swing_floor_ms", seeded.attack_swing_floor_ms, swing_low_ms,
			                           swing_high_ms, reload_class::live,
			                           "The shortest swing or bow shot an attack-speed affix can reach.", "ms"));
			keys.push_back(integer_key("combat.weapon_poison_tick_ms", seeded.weapon_poison_tick_ms, poison_tick_low_ms,
			                           one_hour_ms, reload_class::live,
			                           "How often a weapon's poison deals its damage, and the poisoned target gets a "
			                           "chance to shake it off.",
			                           "ms"));
			keys.push_back(integer_key("combat.damage_to_mana_cap_pct", seeded.damage_to_mana_cap_pct, 0.0, percent_whole,
			                           reload_class::live,
			                           "The most of a blow's damage that worn Mana Converting gear can return as mana, "
			                           "whatever the pieces add up to.",
			                           "%"));
			keys.push_back(integer_key("combat.full_swing.slowest_pct", seeded.full_swing_slowest_pct, 0.0,
			                           percent_whole, reload_class::live,
			                           "How much slower a melee swing is at half its weapon's STR requirement; the "
			                           "extra is all wind-up, and the swing is full again at the requirement.",
			                           "%"));
			keys.push_back(integer_key("combat.dash_flat_bonus", seeded.dash_flat_bonus, 0.0, amount_high,
			                           reload_class::live, "Flat damage added to a dash attack.", "HP"));
			keys.push_back(integer_key("combat.critical_strikes.cap_override", seeded.critical_strike_cap_override, 0.0,
			                           static_cast<double>(std::numeric_limits<std::uint8_t>::max()), reload_class::live,
			                           "Critical strikes every character may hold, at any level; 0 = one per 10 levels. "
			                           "It travels as a u8."));
			keys.push_back(switch_key("combat.critical_strikes.unlimited", seeded.critical_strikes_unlimited,
			                          reload_class::live,
			                          "Whether a critical strike costs nothing: the count stays at the cap."));
			keys.push_back(number_key("combat.corpse_linger_seconds", seeded.corpse_linger_seconds, 0.0,
			                          one_hour_seconds, reload_class::live,
			                          "How long a slain creature's body stays before it is removed.", "seconds"));
			keys.push_back(for_new(integer_key("combat.creature_min_sight_range_tiles",
			                                   seeded.creature_min_sight_range_tiles, 0.0, view_tiles_high,
			                                   reload_class::new_only,
			                                   "The least aggro radius an aggressive creature gets, whatever its "
			                                   "template says; 0 = no floor.",
			                                   "tiles"),
			                       "creatures spawned or reloaded after the change"));
			keys.push_back(above(number_key("combat.creature_post_retry_seconds", seeded.creature_post_retry_seconds, 0.0,
			                                one_hour_seconds, reload_class::live,
			                                "Seconds between a posted creature's tries at a post another body holds.",
			                                "seconds")));
			keys.push_back(above(number_key("combat.creature_chase_give_up_seconds",
			                                seeded.creature_chase_give_up_seconds, 0.0, one_hour_seconds,
			                                reload_class::live,
			                                "How long a chase the terrain offers no path for may go without progress.",
			                                "seconds")));
			keys.push_back(above(number_key("combat.creature_give_up_ignore_seconds",
			                                seeded.creature_give_up_ignore_seconds, 0.0, one_hour_seconds,
			                                reload_class::live,
			                                "How long a creature will not take back the target it gave up on.", "seconds")));
			keys.push_back(stat_map_key("combat.max_hp", seeded.max_hp.terms, weight_high, reload_class::live,
			                            "Max HP = sum of (stat, level or base) x weight, floored, at least 1."));
			keys.push_back(stat_map_key("combat.max_mp", seeded.max_mp.terms, weight_high, reload_class::live,
			                            "Max MP, the same way."));
			keys.push_back(stat_map_key("combat.max_sp", seeded.max_sp.terms, weight_high, reload_class::live,
			                            "Max SP, the same way."));
			keys.push_back(integer_key("combat.hunger_max", seeded.hunger_max, 1.0, amount_high, reload_class::live,
			                           "A full hunger bar.", "points"));
			keys.push_back(number_key("combat.stamina.run_cost_per_tile", seeded.run_stamina_per_tile, 0.0, weight_high,
			                          reload_class::live, "SP spent per tile run (0.5 = 1 SP per 2 tiles).", "SP"));
			keys.push_back(number_key("combat.stamina.hunger_percent_per_stamina", seeded.hunger_percent_per_stamina, 0.0,
			                          percent_whole, reload_class::live,
			                          "Percent of max hunger drained per SP spent running."));
			keys.push_back(number_key("combat.stamina.regen_hunger_percent", seeded.regen_hunger_percent, 0.0,
			                          percent_whole, reload_class::live,
			                          "Percent of max hunger a regen tick that restored anything costs, once."));
			keys.push_back(number_key("combat.stamina.regen_pause_seconds", seeded.run_regen_pause_seconds, 0.0,
			                          one_hour_seconds, reload_class::live, "How long SP regen pauses after a running step.",
			                          "seconds"));
			add_regen_keys(keys, "hp", seeded.regen_hp);
			add_regen_keys(keys, "mp", seeded.regen_mp);
			add_regen_keys(keys, "sp", seeded.regen_sp);
			keys.push_back(integer_key(stat_cap_per_path, seeded.stat_cap_per, stat_cap_per_low, stat_cap_per_high,
			                           reload_class::live,
			                           "The most one stat may hold. A reload never lowers it below what a character holds."));
			keys.push_back(number_key("combat.str_damage_per_point", seeded.str_damage_per_point, 0.0,
			                          str_damage_per_point_high, reload_class::live,
			                          "Melee damage multiplier per point of STR (0.002 = 1999's STR/500)."));
			keys.push_back(number_key("combat.agi_damage_bonus_max", seeded.agi_damage_bonus_max, 0.0, percent_whole,
			                          reload_class::live, "Bow damage bonus at the AGI cap (1.0 = +100%)."));
			add_physical_keys(keys, seeded.physical);
			keys.push_back(switch_key("combat.pvp.traveler_immunity", seeded.pvp.traveler_immunity, reload_class::live,
			                          "A traveler neither deals nor takes player damage."));
			keys.push_back(switch_key("combat.pvp.civilian_immunity", seeded.pvp.civilian_immunity, reload_class::live,
			                          "A civilian neither deals nor takes player damage."));
			keys.push_back(for_new(number_key("combat.criminal.mutual_combat_window_seconds",
			                                  seeded.criminal.mutual_combat_window_seconds, 0.0, one_day_seconds,
			                                  reload_class::new_only,
			                                  "How long a struck player may hit or kill back with no brand; 0 = nobody "
			                                  "is exempt.",
			                                  "seconds"),
			                       "aggression marks made after the change"));
			keys.push_back(integer_key("combat.criminal.brand_per_kill", seeded.criminal.brand_per_kill, 0.0, weight_high,
			                           reload_class::live, "How much a branded kill adds to the killer's count."));
			keys.push_back(switch_key("combat.criminal.decay_on_death", seeded.criminal.decay_on_death,
			                          reload_class::live, "Whether a criminal sheds one count each time they die."));
			keys.push_back(integer_key("combat.spells.summon_max_per_caster", seeded.spells.summon_max_per_caster, 0.0,
			                           percent_whole, reload_class::live,
			                           "Summons one caster may keep alive; 0 turns summoning off."));
			keys.push_back(integer_key("combat.spells.summon_placement_radius_tiles",
			                           seeded.spells.summon_placement_radius_tiles, 1.0, view_tiles_high,
			                           reload_class::live, "How far from the summoner a free tile is looked for.",
			                           "tiles"));
			keys.push_back(integer_key("combat.spells.summon_follow_distance_tiles",
			                           seeded.spells.summon_follow_distance_tiles, 0.0, view_tiles_high, reload_class::live,
			                           "How close a summon heels to its summoner.", "tiles"));
			keys.push_back(integer_key("combat.spells.summon_leash_tiles", seeded.spells.summon_leash_tiles, 1.0,
			                           tiles_high, reload_class::live,
			                           "How far from its summoner a summon chases before it heels again.", "tiles"));
			keys.push_back(integer_key("combat.spells.summon_retarget_delay_ms", seeded.spells.summon_retarget_delay_ms,
			                           0.0, one_hour_ms, reload_class::live,
			                           "The least time between two targets a summon takes from its summoner.", "ms"));
			keys.push_back(switch_key("combat.spells.summon_defends_summoner", seeded.spells.summon_defends_summoner,
			                          reload_class::live, "Whether a summon attacks what attacks its summoner."));
			keys.push_back(above(number_key("combat.spells.resurrect_hp_fraction", seeded.spells.resurrect_hp_fraction,
			                                0.0, whole, reload_class::live,
			                                "The share of max HP a resurrected player stands up with.")));
			keys.push_back(for_new(integer_key("combat.spells.resurrect_offer_ms", seeded.spells.resurrect_offer_ms, 1.0,
			                                   one_hour_ms, reload_class::new_only,
			                                   "How long a resurrection offer stands before it lapses.", "ms"),
			                       "offers made after the change"));
			keys.push_back(switch_key("combat.spells.ignore_int_requirement", seeded.spells.ignore_int_requirement,
			                          reload_class::live,
			                          "Whether any spell may be learned and cast whatever the caster's INT."));
			keys.push_back(switch_key("combat.spells.unlimited_mana", seeded.spells.unlimited_mana,
			                          reload_class::live, "Whether casting costs nothing: MP stays at its maximum."));
			keys.push_back(integer_key("combat.ranged.min_damage_pct", seeded.ranged.min_damage_pct, 0.0, percent_whole,
			                           reload_class::live,
			                           "The share of the bow's roll a shot keeps at max range; the arrow's roll "
			                           "is never reduced.",
			                           "percent"));
			keys.push_back(integer_key("combat.ranged.max_range_tiles", seeded.ranged.max_range_tiles, 1.0,
			                           ranged_range_high, reload_class::live,
			                           "How far a shot reaches in a straight line, never past the shared attack circle.",
			                           "tiles"));
			keys.push_back(above(number_key("combat.ranged.falloff_exponent", seeded.ranged.falloff_exponent, 0.0,
			                                ranged_exponent_high, reload_class::live,
			                                "The falloff curve's strength: 1 = straight line, higher keeps full damage "
			                                "longer, then drops.")));
			keys.push_back(number_key("combat.drops.gold_chance_multiplier", seeded.drops.gold_chance_multiplier, 0.0,
			                          drop_chance_multiplier_high, reload_class::live,
			                          "Scales every creature's own gold drop chance; 1.0 = as authored, 0 = no gold."));
			keys.push_back(number_key("combat.drops.item_chance_multiplier", seeded.drops.item_chance_multiplier, 0.0,
			                          drop_chance_multiplier_high, reload_class::live,
			                          "Scales every drop list entry's chance, for testing; 1.0 = as authored."));
			keys.push_back(integer_key("combat.drops.spiral_ring_limit", seeded.drops.spiral_ring_limit, 1.0,
			                           drop_ring_limit_high, reload_class::live,
			                           "How many rings round the corpse a kill's drops may spread to; a drop with no "
			                           "free tile inside them is lost.",
			                           "rings"));
			keys.push_back(integer_key("combat.drops.secondary_delay_min_ms", seeded.drops.secondary_delay_min_ms, 0.0,
			                           drop_secondary_delay_high_ms, reload_class::live,
			                           "The shortest wait before a kill's secondary drops land, after its primary "
			                           "drops and gold.",
			                           "ms"));
			keys.push_back(integer_key("combat.drops.secondary_delay_max_ms", seeded.drops.secondary_delay_max_ms, 0.0,
			                           drop_secondary_delay_high_ms, reload_class::live,
			                           "The longest wait before a kill's secondary drops land; below the minimum it "
			                           "reads as the minimum.",
			                           "ms"));
			keys.push_back(integer_key("combat.durability.weapon_wear_per_hit", seeded.weapon_wear_per_hit, 0.0,
			                           weight_high, reload_class::live,
			                           "Durability a landed hit takes off the attacker's weapon; 0 = weapons never wear."));
			keys.push_back(integer_key("combat.durability.armor_wear_per_hit", seeded.armor_wear_per_hit, 0.0,
			                           weight_high, reload_class::live,
			                           "Durability a hit taken shaves off one random worn piece; 0 = armour never wears."));
			keys.push_back(integer_key("combat.durability.bow_shots_per_wear", seeded.bow_shots_per_wear,
			                           min_bow_shots_per_wear, weight_high, reload_class::live,
			                           "Shots a bow fires before it takes one wear (weapon_wear_per_hit); melee wears per hit."));
			keys.push_back(above(number_key("combat.death.revive_hp_fraction", seeded.revive_hp_fraction, 0.0, whole,
			                                reload_class::live,
			                                "The share of max HP a player has after the Revive button (1.0 = full).")));
		}

		void add_experience_keys(std::vector<key_spec>& keys)
		{
			const leveling_config seeded;
			keys.push_back(integer_key(max_level_path, seeded.max_level, 1.0, level_high, reload_class::live,
			                           "The level cap. A reload never lowers it below what a character holds."));
			keys.push_back(integer_key(points_per_level_path, seeded.points_per_level, 0.0, percent_whole,
			                           reload_class::live,
			                           "Stat points per level gained. RETROACTIVE: every character's unspent points are "
			                           "recomputed from it at their next login, and a build spent past them is reset to "
			                           "10s with every point given back."));
			keys.push_back(number_key("experience.base", seeded.base, 1.0, experience_base_high, reload_class::live,
			                          "Experience needed for level 1 -> 2; need(L) = base x L^exponent x curve_factor x e^(growth x L)."));
			keys.push_back(number_key("experience.exponent", seeded.exponent, leveling_min_exponent,
			                          leveling_max_exponent, reload_class::live, "How steeply the need grows."));
			keys.push_back(number_key("experience.growth", seeded.growth, leveling_min_growth, leveling_max_growth,
			                          reload_class::live,
			                          "Bends the curve: each level's need is also x e^(growth x level); 0 = a plain power curve."));
			keys.push_back(number_key("experience.curve_factor", seeded.curve_factor, leveling_min_curve_factor,
			                          factor_high, reload_class::live, "Scales every level's need."));
			keys.push_back(number_key("experience.gained_factor", seeded.gained_factor, 0.0, factor_high,
			                          reload_class::live, "Scales the experience every kill pays (2.0 = double)."));
			keys.push_back(number_key("experience.creature_defense_softness", seeded.creature_defense_softness, 1.0,
			                          amount_high, reload_class::live,
			                          "How much defense counts toward a creature's toughness when its reward is placed "
			                          "in its authored band; larger = defense counts less."));
			keys.push_back(switch_key("experience.level_up_full_heal", seeded.level_up_full_heal, reload_class::live,
			                          "Whether gaining a level refills HP, MP and SP."));
			keys.push_back(integer_key("experience.level_up_full_heal_last_level", seeded.level_up_full_heal_last_level,
			                           1.0, level_high, reload_class::live,
			                           "The last level whose level-up refills HP, MP and SP; a higher level heals nothing."));
			keys.push_back(number_key("experience.modifier_bonus", seeded.modifier_bonus, 0.0, factor_high,
			                          reload_class::live,
			                          "Experience multiplier for a creature that rolled an entity modifier (1.5 = half again)."));
			keys.push_back(integer_key("experience.level_gold", seeded.level_gold, 0.0, amount_high, reload_class::live,
			                           "Gold paid for each level gained; 0 = none."));
			keys.push_back(integer_key("experience.level_gold_last_level", seeded.level_gold_last_level, 1.0, level_high,
			                           reload_class::live, "The last level that pays experience.level_gold."));
			keys.push_back(integer_key("experience.traveler_cap_notice_seconds", seeded.traveler_cap_notice_seconds, 0.0,
			                           one_hour_seconds, reload_class::live,
			                           "The least gap between one traveler's \"cannot grow past the level cap\" notices; "
			                           "0 = every one.",
			                           "seconds"));
		}

		void add_ground_keys(std::vector<key_spec>& keys)
		{
			const ground_item_config seeded;
			keys.push_back(integer_key("items.inventory_max", seeded.inventory_max, 1.0, bag_slots_high,
			                           reload_class::live,
			                           "The most SLOTS a character holds. A stack is one slot up to the item's max stack; "
			                           "worn pieces count; gold takes none. Lowering it takes nothing away: a character "
			                           "over it is logged and gains no new slot until back under."));
			keys.push_back(integer_key("items.ground.per_tile_max", seeded.per_tile_max, 1.0, weight_high,
			                           reload_class::live, "Items one tile may hold; a drop onto a full tile is refused."));
			keys.push_back(for_new(integer_key("items.ground.lifetime_ms", seeded.lifetime_ms, ground_lifetime_low_ms,
			                                   one_day_ms, reload_class::new_only,
			                                   "How long a dropped item lies before it despawns.", "ms"),
			                       "items dropped after the change"));
			keys.push_back(for_new(integer_key("items.ground.owner_protect_ms", seeded.owner_protect_ms, 0.0, one_hour_ms,
			                                   reload_class::new_only,
			                                   "How long only the dropper may pick a drop back up.", "ms"),
			                       "items dropped after the change"));
		}

		void add_sky_keys(std::vector<key_spec>& keys)
		{
			const sky_config seeded;
			constexpr double day_cycle_high_seconds = 30.0 * one_day_seconds;
			keys.push_back(above(number_key("sky.day_cycle_seconds", seeded.day_cycle_seconds, 0.0,
			                                day_cycle_high_seconds, reload_class::live,
			                                "One in-game day and night in real time.", "seconds")));
			keys.push_back(number_key("sky.day_percent", seeded.day_percent, 0.0, percent_whole, reload_class::live,
			                          "The day's share of the cycle; normalized against night_percent."));
			keys.push_back(number_key("sky.night_percent", seeded.night_percent, 0.0, percent_whole,
			                          reload_class::live, "The night's share of the cycle."));
			keys.push_back(above(number_key("sky.sim_tick_seconds", seeded.sim_tick_seconds, 0.0, one_hour_seconds,
			                                reload_class::live, "How often the weather takes a step toward its goal.",
			                                "seconds")));
			keys.push_back(above(number_key("sky.max_step_percent", seeded.max_step_percent, 0.0, percent_whole,
			                                reload_class::live, "The biggest single weather step, in percent of the range.")));
			keys.push_back(number_key("sky.dwell_min_seconds", seeded.dwell_min_seconds, 0.0, one_day_seconds,
			                          reload_class::live, "The shortest hold at a reached goal before a new one is rolled.",
			                          "seconds"));
			keys.push_back(number_key("sky.dwell_max_seconds", seeded.dwell_max_seconds, 0.0, one_day_seconds,
			                          reload_class::live, "The longest hold; at least the minimum.", "seconds"));
			keys.push_back(above(number_key("sky.clock_push_seconds", seeded.clock_push_seconds, 0.0, one_hour_seconds,
			                                reload_class::live, "How often the clock is re-sent to every client.",
			                                "seconds")));
			keys.push_back(above(number_key("sky.checkpoint_seconds", seeded.checkpoint_seconds, 0.0, one_day_seconds,
			                                reload_class::live, "How often the sky is saved, so a crash resumes it.",
			                                "seconds")));
			keys.push_back(weights_key("sky.cloud_weights", seeded.cloud_weights,
			                           "Goal-roll weights for clear, light, cloudy, dense; all zero = clear sky."));
			keys.push_back(weights_key("sky.weather_weights", seeded.weather_weights,
			                           "Goal-roll weights for none, drizzle, rainy, heavy, thunderstorm."));
		}

		// HB-0905: the seasonal snow (plans/snow.md sect. 3). Depths run 0 (bare) .. 1 (the deepest).
		void add_snow_keys(std::vector<key_spec>& keys)
		{
			const snow_config snow;
			constexpr double ramp_days_high = 31.0; // December's ramp fits inside December
			constexpr double fill_hours_high = 7.0 * 24.0; // past a week a storm would never show
			keys.push_back(number_key("sky.snow.hold_light", snow.hold_light, 0.0, whole, reload_class::live,
			                          "The hold at the end of November, where December starts: fallen snow up to it "
			                          "stays between snowfalls. November eases up to it from 0."));
			keys.push_back(number_key("sky.snow.hold_deep", snow.hold_deep, 0.0, whole, reload_class::live,
			                          "The hold after December's ramp and through January; February eases it back "
			                          "to 0."));
			keys.push_back(above(number_key("sky.snow.deep_ramp_days", snow.deep_ramp_days, 0.0, ramp_days_high,
			                                reload_class::live,
			                                "Days from 1 December for the hold to ease from hold_light to hold_deep.",
			                                "days")));
			keys.push_back(number_key("sky.snow.storm_cap_light", snow.storm_cap_light, 0.0, whole, reload_class::live,
			                          "How far above the hold a snowfall builds in November and February (never past "
			                          "1)."));
			keys.push_back(number_key("sky.snow.storm_cap_deep", snow.storm_cap_deep, 0.0, whole, reload_class::live,
			                          "How far above the hold a snowfall builds in December and January (never past "
			                          "1)."));
			keys.push_back(number_key("sky.snow.snowfall_weather", snow.snowfall_weather, 0.0, whole,
			                          reload_class::live,
			                          "The weather level (0..1) from which snow falls and builds; 0.15 is drizzle's "
			                          "floor."));
			keys.push_back(above(number_key("sky.snow.heavy_weather", snow.heavy_weather, 0.0, whole,
			                                reload_class::live,
			                                "The weather level that counts as heavy snowfall: it fills to the cap in "
			                                "build_up_hours, lighter snow proportionally slower.")));
			keys.push_back(above(number_key("sky.snow.build_up_hours", snow.build_up_hours, 0.0, fill_hours_high,
			                                reload_class::live,
			                                "How long heavy snowfall takes to fill bare ground to the cap.", "hours")));
			keys.push_back(above(number_key("sky.snow.settle_hours", snow.settle_hours, 0.0, fill_hours_high,
			                                reload_class::live,
			                                "About how long a full storm's excess takes to settle back to the hold once "
			                                "the snowfall stops (eased).",
			                                "hours")));
			keys.push_back(above(number_key("sky.snow.melt_per_day", snow.melt_per_day, 0.0, whole, reload_class::live,
			                                "Depth melted per day while the hold is below the settled snow (late "
			                                "February, March on; eased).")));
			keys.push_back(above(number_key("sky.snow.ease_depth", snow.ease_depth, 0.0, whole, reload_class::live,
			                                "Within this depth of its target, settling and melting slow down.")));
			keys.push_back(number_key("sky.snow.push_min_seconds", snow.push_min_seconds, 0.0, one_hour_seconds,
			                          reload_class::live,
			                          "A map's depth change is sent to its players at most this often.", "seconds"));
			keys.push_back(number_key("sky.snow.save_min_seconds", snow.save_min_seconds, 0.0, one_day_seconds,
			                          reload_class::live,
			                          "A map's snow is saved at most this often (and always on a clean shutdown).",
			                          "seconds"));
		}

		void add_remaining_keys(std::vector<key_spec>& keys)
		{
			const creature_tuning creatures;
			keys.push_back(number_key("creatures.attack_min_seconds", creatures.attack_min_seconds,
			                          creature_rest_low_seconds, one_hour_seconds, reload_class::live,
			                          "The least rest between a creature's swings; below it the template's "
			                          "attack_delay_ms is ignored.",
			                          "seconds"));
			keys.push_back(integer_key("creatures.attack_variance_ms", creatures.attack_variance_ms, 0.0, one_hour_ms,
			                           reload_class::live,
			                           "Each swing rests the template's attack_delay_ms less a roll of 0 to this.", "ms"));
			keys.push_back(number_key("creatures.wander_stay_chance", creatures.wander_stay_chance, 0.0, whole,
			                          reload_class::live, "Chance a wandering creature idles instead of stepping on."));
			keys.push_back(number_key("creatures.sleep_grace_seconds", creatures.sleep_grace_seconds, 0.0,
			                          one_day_seconds, reload_class::live,
			                          "How long no player must be in range before a settled creature sleeps.", "seconds"));
			keys.push_back(integer_key("creatures.activation_view_percent", creatures.activation_view_percent,
			                           activation_percent_low, activation_percent_high, reload_class::live,
			                           "A creature wakes when a player is within this percent of the 20-tile view "
			                           "(150 = 30 tiles)."));
			keys.push_back(for_new(integer_key("creatures.respawn_jitter_ms", creatures.respawn_jitter_ms, 0.0,
			                                   one_hour_ms, reload_class::new_only,
			                                   "A roll of 0 to this is added to every spawn's own respawn delay.", "ms"),
			                       "respawn countdowns started after the change"));
			keys.push_back(for_new(integer_key("creatures.action_jitter_ms", creatures.action_jitter_ms, 0.0, one_hour_ms,
			                                   reload_class::new_only,
			                                   "Each creature adds a roll of 0 to this (less 1) to its move and attack "
			                                   "times, once, as it spawns (1999: 300).",
			                                   "ms"),
			                       "creatures spawned after the change"));
			keys.push_back(integer_key("creatures.action_tick_ms", creatures.action_tick_ms, 0.0, one_hour_ms,
			                           reload_class::live,
			                           "A creature's step and swing times round up past a whole multiple of this, as "
			                           "1999's 300 ms server timer did; 0 = no rounding.",
			                           "ms"));
			keys.push_back(for_new(number_key("creatures.spawn_active_seconds", creatures.spawn_active_seconds, 0.0,
			                                  one_hour_seconds, reload_class::new_only,
			                                  "How long a freshly spawned creature moves about with no player in "
			                                  "range before it freezes.",
			                                  "seconds"),
			                       "creatures spawned after the change"));
			keys.push_back(number_key("creatures.boot_spawn_window_seconds", creatures.boot_spawn_window_seconds, 0.0,
			                          one_hour_seconds, reload_class::restart,
			                          "How long after boot every map respawns its creatures, a player on it or not; "
			                          "after it only a map with a player respawns.",
			                          "seconds"));
			keys.push_back(number_key("creatures.damage_factor", creatures.damage_factor, 0.0, factor_high,
			                          reload_class::live,
			                          "Multiplies every creature's rolled damage at the swing; 1.0 = as authored, 2.0 = "
			                          "double."));
			keys.push_back(for_new(number_key("creatures.health_factor", creatures.health_factor, factor_low, factor_high,
			                                  reload_class::new_only,
			                                  "Multiplies a creature's rolled max HP; 1.0 = as authored."),
			                       "creatures spawned after the change"));
			keys.push_back(for_new(number_key("creatures.respawn_rate_factor", creatures.respawn_rate_factor, factor_low,
			                                  factor_high, reload_class::new_only,
			                                  "How fast spawns refill; 1.0 = as authored, 2.0 = twice as fast (half the "
			                                  "delay)."),
			                       "respawn countdowns started after the change"));
			keys.push_back(switch_key("creatures.regen_enabled", creatures.regen_enabled, reload_class::live,
			                          "Whether a wounded creature regenerates HP by its template's regen_time, "
			                          "regen_percent and regen_tick."));
			keys.push_back(for_new(above(number_key("creatures.mana_regen_min_seconds", creatures.mana_regen_min_seconds,
			                                        0.0, one_hour_seconds, reload_class::new_only,
			                                        "The shortest mana regen interval a creature rolls, once, as it "
			                                        "spawns; at most mana_regen_max_seconds.",
			                                        "seconds")),
			                       "creatures spawned after the change"));
			keys.push_back(for_new(above(number_key("creatures.mana_regen_max_seconds", creatures.mana_regen_max_seconds,
			                                        0.0, one_hour_seconds, reload_class::new_only,
			                                        "The longest mana regen interval a creature rolls, once, as it "
			                                        "spawns.",
			                                        "seconds")),
			                       "creatures spawned after the change"));
			keys.push_back(integer_key("creatures.mana_regen_min_percent", creatures.mana_regen_min_percent, 0.0,
			                           percent_whole, reload_class::live,
			                           "The least share of its max MP one creature mana regen restores; at most "
			                           "mana_regen_max_percent. 0 and 0 = no creature mana regen.",
			                           "percent"));
			keys.push_back(integer_key("creatures.mana_regen_max_percent", creatures.mana_regen_max_percent, 0.0,
			                           percent_whole, reload_class::live,
			                           "The most share of its max MP one creature mana regen restores, capped at the "
			                           "maximum.",
			                           "percent"));

			keys.push_back(for_new(number_key("players.arrival_grace_seconds", player_tuning{}.arrival_grace_seconds, 0.0,
			                                  one_hour_seconds, reload_class::new_only,
			                                  "How long a just-arrived player cannot be hunted or harmed; their first "
			                                  "input ends it sooner. 0 = no grace.",
			                                  "seconds"),
			                       "players who arrive after the change"));

			keys.push_back(integer_key("city_hall.switch_cooldown_minutes", city_hall_tuning{}.switch_cooldown_minutes,
			                           0.0, one_day_minutes, reload_class::live,
			                           "Minutes a citizen must wait between switching civilian and combatant at the "
			                           "city hall. 0 = no wait.",
			                           "minutes"));
			keys.push_back(for_new(integer_key("summons.lifetime_minutes", summon_tuning{}.lifetime_minutes, 1.0,
			                                   one_day_minutes, reload_class::new_only,
			                                   "How long a summon lasts after it is conjured, whatever its spell "
			                                   "authors; it is then dismissed.",
			                                   "minutes"),
			                       "summons conjured after the change"));

			const chat_tuning chat;
			keys.push_back(number_key("chat.rate_period_seconds", chat.rate_period_seconds, chat_period_low_seconds,
			                          one_hour_seconds, reload_class::live,
			                          "A player earns back one chat line this often.", "seconds"));
			keys.push_back(integer_key("chat.rate_burst", chat.rate_burst, 1.0, weight_high, reload_class::live,
			                           "Chat lines a player may send at once before the rate limit bites."));
			keys.push_back(number_key("chat.link_cache_seconds", chat.link_cache_seconds, link_cache_low_seconds,
			                          one_day_seconds, reload_class::live,
			                          "How long a linked chat item, once hovered or read from the database, answers "
			                          "hovers before it is read again.",
			                          "seconds"));
			keys.push_back(number_key("chat.link_precache_seconds", chat.link_precache_seconds, link_cache_low_seconds,
			                          one_hour_seconds, reload_class::live,
			                          "How long a linked chat item is kept from its sender's live copy when the line "
			                          "is delivered, if nobody hovers it.",
			                          "seconds"));

			keys.push_back(number_key("scripts.state_save_seconds", script_tuning{}.state_save_seconds,
			                          state_save_low_seconds, one_hour_seconds, reload_class::live,
			                          "How often every script's state is written to scripts/metadata; a clean "
			                          "shutdown writes it too.",
			                          "seconds"));
			keys.push_back(for_new(integer_key("scripts.modifier_chance_percent", script_tuning{}.modifier_chance_percent,
			                                   0.0, percent_whole, reload_class::new_only,
			                                   "The chance, in percent, a creature that can take a modifier spawns "
			                                   "with one; the rest spawn plain, and the modifiers split the chosen "
			                                   "share evenly by weight. 0 = no modifiers.",
			                                   "percent"),
			                       "creatures that spawn after the change"));

			const hb::shared::game::shop_rates shop;
			keys.push_back(number_key("shop.repair_rate", rate_of(shop.repair_rate_per_mille), 0.0, shop_rate_high,
			                          reload_class::live,
			                          "A full repair costs the sell value times this, in proportion to the wear; rounded "
			                          "to 0.001. A change closes every open shop."));
			keys.push_back(integer_key("shop.city_tax_percent", world_config::default_city_tax_percent, 0.0,
			                           percent_whole, reload_class::restart,
			                           "The town's cut of every shop sale, in percent, rounded down: a sale pays the "
			                           "player the rest, a purchase credits it from the price paid. Server-only.",
			                           "percent"));
			keys.push_back(integer_key("shop.buyback_pool_max", world_config::default_buyback_pool_max, 0.0,
			                           static_cast<double>(hb::shared::net::max_shop_sold), reload_class::live,
			                           "The sales a character can buy back. A sale past it drops the oldest; a lower "
			                           "value drops the oldest extras at the next sale or shop open. 0 = no buy-back.",
			                           "sales"));

			keys.push_back(switch_key("ledger.enforce", world_config{}.ledger_enforce, reload_class::live,
			                          "Off: a stack that disagrees with its ledger balance is recorded and the ledger "
			                          "takes the stack's amount. On: the stack is set silently to the ledger's amount and "
			                          "the holder is flagged. Overdrafts are refused either way. Server-only."));
			keys.push_back(integer_key("ledger.audit_minutes", world_config::default_ledger_audit_minutes,
			                           static_cast<double>(world_config::ledger_audit_minutes_min), one_day_minutes,
			                           reload_class::live,
			                           "How often the stack ledger's server-wide audit and orphan sweep run, also once "
			                           "at boot. A change applies from the next cycle. Server-only.",
			                           "minutes"));
			keys.push_back(number_key("persistence.economy_pause_seconds", world_config::default_economy_pause_seconds,
			                          world_config::economy_pause_seconds_min, world_config::economy_pause_seconds_max,
			                          reload_class::live,
			                          "How long the database may stay out of reach before buying, selling, buy-back, "
			                          "mail, dropping, picking up and the warehouse answer \"try again\"; they resume as "
			                          "soon as it answers. Saves are never dropped while it is out. Server-only.",
			                          "seconds"));

			const statistics_tuning statistics;
			keys.push_back(number_key("statistics.flush_seconds", statistics.flush_seconds, statistics_flush_low_seconds,
			                          one_hour_seconds, reload_class::live,
			                          "How often each online player's statistics file is rewritten; logout and a clean "
			                          "shutdown write it too. A crash loses at most this much.",
			                          "seconds"));
			keys.push_back(number_key("statistics.push_seconds", statistics.push_seconds, statistics_push_low_seconds,
			                          statistics_push_high_seconds, reload_class::live,
			                          "How often a player's open Statistics tab is refreshed, only when something "
			                          "changed; opening the tab again sooner waits for the next refresh.",
			                          "seconds"));
			keys.push_back(integer_key("statistics.sessions_kept", statistics.sessions_kept, 0.0,
			                           statistics_sessions_kept_high, reload_class::live,
			                           "Closed sessions each player's statistics keeps, newest first; the oldest past it is "
			                           "dropped at the next close.",
			                           "sessions"));
		}

		[[nodiscard]] std::vector<config::block_note> world_block_notes()
		{
			return {
				config::database_block_note(),
				{"combat", "Combat tuning: damage, pools, regen, caps, PvP gates, spell dials."},
				{"combat.hand", "Bare-hand combat; a worn weapon brings its own numbers."},
				{"combat.stamina", "Running spends SP, and SP spent and regen ticks drain hunger."},
				{"combat.regen", "Passive regen per pool: a fixed wait, and a tick that restores a share of the pool's max set by "
				                     "how long a refill from empty takes (shorter with Spirit)."},
				{"combat.stat_caps", "The per-stat ceiling; a character above it has its stats reset at login. What the "
				                     "seven can sum to follows from experience.max_level and points_per_level."},
				{"combat.criminal", "The criminal brand."},
				{"combat.spells", "Spell dials the spell catalog has no column for."},
				{"combat.ranged", "Bow shots: how far they reach and how the bow's damage falls off with distance."},
				{"combat.drops", "What a slain creature drops: global dials over each creature's authored chances, and "
				                 "how far the drops spread round the corpse."},
				{"combat.durability", "Gear wear."},
				{"combat.critical_strikes", "How many critical strikes a character holds and whether they run out."},
				{"combat.full_swing", "A melee weapon swung below its STR requirement winds up slower."},
				{"combat.death", "What dying costs; only the Revive button's HP exists so far."},
				{"experience", "Levelling: the curve, the cap and what a kill pays."},
				{"items", "The bag cap, and the items lying on the ground."},
				{"items.ground", "Items lying on the ground."},
				{"sky", "The day-night clock and the per-map weather."},
				{"sky.snow", "The seasonal snow, November to February on the server's date: the month's hold and "
				             "storm cap, how fast snowfall builds, settles back and melts."},
				{"creatures", "Dials across every creature; per-creature numbers live in hb_world. The three factors "
				              "multiply the authored values (1.0 = as authored)."},
				{"players", "Player rules that are not combat."},
				{"chat", "The chat rate limit."},
				{"scripts", "The script framework; each script's own tunables live in scripts/<script>.json."},
				{"shop", "Shop prices the item rows do not carry; the client is sent the same numbers."},
				{"statistics", "Per-player statistics files in data/statistics: what each character did, lifetime and by session."},
			};
		}

		// A `low` key above its `high` partner is a fault.
		void check_ordered(const nlohmann::json& document, std::string_view low_path, std::string_view high_path,
		                   std::vector<std::string>& faults)
		{
			const nlohmann::json* low = config::key_table::value_at(document, low_path);
			const nlohmann::json* high = config::key_table::value_at(document, high_path);
			if (low != nullptr && high != nullptr && low->is_number() && high->is_number() &&
			    low->get<double>() > high->get<double>())
			{
				faults.push_back(std::format("'{}' ({}) is above '{}' ({})", low_path, low->dump(), high_path,
				                             high->dump()));
			}
		}

		// HB-0853: a regen refill (seconds) shorter than its tick wait (ms) is a fault.
		void check_refill_covers_interval(const nlohmann::json& document, std::string_view interval_path,
		                                  std::string_view refill_path, std::vector<std::string>& faults)
		{
			const nlohmann::json* interval = config::key_table::value_at(document, interval_path);
			const nlohmann::json* refill = config::key_table::value_at(document, refill_path);
			if (interval != nullptr && refill != nullptr && interval->is_number() && refill->is_number() &&
			    refill->get<double>() * hb::shared::units::milliseconds_per_second < interval->get<double>())
			{
				faults.push_back(std::format("'{}' ({}) is shorter than '{}' ({})", refill_path, refill->dump(),
				                             interval_path, interval->dump()));
			}
		}

		// What characters hold against a lowered cap; nullopt for a key that is not a cap.
		[[nodiscard]] std::optional<int> held_floor_of(std::string_view path, const held_maxima& held)
		{
			if (path == stat_cap_per_path)
			{
				return held.per_stat;
			}
			if (path == max_level_path)
			{
				return held.level;
			}
			return std::nullopt;
		}

	} // namespace

	void held_maxima::raise(const stat_block& stats)
	{
		for (const int value : primary_stats_of(stats))
		{
			per_stat = std::max(per_stat, value);
		}
		level = std::max(level, stats.level);
	}

	const hb::shared::config::key_table& world_key_table()
	{
		static const hb::shared::config::key_table table = []
		{
			std::vector<key_spec> keys;
			add_process_keys(keys);
			add_combat_keys(keys);
			add_experience_keys(keys);
			add_ground_keys(keys);
			add_sky_keys(keys);
			add_snow_keys(keys);
			add_remaining_keys(keys);
			return hb::shared::config::key_table(std::move(keys), world_block_notes());
		}();
		return table;
	}

	std::span<const std::string> world_config_header()
	{
		static const std::vector<std::string> header = {
			"worldserver.json - the world server's settings. Every key is listed here at its default.",
			"Put your own values in worldserver.local.json beside this file (untracked): it holds only the keys you",
			"change, and lies over this file. The server re-reads both a few seconds after a save.",
			"Each comment ends with how a change takes effect on a running server:",
			"  [live]                   applied at the next re-read",
			"  [applies to new only: X] applied at the next re-read, to X; what already exists keeps its value",
			"  [needs a restart ...]    read once at boot; a change is logged and waits for the restart",
			"A file with a syntax error, a wrong type or a value out of range is refused whole: the running values stay.",
		};
		return header;
	}

	std::vector<std::string> cross_check_world_config(const nlohmann::json& document)
	{
		std::vector<std::string> faults;
		check_ordered(document, "combat.hit.chance_min_pct", "combat.hit.chance_max_pct", faults);
		// HB-0770: a player with no shield must still have somewhere to be struck.
		if (const nlohmann::json* weights = config::key_table::value_at(document, "combat.location.weights");
		    weights != nullptr && weights->is_object())
		{
			double armor_weight = 0.0;
			for (const hb::shared::game::hit_location location : hb::shared::game::armor_hit_locations)
			{
				const std::string name(hit_location_name(location));
				if (weights->contains(name) && (*weights)[name].is_number())
				{
					armor_weight += (*weights)[name].get<double>();
				}
			}
			if (armor_weight <= 0.0)
			{
				faults.push_back("'combat.location.weights' gives body, legs, arms and head no weight");
			}
		}
		for (const std::string_view pool : {"hp", "mp", "sp"})
		{
			const std::string prefix = std::format("combat.regen.{}.", pool);
			check_refill_covers_interval(document, prefix + "interval_ms", prefix + "empty_to_full_seconds", faults);
			check_refill_covers_interval(document, prefix + "interval_ms", prefix + "empty_to_full_seconds_max_spirit",
			                             faults);
		}
		check_ordered(document, "sky.dwell_min_seconds", "sky.dwell_max_seconds", faults);
		check_ordered(document, "creatures.mana_regen_min_seconds", "creatures.mana_regen_max_seconds", faults);
		check_ordered(document, "creatures.mana_regen_min_percent", "creatures.mana_regen_max_percent", faults);
		return faults;
	}

	int stat_total_max(const combat_config& combat, const leveling_config& leveling)
	{
		const std::int64_t earnable =
			static_cast<std::int64_t>(hb::shared::net::character_stat_creation_sum) +
			static_cast<std::int64_t>(leveling.points_per_level) * std::max(0, leveling.max_level - 1);
		const std::int64_t all_capped =
			static_cast<std::int64_t>(combat.stat_cap_per) * static_cast<std::int64_t>(hb::shared::net::character_stat_count);
		return static_cast<int>(std::min(earnable, all_capped));
	}

	world_config build_world_config(const nlohmann::json& document)
	{
		const nlohmann::json empty = nlohmann::json::object();
		const auto block = [&document, &empty](std::string_view name) -> const nlohmann::json&
		{
			const auto found = document.find(name);
			return found != document.end() && found->is_object() ? *found : empty;
		};
		world_config built;
		built.combat = parse_combat_config(block("combat"));
		built.leveling = parse_leveling_config(block("experience"));
		built.sky = parse_sky_config(block("sky"));

		const nlohmann::json& items = block("items");
		const auto ground_found = items.find("ground");
		const nlohmann::json& ground = ground_found != items.end() && ground_found->is_object() ? *ground_found : empty;
		built.ground.per_tile_max = ground.value("per_tile_max", built.ground.per_tile_max);
		built.ground.lifetime_ms = ground.value("lifetime_ms", built.ground.lifetime_ms);
		built.ground.owner_protect_ms = ground.value("owner_protect_ms", built.ground.owner_protect_ms);
		built.ground.inventory_max = items.value("inventory_max", built.ground.inventory_max);

		const nlohmann::json& creatures = block("creatures");
		creature_tuning& tuning = built.creatures;
		tuning.attack_min_seconds = creatures.value("attack_min_seconds", tuning.attack_min_seconds);
		tuning.attack_variance_ms = creatures.value("attack_variance_ms", tuning.attack_variance_ms);
		tuning.wander_stay_chance = creatures.value("wander_stay_chance", tuning.wander_stay_chance);
		tuning.sleep_grace_seconds = creatures.value("sleep_grace_seconds", tuning.sleep_grace_seconds);
		tuning.activation_view_percent = creatures.value("activation_view_percent", tuning.activation_view_percent);
		tuning.respawn_jitter_ms = creatures.value("respawn_jitter_ms", tuning.respawn_jitter_ms);
		tuning.action_jitter_ms = creatures.value("action_jitter_ms", tuning.action_jitter_ms);
		tuning.action_tick_ms = creatures.value("action_tick_ms", tuning.action_tick_ms);
		tuning.spawn_active_seconds = creatures.value("spawn_active_seconds", tuning.spawn_active_seconds);
		tuning.boot_spawn_window_seconds =
			creatures.value("boot_spawn_window_seconds", tuning.boot_spawn_window_seconds);
		tuning.damage_factor = creatures.value("damage_factor", tuning.damage_factor);
		tuning.health_factor = creatures.value("health_factor", tuning.health_factor);
		tuning.respawn_rate_factor = creatures.value("respawn_rate_factor", tuning.respawn_rate_factor);
		tuning.regen_enabled = creatures.value("regen_enabled", tuning.regen_enabled);
		tuning.mana_regen_min_seconds = creatures.value("mana_regen_min_seconds", tuning.mana_regen_min_seconds);
		tuning.mana_regen_max_seconds = creatures.value("mana_regen_max_seconds", tuning.mana_regen_max_seconds);
		tuning.mana_regen_min_percent = creatures.value("mana_regen_min_percent", tuning.mana_regen_min_percent);
		tuning.mana_regen_max_percent = creatures.value("mana_regen_max_percent", tuning.mana_regen_max_percent);

		built.players.arrival_grace_seconds =
			block("players").value("arrival_grace_seconds", built.players.arrival_grace_seconds);
		const nlohmann::json& chat = block("chat");
		built.chat.rate_period_seconds = chat.value("rate_period_seconds", built.chat.rate_period_seconds);
		built.chat.rate_burst = chat.value("rate_burst", built.chat.rate_burst);
		built.chat.link_cache_seconds = chat.value("link_cache_seconds", built.chat.link_cache_seconds);
		built.chat.link_precache_seconds = chat.value("link_precache_seconds", built.chat.link_precache_seconds);
		built.summons.lifetime_minutes = block("summons").value("lifetime_minutes", built.summons.lifetime_minutes);
		built.city_hall.switch_cooldown_minutes =
			block("city_hall").value("switch_cooldown_minutes", built.city_hall.switch_cooldown_minutes);
		built.scripts.state_save_seconds =
			block("scripts").value("state_save_seconds", built.scripts.state_save_seconds);
		built.scripts.modifier_chance_percent =
			block("scripts").value("modifier_chance_percent", built.scripts.modifier_chance_percent);
		const nlohmann::json& statistics = block("statistics");
		built.statistics.flush_seconds = statistics.value("flush_seconds", built.statistics.flush_seconds);
		built.statistics.sessions_kept = statistics.value("sessions_kept", built.statistics.sessions_kept);
		built.statistics.push_seconds = statistics.value("push_seconds", built.statistics.push_seconds);

		const nlohmann::json& shop = block("shop");
		hb::shared::game::shop_rates& rates = built.shop;
		rates.repair_rate_per_mille = per_mille_of(shop.value("repair_rate", rate_of(rates.repair_rate_per_mille)));
		built.city_tax_percent = std::clamp(shop.value("city_tax_percent", built.city_tax_percent), 0,
		                                    static_cast<int>(percent_whole));
		built.buyback_pool_max = std::clamp(shop.value("buyback_pool_max", built.buyback_pool_max), 0,
		                                    static_cast<int>(hb::shared::net::max_shop_sold));

		built.ledger_enforce = block("ledger").value("enforce", built.ledger_enforce); // HB-0887
		built.ledger_audit_minutes = std::clamp(block("ledger").value("audit_minutes", built.ledger_audit_minutes),
		                                        world_config::ledger_audit_minutes_min,
		                                        static_cast<int>(one_day_minutes)); // HB-0889
		built.economy_pause_seconds =
			std::clamp(block("persistence").value("economy_pause_seconds", built.economy_pause_seconds),
			           world_config::economy_pause_seconds_min, world_config::economy_pause_seconds_max); // HB-0845
		built.max_players = document.value("max_players", built.max_players);
		return built;
	}

	reload_plan plan_reload(const nlohmann::json& running, const nlohmann::json& seen,
	                        const nlohmann::json& candidate, const held_maxima& held)
	{
		reload_plan plan;
		plan.running = running;
		for (const hb::shared::config::key_change& change : world_key_table().diff(seen, candidate))
		{
			const key_spec& spec = *change.spec;
			const nlohmann::json* current = config::key_table::value_at(running, spec.path);
			// shown_value: a secret key (a database credential) is never printed, not even in a refusal
			const std::string current_text =
				config::key_table::shown_value(spec, current != nullptr ? *current : nlohmann::json{});
			const std::string after_text = config::key_table::shown_value(spec, change.after);
			// The file moved but the server already runs this value (a refused or restart-only edit taken back):
			// nothing changes, so no "X -> X" line and no applied key (HB-0318).
			if (current != nullptr && *current == change.after)
			{
				plan.lines.push_back(std::format("config: {}: back to {}, the value the server is running", spec.path,
				                                 current_text));
				continue;
			}
			if (spec.path == points_per_level_path)
			{
				plan.warnings.push_back(std::format(
					"config: {} changed {} -> {}: this is RETROACTIVE - every character's unspent stat points are "
					"recomputed from it at their next login, and a character that has spent more than it now earns has "
					"all seven stats reset to {} with every point it earns given back to spend",
					spec.path, config::key_table::shown_value(spec, change.before), after_text,
					hb::shared::net::character_stat_base));
			}
			const std::optional<int> floor = held_floor_of(spec.path, held);
			if (floor.has_value() && change.after.is_number() && change.after.get<double>() < *floor)
			{
				plan.warnings.push_back(std::format(
					"config: {}: {} -> {} REFUSED: a character holds {}, and a lower cap would lock it out - keeping {}",
					spec.path, current_text, after_text, *floor, current_text));
				continue;
			}
			if (spec.path == max_level_path && floor.has_value() && *floor > 0 && change.after.is_number() &&
			    change.after.get<std::int64_t>() == *floor && current != nullptr && current->is_number() &&
			    current->get<std::int64_t>() > *floor)
			{
				plan.warnings.push_back(std::format(
					"config: {} lowered to {}, the highest level a character holds: a character at it banks no more "
					"experience, and the experience it holds into that level is dropped at its next kill",
					spec.path, after_text));
			}

			const bool applies = spec.reload == reload_class::live || spec.reload == reload_class::new_only;
			if (applies)
			{
				plan.lines.push_back(std::format("config: {}: {} -> {} {}", spec.path, current_text, after_text,
				                                 config::key_table::reload_tag(spec)));
				config::key_table::set_value(plan.running, spec.path, change.after);
				plan.changed = true;
				++plan.applied;
				continue;
			}
			plan.warnings.push_back(std::format("config: {}: {} -> {} {} - NOT applied, the server keeps {}", spec.path,
			                                    current_text, after_text, config::key_table::reload_tag(spec),
			                                    current_text));
		}
		return plan;
	}

	config_reloader::config_reloader(const std::filesystem::path& base, const std::filesystem::path& local,
	                                 const hb::shared::config::candidate& booted)
		: m_files{base, local}, m_watch({base, local}), m_content_hash(booted.content_hash), m_seen(booted.document),
		  m_running(booted.document)
	{
	}

	std::optional<world_config> config_reloader::poll(const held_maxima& held)
	{
		if (!m_watch.poll())
		{
			return std::nullopt;
		}
		hb::shared::config::candidate loaded = hb::shared::config::load_candidate(world_key_table(), m_files);
		if (loaded.content_hash == m_content_hash)
		{
			log::debug("config reload: the files were saved with the same content - nothing to do");
			return std::nullopt;
		}
		// Misspelt keys are named even when the same save is refused (HB-0285).
		for (const std::string& note : loaded.unknown)
		{
			log::warning("config: {}", note);
		}
		if (loaded.faults.empty())
		{
			loaded.faults = cross_check_world_config(loaded.document);
		}
		if (!loaded.faults.empty())
		{
			for (const std::string& fault : loaded.faults)
			{
				log::error("config reload REFUSED: {}", fault);
			}
			log::error("config reload REFUSED: {} fault(s) - nothing was applied, the server keeps the config it is "
			           "running. Fix the file and save it again.",
			           loaded.faults.size());
			return std::nullopt;
		}
		reload_plan plan = plan_reload(m_running, m_seen, loaded.document, held);
		// A planned document mixes new values with kept ones: it must still hold the two-key rules.
		const std::vector<std::string> mixed_faults = cross_check_world_config(plan.running);
		if (!mixed_faults.empty())
		{
			for (const std::string& fault : mixed_faults)
			{
				log::error("config reload REFUSED: with the keys that wait for a restart kept, {}", fault);
			}
			log::error("config reload REFUSED: nothing was applied, the server keeps the config it is running.");
			return std::nullopt;
		}
		m_content_hash = loaded.content_hash;
		m_seen = std::move(loaded.document);
		for (const std::string& line : plan.lines)
		{
			log::info("{}", line);
		}
		for (const std::string& warning : plan.warnings)
		{
			log::warning("{}", warning);
		}
		if (plan.lines.empty() && plan.warnings.empty())
		{
			log::info("config reload: the files changed but no key did");
		}
		if (!plan.changed)
		{
			return std::nullopt;
		}
		log::info("config reload: {} key(s) applied", plan.applied);
		m_running = std::move(plan.running);
		return build_world_config(m_running);
	}

#ifdef DEF_CLAUDE_TESTING
	// self_test_world_config's helpers.
	namespace
	{

		// A value of the key's kind, inside its range, that differs from `current`.
		[[nodiscard]] nlohmann::json another_value(const key_spec& spec, const nlohmann::json& current)
		{
			constexpr double step = 1.0;
			constexpr double half = 0.5;
			const auto moved = [&spec](double value)
			{
				// a 0 default in a range narrower than one step (experience.growth) halves to itself: take half the top
				if (value + step <= spec.high)
				{
					return value + step;
				}
				return value != 0.0 ? value * half : spec.high * half;
			};
			switch (spec.kind)
			{
			case value_kind::boolean:
				return !current.get<bool>();
			case value_kind::integer:
			{
				const std::int64_t value = current.get<std::int64_t>();
				return static_cast<double>(value) + step <= spec.high ? value + 1 : value - 1;
			}
			case value_kind::number:
				return moved(current.get<double>());
			case value_kind::text:
				return current.get<std::string>() + "x";
			case value_kind::number_map:
			{
				nlohmann::json changed = current;
				nlohmann::json& first = changed.begin().value();
				first = moved(first.get<double>());
				return changed;
			}
			case value_kind::number_list:
			{
				nlohmann::json changed = current;
				changed[0] = moved(changed[0].get<double>());
				return changed;
			}
			case value_kind::block:
				break;
			}
			return current;
		}

		// Every tunable the runtime reads, compared whole.
		[[nodiscard]] bool same_config(const world_config& left, const world_config& right)
		{
			return left.combat == right.combat && left.leveling == right.leveling && left.ground == right.ground &&
			       left.sky == right.sky && left.creatures == right.creatures &&
			       left.players == right.players && left.chat == right.chat && left.scripts == right.scripts && left.statistics == right.statistics &&
			       left.summons == right.summons &&
			       left.shop == right.shop && left.city_tax_percent == right.city_tax_percent &&
			       left.buyback_pool_max == right.buyback_pool_max && left.ledger_enforce == right.ledger_enforce &&
			       left.ledger_audit_minutes == right.ledger_audit_minutes &&
			       left.economy_pause_seconds == right.economy_pause_seconds &&
			       left.city_hall == right.city_hall &&
			       left.max_players == right.max_players;
		}

		// The log lines written while a check runs, in order (log::set_observer).
		struct log_capture
		{
			std::vector<std::string> lines;

			static void on_line(void* context, log::level entry_level, std::string_view message)
			{
				static_cast<log_capture*>(context)->lines.push_back(
					std::format("{}: {}", static_cast<int>(entry_level), message));
			}
		};

		// Keys app.cpp reads itself at boot; build_world_config has no field for them.
		[[nodiscard]] bool is_process_key(std::string_view path)
		{
			constexpr std::array<std::string_view, 6> process_keys = {"bind_address", "port", "interserver_port",
			                                                          "assets_dir", "database.",
			                                                          "claude_testing_persistence"};
			return std::any_of(process_keys.begin(), process_keys.end(),
			                   [path](std::string_view key) { return path.starts_with(key); });
		}

	} // namespace

	bool self_test_world_config(const std::filesystem::path& scratch_dir)
	{
		hb::shared::util::self_test_checks check;
		const hb::shared::config::key_table& table = world_key_table();
		const nlohmann::json defaults = table.defaults();

		// THE TABLE IS SOUND: every row is described, the defaults pass their own checks and rules.
		std::vector<std::string> faults;
		std::vector<std::string> unknown;
		table.check(defaults, "defaults", faults, unknown);
		bool described = true;
		constexpr std::size_t reload_class_count = 3; // live, new_only, restart
		std::array<std::size_t, reload_class_count> per_class{};
		for (const key_spec& spec : table.keys())
		{
			described = described && !spec.description.empty() &&
			            (spec.reload != reload_class::new_only || !spec.new_scope.empty());
			++per_class[static_cast<std::size_t>(spec.reload)];
		}
		log::info("world config table: {} key(s) - {} live, {} new-only, {} restart", table.keys().size(),
		          per_class[static_cast<std::size_t>(reload_class::live)],
		          per_class[static_cast<std::size_t>(reload_class::new_only)],
		          per_class[static_cast<std::size_t>(reload_class::restart)]);
		check(described && faults.empty() && unknown.empty() && cross_check_world_config(defaults).empty(),
		      "world config: every key has a description, and the defaults pass every check");

		// HB-0770: the three retired defense keys are reported as read by nothing; a base block cap above the hard
		// cap is refused.
		const nlohmann::json retired = {
			{"combat", {{"critical_flat_bonus", 0}, {"defense", {{"k", 60}, {"cap", 0.8}}}}}};
		std::vector<std::string> retired_faults;
		std::vector<std::string> retired_unknown;
		table.check(retired, "retired", retired_faults, retired_unknown);
		const auto reported = [&retired_unknown](std::string_view path)
		{
			return std::ranges::any_of(retired_unknown, [path](const std::string& entry)
			                           { return entry.find(path) != std::string::npos; });
		};
		check(retired_faults.empty() && reported("'combat.critical_flat_bonus'") && reported("'combat.defense.k'") &&
		          reported("'combat.defense.cap'") && !reported("'combat.defense.roll_min_pct'"),
		      "world config: the retired combat.defense k and cap and combat.critical_flat_bonus are reported unknown");

		// ONE SOURCE OF DEFAULTS: the table's defaults build exactly what the parsers seed on an empty file.
		const world_config seeded = build_world_config(nlohmann::json::object());
		const world_config from_table = build_world_config(defaults);
		check(same_config(seeded, from_table), "world config: the table's defaults equal the parsers' own");

		// EVERY KEY IS READ: moving any one tunable key moves the built config.
		std::string unread;
		for (const key_spec& spec : table.keys())
		{
			if (is_process_key(spec.path))
			{
				continue;
			}
			nlohmann::json moved = defaults;
			const nlohmann::json other = another_value(spec, spec.fallback);
			std::vector<std::string> move_faults;
			std::vector<std::string> move_unknown;
			hb::shared::config::key_table::set_value(moved, spec.path, other);
			table.check(moved, "moved", move_faults, move_unknown);
			if (!move_faults.empty() || same_config(build_world_config(moved), from_table))
			{
				unread += unread.empty() ? spec.path : ", " + spec.path;
			}
		}
		if (!unread.empty())
		{
			log::error("world config: key(s) the build does not read: {}", unread);
		}
		check(unread.empty(), "world config: every tunable key in the table changes the config the runtime is built from");

		// THE WRITTEN FILE: the commented template reads back as the defaults.
		const std::string written = table.commented_template(world_config_header());
		check(nlohmann::json::parse(written, nullptr, true, true) == defaults &&
		          written.find("\"claude_testing_persistence\"") == std::string::npos &&
		          written.find("// Multiplies every creature's rolled damage") != std::string::npos,
		      "world config: the commented worldserver.json parses back to the defaults and leaves the test block out");

		// TWO-KEY RULES.
		const auto with = [&defaults](std::string_view path, const nlohmann::json& value)
		{
			nlohmann::json document = defaults;
			hb::shared::config::key_table::set_value(document, path, value);
			return document;
		};
		constexpr int above_hit_max = 100;
		constexpr int refill_below_interval_seconds = 5; // the seeded MP tick waits 20 s
		constexpr int regen_interval_over_refill_ms = 400'000; // longer than the seeded 200 s MP refill
		check(cross_check_world_config(with("combat.hit.chance_min_pct", above_hit_max)).size() == 1 &&
		          cross_check_world_config(with("combat.regen.mp.empty_to_full_seconds", refill_below_interval_seconds))
		                  .size() == 1 &&
		          cross_check_world_config(with("combat.regen.sp.interval_ms", regen_interval_over_refill_ms)).size() == 2 &&
		          cross_check_world_config(with("sky.dwell_min_seconds", 1000.0)).size() == 1,
		      "world config: a minimum above its maximum is a fault");
		constexpr double above_mana_max_seconds = 11.0;
		constexpr int above_mana_max_percent = 6;
		check(cross_check_world_config(with("creatures.mana_regen_min_seconds", above_mana_max_seconds)).size() == 1 &&
		          cross_check_world_config(with("creatures.mana_regen_min_percent", above_mana_max_percent)).size() == 1,
		      "world config: a creature mana regen minimum (seconds or percent) above its maximum is a fault");
		// The total is derived, not a key (user, 2026-10-03): an old file that still names it is warned about only.
		std::vector<std::string> old_total_faults;
		std::vector<std::string> old_total_unknown;
		constexpr int old_total = 560;
		table.check(with("combat.stat_caps.total", old_total), "an old file", old_total_faults, old_total_unknown);
		const world_config seeded_rules = build_world_config(defaults);
		constexpr int derived_default_total = 557; // 80 + 3 x 159
		constexpr int narrow_cap = 30;              // 7 x 30 = 210 binds before the levels do
		combat_config narrow = seeded_rules.combat;
		narrow.stat_cap_per = narrow_cap;
		check(old_total_faults.empty() && old_total_unknown.size() == 1 &&
		          stat_total_max(seeded_rules.combat, seeded_rules.leveling) == derived_default_total &&
		          stat_total_max(narrow, seeded_rules.leveling) ==
		              narrow_cap * static_cast<int>(hb::shared::net::character_stat_count),
		      "world config: the stat total is derived from the level cap, points per level and the per-stat cap; an old "
		      "total key is an unknown-key warning, never a refusal");

		// THE RELOAD PLAN.
		constexpr int held_stat = 150;
		constexpr int held_level = 90;
		held_maxima held;
		held.per_stat = held_stat;
		held.level = held_level;
		const auto says = [](const std::vector<std::string>& lines, std::string_view text)
		{
			return std::any_of(lines.begin(), lines.end(),
			                   [text](const std::string& line) { return line.find(text) != std::string::npos; });
		};
		constexpr int new_dash = 7;
		const reload_plan live = plan_reload(defaults, defaults, with("combat.dash_flat_bonus", new_dash), held);
		check(live.changed && live.warnings.empty() && live.lines.size() == 1 &&
		          live.lines.front() == "config: combat.dash_flat_bonus: 0 -> 7 [live]" &&
		          *hb::shared::config::key_table::value_at(live.running, "combat.dash_flat_bonus") == new_dash,
		      "config reload: a live key is applied, with one line giving the key, old and new value and [live]");
		constexpr int new_lifetime_ms = 60000;
		const reload_plan new_only = plan_reload(defaults, defaults, with("items.ground.lifetime_ms", new_lifetime_ms), held);
		check(new_only.changed &&
		          says(new_only.lines, "items.ground.lifetime_ms: 300000 -> 60000 [applies to new only: items dropped "
		                               "after the change]"),
		      "config reload: a new-only key is applied and its line says what it applies to");
		// HB-0282: the bag limit's top is one snapshot frame, and lowering it is accepted as a live key.
		constexpr int bag_soft_cap = static_cast<int>(hb::shared::net::max_inventory_items);
		constexpr int lowered_bag_limit = 10;
		constexpr std::string_view bag_limit_path = "items.inventory_max";
		std::vector<std::string> at_cap_faults;
		std::vector<std::string> over_cap_faults;
		std::vector<std::string> bag_unknown;
		table.check(with(bag_limit_path, bag_soft_cap), "at the cap", at_cap_faults, bag_unknown);
		table.check(with(bag_limit_path, bag_soft_cap + 1), "over the cap", over_cap_faults, bag_unknown);
		const reload_plan bag_lowered = plan_reload(defaults, defaults, with(bag_limit_path, lowered_bag_limit), held);
		check(at_cap_faults.empty() && over_cap_faults.size() == 1 && bag_lowered.changed &&
		          bag_lowered.warnings.empty() &&
		          says(bag_lowered.lines, "items.inventory_max: 50 -> 10 [live]") &&
		          !says(bag_lowered.lines, "ground_items"),
		      "config reload: the bag limit ranges 1 to the snapshot bound and a lower value is applied live");
		constexpr int new_port = 12999;
		const nlohmann::json port_moved = with("port", new_port);
		const reload_plan restart = plan_reload(defaults, defaults, port_moved, held);
		check(!restart.changed && restart.lines.empty() && says(restart.warnings, "[needs a restart]") &&
		          says(restart.warnings, "NOT applied") && restart.running == defaults,
		      "config reload: a restart key that changed is named as needing a restart and is not applied");
		const reload_plan restored = plan_reload(defaults, port_moved, defaults, held);
		check(!restored.changed && restored.warnings.empty() && says(restored.lines, "back to") &&
		          restored.applied == 0,
		      "config reload: a restart key put back is reported once, as back to the running value");
		// HB-0311: a key the client mirrors is live; the runtime pushes it after the swap.
		constexpr int new_swing_ms = 500;
		const reload_plan swing = plan_reload(defaults, defaults, with("combat.attack_swing_ms", new_swing_ms), held);
		check(swing.changed && swing.warnings.empty() &&
		          says(swing.lines, "config: combat.attack_swing_ms: 600 -> 500 [live]") &&
		          *hb::shared::config::key_table::value_at(swing.running, "combat.attack_swing_ms") == new_swing_ms,
		      "config reload: a key the client mirrors (the swing) is applied live");
		constexpr int low_cap = 120;
		constexpr int fine_cap = 180;
		const reload_plan refused = plan_reload(defaults, defaults, with(stat_cap_per_path, low_cap), held);
		const reload_plan allowed = plan_reload(defaults, defaults, with(stat_cap_per_path, fine_cap), held);
		check(!refused.changed && says(refused.warnings, "REFUSED: a character holds 150") &&
		          says(refused.warnings, "keeping 200") && allowed.changed && allowed.warnings.empty(),
		      "config reload: a per-stat cap lowered below what a character holds is refused, the old value kept");
		constexpr int low_level = 50;
		check(says(plan_reload(defaults, defaults, with(max_level_path, low_level), held).warnings,
		           "REFUSED: a character holds 90") &&
		          !says(plan_reload(defaults, defaults, with(max_level_path, held_level), held).warnings, "REFUSED"),
		      "config reload: the level cap is held the same way; a cap at what is held passes");
		// Lowering points_per_level is allowed (user, 2026-10-03): over-spent characters are reset at their next entry.
		constexpr int fewer_points = 1;
		const reload_plan fewer = plan_reload(defaults, defaults, with(points_per_level_path, fewer_points), held);
		check(fewer.changed && says(fewer.warnings, "RETROACTIVE") && says(fewer.warnings, "reset to 10") &&
		          !says(fewer.warnings, "REFUSED"),
		      "config reload: a lowered points_per_level is applied and logged loudly: over-spent characters are reset");
		check(says(plan_reload(defaults, defaults, with(max_level_path, held_level), held).warnings,
		           "the highest level a character holds"),
		      "config reload: a level cap lowered to exactly the highest held level is applied with a loud warning");
		// HB-0313: a stat is a u16 on the wire, so a per-stat cap above 65535 is refused.
		constexpr int wire_stat_max = 65535;
		std::vector<std::string> wide_faults;
		std::vector<std::string> wide_unknown;
		std::vector<std::string> wire_faults;
		table.check(with(stat_cap_per_path, wire_stat_max + 1), "past the wire", wide_faults, wide_unknown);
		table.check(with(stat_cap_per_path, wire_stat_max), "at the wire", wire_faults, wide_unknown);
		check(wide_faults.size() == 1 && wire_faults.empty(),
		      "config: a per-stat cap ranges up to 65535, what a stat can be on the wire");
		// The shop rates are rounded to the per-mille numbers world_rules sends.
		constexpr double unrounded_quarter = 0.2504;
		const nlohmann::json priced = with("shop.repair_rate", unrounded_quarter);
		const world_config priced_config = build_world_config(priced);
		constexpr std::int32_t quarter_rate = 250;
		check(build_world_config(defaults).shop == hb::shared::game::shop_rates{} &&
		          priced_config.shop.repair_rate_per_mille == quarter_rate,
		      "config: the shop rates build as per-mille, rounded to 0.001, and default to the shared shop_rates");
		// HB-0318: a refused cap taken back out of the file (seen holds the refused value, the file the running one)
		// moves nothing: no "200 -> 200" line, nothing counted as applied, nothing to push.
		const nlohmann::json refused_seen = with(stat_cap_per_path, low_cap);
		const reload_plan taken_back = plan_reload(defaults, refused_seen, defaults, held);
		check(!taken_back.changed && taken_back.applied == 0 && taken_back.warnings.empty() &&
		          taken_back.lines.size() == 1 && says(taken_back.lines, "back to 200") &&
		          !says(taken_back.lines, "->") && taken_back.running == defaults,
		      "config reload: a refused key taken back logs no X -> X change and counts no applied key");
		nlohmann::json back_and_moved = defaults;
		hb::shared::config::key_table::set_value(back_and_moved, "combat.dash_flat_bonus", new_dash);
		const reload_plan back_with_live = plan_reload(defaults, refused_seen, back_and_moved, held);
		check(back_with_live.changed && back_with_live.applied == 1 && back_with_live.lines.size() == 2,
		      "config reload: with a real change beside a taken-back key, exactly the real one is counted applied");

		// a refused cap does not stop the rest of the same save
		nlohmann::json mixed = with(stat_cap_per_path, low_cap);
		hb::shared::config::key_table::set_value(mixed, "combat.dash_flat_bonus", new_dash);
		const reload_plan both = plan_reload(defaults, defaults, mixed, held);
		check(both.changed && says(both.warnings, "REFUSED") &&
		          *hb::shared::config::key_table::value_at(both.running, "combat.dash_flat_bonus") == new_dash &&
		          *hb::shared::config::key_table::value_at(both.running, stat_cap_per_path) ==
		              *hb::shared::config::key_table::value_at(defaults, stat_cap_per_path),
		      "config reload: a refused cap keeps its value while the other keys of the save are applied");

		// THE RELOADER ON REAL FILES: the base file as the server writes it, an override beside it.
		std::error_code code;
		std::filesystem::create_directories(scratch_dir, code);
		const std::filesystem::path base_file = scratch_dir / "world_config_self_test.json";
		const std::filesystem::path local_file = hb::shared::config::local_override_of(base_file);
		using hb::shared::util::write_test_file;
		const auto settle = [](config_reloader& reloader, const held_maxima& maxima)
		{
			// a change is acted on at the second poll that sees the same stamp
			std::optional<world_config> first = reloader.poll(maxima);
			if (first.has_value())
			{
				return first;
			}
			return reloader.poll(maxima);
		};
		std::filesystem::remove(base_file, code);
		std::filesystem::remove(local_file, code);
		const std::optional<hb::shared::config::candidate> booted =
			hb::shared::config::load_at_boot(table, base_file, local_file, world_config_header());
		check(booted.has_value() && std::filesystem::exists(base_file) && booted->document == defaults,
		      "config boot: a missing worldserver.json is written with its comments and loads as the defaults");
		if (booted.has_value())
		{
			config_reloader reloader(base_file, local_file, *booted);
			check(!reloader.poll(held).has_value() && !reloader.poll(held).has_value(),
			      "config reload: nothing happens while the files hold still");
			write_test_file(local_file,
			                "{\n  // a tuning session\n  \"creatures\": { \"damage_factor\": 2.0 },\n  \"port\": 12999\n}\n");
			const bool waits = !reloader.poll(held).has_value();
			const std::optional<world_config> doubled = reloader.poll(held);
			check(waits && doubled.has_value() && doubled->creatures.damage_factor == 2.0 &&
			          doubled->combat == seeded.combat,
			      "config reload: an override saved beside the base file is applied one poll after it stops moving, the "
			      "restart key in it left alone");
			write_test_file(local_file, "{\n  \"creatures\": { \"damage_factor\": 3.0 \n");
			const std::optional<world_config> broken = settle(reloader, held);
			write_test_file(local_file, "{\n  \"creatures\": { \"damage_factor\": \"3.0\" } }\n");
			const std::optional<world_config> mistyped = settle(reloader, held);
			write_test_file(local_file, "{\n  \"creatures\": { \"damage_factor\": -3.0 } }\n");
			const std::optional<world_config> out_of_range = settle(reloader, held);
			check(!broken.has_value() && !mistyped.has_value() && !out_of_range.has_value(),
			      "config reload: a syntax error, a wrong type and an out-of-range value are each refused whole");
			// HB-0285: a misspelt key is warned about in a save that is refused, ahead of the refusal.
			static log_capture refused_log;
			refused_log.lines.clear();
			hb::log::set_observer(&log_capture::on_line, &refused_log);
			write_test_file(local_file, "{\n  \"creatures\": { \"damge_factor\": 1.0, \"damage_factor\": -3.0 } }\n");
			const std::optional<world_config> typo_refused = settle(reloader, held);
			hb::log::set_observer(nullptr, nullptr);
			const auto position_of = [](const std::vector<std::string>& lines, std::string_view text)
			{
				const auto found = std::find_if(lines.begin(), lines.end(), [text](const std::string& line)
				                                { return line.find(text) != std::string::npos; });
				return static_cast<std::size_t>(found - lines.begin());
			};
			const std::size_t warned_at = position_of(refused_log.lines, "unknown key 'creatures.damge_factor'");
			const std::size_t refused_at = position_of(refused_log.lines, "config reload REFUSED");
			check(!typo_refused.has_value() && warned_at < refused_log.lines.size() && warned_at < refused_at,
			      "config reload: an unknown key is warned about in a refused save, ahead of the refusal");
			write_test_file(local_file, "{\n  \"creatures\": { \"damage_factor\": 3.0, \"wander_stay_chance\": 0.5 } }\n");
			const std::optional<world_config> fixed = settle(reloader, held);
			check(fixed.has_value() && fixed->creatures.damage_factor == 3.0 && fixed->creatures.wander_stay_chance == 0.5,
			      "config reload: the fixed file is applied, from the value that was kept while it was refused");
			write_test_file(local_file, "{\n  \"creatures\": { \"damage_factor\": 3.0, \"wander_stay_chance\": 0.5 } }\n");
			check(!settle(reloader, held).has_value(), "config reload: saving the same content again applies nothing");
			std::filesystem::remove(local_file, code);
			const std::optional<world_config> removed = settle(reloader, held);
			check(removed.has_value() && same_config(*removed, seeded),
			      "config reload: removing the override puts every key back to the base file's value");
		}
		// A bad file at boot is refused, never replaced by defaults.
		write_test_file(local_file, "{ \"creatures\": { \"damage_factor\": } }");
		check(!hb::shared::config::load_at_boot(table, base_file, local_file, world_config_header()).has_value(),
		      "config boot: a syntax error in either file refuses the boot (the two REFUSED lines above are this check)");
		std::filesystem::remove(base_file, code);
		std::filesystem::remove(local_file, code);
		return check.ok();
	}
#endif

} // namespace hb::server
