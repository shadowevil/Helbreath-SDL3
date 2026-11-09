#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/affix.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0875: creature drops - the spiral, the gold roll, the no-drop cases and the placement walk. Debug builds only.
// Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		namespace game = hb::shared::game;

		// 1999 ITEMSPREAD_FIEXD_COORD (HGServer/Game.cpp:48030): the spiral the drops follow, verbatim.
		constexpr std::size_t spread_1999_tiles = 25;
		constexpr std::array<std::pair<int, int>, spread_1999_tiles> spread_1999 = {{
			{0, 0},  {1, 0},  {1, 1},   {0, 1},   {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1},
			{2, -1}, {2, 0},  {2, 1},   {2, 2},   {1, 2},  {0, 2},  {-1, 2},  {-2, 2}, {-2, 1},
			{-2, 0}, {-2, -1}, {-2, -2}, {-1, -2}, {0, -2}, {1, -2}, {2, -2},
		}};

		// --- the seeded statistical check (plan sect. 8) ---
		constexpr int stat_trials = 100'000;
		constexpr double z_bound = 4.0;          // |z| per entry; a false alarm is about 1 in 15,000 per entry
		constexpr double small_expected = 20.0;  // below this expected count only an upper bound is checked
		constexpr double scale = static_cast<double>(drop_chance_scale);

		// An observed count against its binomial expectation: |z| < z_bound, or for a tiny expectation an upper bound
		// of expected + z sd + z^2 (a Poisson tail that never fails a correct roll by chance).
		[[nodiscard]] bool count_fits(int observed, int trials, double probability, double& z)
		{
			const double expected = trials * probability;
			const double sd = std::sqrt(expected * (1.0 - probability));
			if (expected < small_expected)
			{
				z = 0.0;
				return observed <= expected + z_bound * std::sqrt(expected) + z_bound * z_bound;
			}
			z = sd > 0.0 ? (observed - expected) / sd : 0.0;
			return std::abs(z) < z_bound;
		}

		// Each entry's effective chance under rarest-first: its own chance times every rarer one failing; the 1.0
		// pool shares what is left evenly. Keyed by item id (unique within a list).
		[[nodiscard]] std::map<std::int64_t, double> effective_chances(const drop_list& list)
		{
			std::map<std::int64_t, double> chances;
			double all_failed = 1.0;
			for (const drop_list_entry& entry : list.ordered)
			{
				const double own = entry.chance / scale;
				chances[entry.item_id] = own * all_failed;
				all_failed *= 1.0 - own;
			}
			for (const drop_list_entry& entry : list.certain)
			{
				chances[entry.item_id] = all_failed / static_cast<double>(list.certain.size());
			}
			return chances;
		}

		// stat_trials seeded rolls of a list; every entry's rate fits its effective chance, and nothing outside it
		// drops. `detail` names the worst entry.
		[[nodiscard]] bool list_rates_fit(const drop_list& list, std::uint64_t seed, std::string& detail)
		{
			hb::shared::util::rng random(seed);
			const drop_draw draw = [&random](int low, int high) { return random.range(low, high); };
			constexpr double as_authored = 1.0;
			std::map<std::int64_t, int> counts;
			for (int trial = 0; trial < stat_trials; ++trial)
			{
				if (const std::optional<drop_grant> got = drop_list_catalog::roll(list, as_authored, draw))
				{
					++counts[got->item_id];
				}
			}
			const std::map<std::int64_t, double> expected = effective_chances(list);
			bool fits = true;
			double worst = 0.0;
			for (const auto& [item_id, count] : counts)
			{
				fits = fits && expected.contains(item_id);
			}
			for (const auto& [item_id, probability] : expected)
			{
				double z = 0.0;
				const auto seen = counts.find(item_id);
				const int observed = seen != counts.end() ? seen->second : 0;
				fits = count_fits(observed, stat_trials, probability, z) && fits;
				if (std::abs(z) >= std::abs(worst))
				{
					worst = z;
					detail = std::format("worst item {}: {} of {} for an effective {:.5f}, z {:.2f}", item_id,
					                     observed, stat_trials, probability, z);
				}
			}
			return fits;
		}
	}

	bool world_runtime::self_test_creature_drops(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;

		// --- the spiral (pure) ---
		bool matches_1999 = true;
		for (std::size_t index = 0; index < spread_1999.size(); ++index)
		{
			const game::tile_coord offset = drop_spiral_offset(static_cast<int>(index));
			matches_1999 = matches_1999 && offset.x == spread_1999[index].first && offset.y == spread_1999[index].second;
		}
		constexpr int ring_three_first = static_cast<int>(spread_1999_tiles);
		constexpr game::tile_coord ring_three_start{3, -2};
		const game::tile_coord ring_three = drop_spiral_offset(ring_three_first);
		constexpr int one_ring = 1;
		constexpr int four_rings = 4;
		constexpr int one_ring_tiles = 9;
		constexpr int four_ring_tiles = 81;
		check(matches_1999 && ring_three.x == ring_three_start.x && ring_three.y == ring_three_start.y &&
		          drop_spiral_tile_count(one_ring) == one_ring_tiles &&
		          drop_spiral_tile_count(four_rings) == four_ring_tiles,
		      "creature drops: the spiral is 1999's 25 tiles, ring 3 starts at (3,-2), a ring limit counts its tiles");

		// a blocked tile is passed over; nothing past the ring limit
		const auto east_blocked = [](game::tile_coord offset) { return !(offset.x == 1 && offset.y == 0); };
		const auto nothing_usable = [](game::tile_coord) { return false; };
		constexpr int ring_limit_one = 1;
		check(find_drop_tile(1, ring_limit_one, east_blocked) == 2 && find_drop_tile(0, ring_limit_one, east_blocked) == 0 &&
		          !find_drop_tile(0, ring_limit_one, nothing_usable).has_value() &&
		          !find_drop_tile(one_ring_tiles, ring_limit_one, east_blocked).has_value(),
		      "creature drops: a blocked spiral tile is skipped, and the walk ends at the ring limit");

		// --- the gold roll (pure) ---
		constexpr int gold_low = 1;
		constexpr int gold_high = 4;
		constexpr int certain = game::affix_roll_chance_scale;
		constexpr double as_authored = 1.0; // a multiplier that leaves a chance as authored
		constexpr double switched_off = 0.0;
		constexpr std::uint64_t gold_seed = 8751;
		constexpr int gold_trials = 2000;
		creature_template gold_tmpl;
		gold_tmpl.gold_drop_chance = certain;
		gold_tmpl.gold_drop_min = gold_low;
		gold_tmpl.gold_drop_max = gold_high;
		hb::shared::util::rng random(gold_seed);
		const drop_draw live = [&random](int low, int high) { return random.range(low, high); };
		bool in_range = true;
		bool saw_low = false;
		bool saw_high = false;
		for (int i = 0; i < gold_trials; ++i)
		{
			const int amount = roll_gold_amount(gold_tmpl, as_authored, live);
			in_range = in_range && amount >= gold_low && amount <= gold_high;
			saw_low = saw_low || amount == gold_low;
			saw_high = saw_high || amount == gold_high;
		}
		creature_template no_gold = gold_tmpl;
		no_gold.gold_drop_chance = 0;
		// shop keepers and war structures: a chance authored with a 0..0 amount (0209) places nothing
		creature_template zero_amount = gold_tmpl;
		zero_amount.gold_drop_min = 0;
		zero_amount.gold_drop_max = 0;
		check(in_range && saw_low && saw_high && roll_gold_amount(no_gold, as_authored, live) == 0 &&
		          roll_gold_amount(gold_tmpl, switched_off, live) == 0 && roll_gold_amount(zero_amount, as_authored, live) == 0,
		      "creature drops: gold is uniform in gold_drop_min..max; chance 0, a 0 multiplier or a 0..0 amount drops "
		      "none");

		// --- the walk on a live runtime ---
		constexpr int field_half = 4;
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "creature drops: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		const item_definition* gold = rig.items.definition_of(rig.items.gold_item_id());
		const item_definition* plain = nullptr;
		for (const auto& [id, def] : rig.items.definitions())
		{
			if (def.affix_store_id == 0 && id != rig.items.gold_item_id() && (plain == nullptr || id < plain->id))
			{
				plain = &def;
			}
		}
		check(gold != nullptr && plain != nullptr, "creature drops: hb_world holds the gold item and a plain item");
		if (gold == nullptr || plain == nullptr)
		{
			return check.ok();
		}

		// --- seeded statistics (plan sect. 8): real 0209 lists, a synthetic one with a 1.0 pool, and the gold ---
		constexpr std::array<std::string_view, 4> real_lists = {"slime_common", "orc_common", "abaddon_common",
		                                                         "tigerworm_rare"};
		std::uint64_t list_seed = gold_seed;
		for (const std::string_view name : real_lists)
		{
			const drop_list* list = rig.creatures.drop_lists().list_named(name);
			std::string detail = "the list is not in hb_world";
			const bool fits = list != nullptr && list_rates_fit(*list, ++list_seed, detail);
			check(fits, std::format("creature drops: over {} seeded rolls of '{}' each entry's rate fits its "
			                        "rarest-first effective chance ({})",
			                        stat_trials, name, detail));
		}
		constexpr int synthetic_rare = 500;     // 0.05
		constexpr int synthetic_common = 2000;  // 0.20
		constexpr std::int64_t rare_id = 1;
		constexpr std::int64_t common_id = 2;
		constexpr std::int64_t pool_a_id = 3;
		constexpr std::int64_t pool_b_id = 4;
		const drop_list synthetic = drop_list_catalog::make_list({{.item_id = rare_id, .chance = synthetic_rare},
		                                                          {.item_id = common_id, .chance = synthetic_common},
		                                                          {.item_id = pool_a_id, .chance = drop_chance_scale},
		                                                          {.item_id = pool_b_id, .chance = drop_chance_scale}});
		std::string synthetic_detail;
		check(list_rates_fit(synthetic, ++list_seed, synthetic_detail),
		      std::format("creature drops: a synthetic list with a 1.0 pool fits its effective chances ({})",
		                  synthetic_detail));

		constexpr int stat_gold_chance = 2100; // 0.21, the 1999 rate
		creature_template stat_gold = gold_tmpl;
		stat_gold.gold_drop_chance = stat_gold_chance;
		hb::shared::util::rng gold_random(++list_seed);
		const drop_draw gold_draw = [&gold_random](int low, int high) { return gold_random.range(low, high); };
		std::map<int, int> amounts;
		int gold_hits = 0;
		for (int trial = 0; trial < stat_trials; ++trial)
		{
			const int amount = roll_gold_amount(stat_gold, as_authored, gold_draw);
			if (amount > 0)
			{
				++gold_hits;
				++amounts[amount];
			}
		}
		double gold_z = 0.0;
		bool gold_fits = count_fits(gold_hits, stat_trials, stat_gold_chance / scale, gold_z);
		constexpr int gold_values = gold_high - gold_low + 1;
		for (int value = gold_low; value <= gold_high; ++value)
		{
			double value_z = 0.0;
			gold_fits = gold_fits && count_fits(amounts[value], gold_hits, as_authored / gold_values, value_z);
		}
		check(gold_fits, std::format("creature drops: over {} seeded passes gold drops at its chance ({} hits, z "
		                             "{:.2f}) and evenly over {}..{}",
		                             stat_trials, gold_hits, gold_z, gold_low, gold_high));

		constexpr int test_creature_id = self_test_ids::drops_test_creature_id;
		constexpr std::int64_t primary_list = self_test_ids::drops_test_creature_id;
		constexpr std::int64_t secondary_list = self_test_ids::drops_secondary_list;
		constexpr std::uint32_t player_id = 0x7F000875;
		constexpr std::int64_t player_character = 9875;
		constexpr std::uint32_t victim_guid = creature_guid_base + 875;
		constexpr int nine_passes = 9;
		rig.creatures.self_test_define_drop_list(primary_list, {{.item_id = plain->id, .chance = certain}});
		rig.creatures.self_test_define_drop_list(secondary_list, {{.item_id = plain->id, .chance = certain}});
		creature_template tmpl;
		tmpl.id = test_creature_id;
		tmpl.internal_name = "drop_test";
		tmpl.primary_drop_list_id = primary_list;
		tmpl.secondary_drop_list_id = secondary_list;
		tmpl.drop_passes_min = nine_passes;
		tmpl.drop_passes_max = nine_passes;
		tmpl.gold_drop_chance = certain;
		tmpl.gold_drop_min = gold_low;
		tmpl.gold_drop_max = gold_high;
		const auto define = [&rig](const creature_template& t) { rig.creatures.self_test_define_template(t); };
		define(tmpl);

		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		sim.m_clients.reserve(1); // the session is held by reference below
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x,
		                                                    centre.y);
		npc victim = self_test_creature(victim_guid, map_id, centre.x, centre.y);
		victim.creature_id = test_creature_id;
		sim.m_combat.drops.spiral_ring_limit = field_half;
		const std::size_t baseline = sim.m_ground_items.size();
		// the drops since the baseline, in placement order, as spiral indices (or -1 off the spiral)
		const auto layout = [&]()
		{
			std::vector<std::pair<int, const ground_item*>> placed;
			for (std::size_t at = baseline; at < sim.m_ground_items.size(); ++at)
			{
				const ground_item& item = sim.m_ground_items[at];
				int index = -1;
				for (int probe = 0; probe < drop_spiral_tile_count(field_half); ++probe)
				{
					const game::tile_coord offset = drop_spiral_offset(probe);
					if (item.x == centre.x + offset.x && item.y == centre.y + offset.y)
					{
						index = probe;
					}
				}
				placed.emplace_back(index, &item);
			}
			return placed;
		};
		const auto clear_drops = [&]()
		{
			sim.m_ground_items.resize(baseline);
			sim.m_pending_secondary_drops.clear();
		};
		constexpr double kill_at = 100.0; // monotonic seconds of the direct kills below

		// no drops: drops_nothing, a summon, no player killer
		creature_template nothing = tmpl;
		nothing.drops_nothing = true;
		define(nothing);
		const std::size_t from_flagged = sim.roll_creature_drops(victim, &player, kill_at);
		define(tmpl);
		npc summon = victim;
		summon.summoner_character_id = player_character;
		const std::size_t from_summon = sim.roll_creature_drops(summon, &player, kill_at);
		const std::size_t from_no_killer = sim.roll_creature_drops(victim, nullptr, kill_at);
		check(from_flagged == 0 && from_summon == 0 && from_no_killer == 0 && sim.m_ground_items.size() == baseline,
		      "creature drops: none from a drops_nothing creature, a summon, or a kill with no player killer");

		// the cursor moves only on a drop: items never roll (multiplier 0), gold every pass, so nine gold on 0..8
		sim.m_combat.drops.item_chance_multiplier = switched_off;
		const std::size_t gold_only = sim.roll_creature_drops(victim, &player, kill_at);
		const std::vector<std::pair<int, const ground_item*>> gold_layout = layout();
		bool gapless = gold_layout.size() == static_cast<std::size_t>(nine_passes);
		for (std::size_t at = 0; gapless && at < gold_layout.size(); ++at)
		{
			const ground_item& item = *gold_layout[at].second;
			gapless = gold_layout[at].first == static_cast<int>(at) && item.item_id == gold->id &&
			          item.quantity >= gold_low && item.quantity <= gold_high && !item.owner_character_id.has_value() &&
			          !item.owner_protect_until.has_value();
		}
		check(gold_only == static_cast<std::size_t>(nine_passes) && gapless,
		      std::format("creature drops: a pass that drops no item leaves no gap - nine gold on spiral tiles 0..8, "
		                  "unowned ({} placed)",
		                  gold_only));

		// a full tile is skipped: at one item a tile, the next kill's gold lands past the nine taken tiles
		const int tile_cap = sim.m_ground.per_tile_max;
		sim.m_ground.per_tile_max = 1;
		creature_template one_pass = tmpl;
		one_pass.drop_passes_min = 1;
		one_pass.drop_passes_max = 1;
		define(one_pass);
		static_cast<void>(sim.roll_creature_drops(victim, &player, kill_at));
		const std::vector<std::pair<int, const ground_item*>> after_full = layout();
		check(after_full.size() == static_cast<std::size_t>(nine_passes) + 1 &&
		          after_full.back().first == nine_passes,
		      "creature drops: full tiles are passed over - the next drop takes the first tile with room");
		{
			// HB-0845: a refused drop unit's piles leave memory (their inserts never landed); the landed ones stay
			std::optional<write_unit> refused;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == unit_creature_drop)
				{
					refused = std::move(unit);
				}
			}
			const bool watched = refused.has_value() && static_cast<bool>(refused->on_refused);
			if (watched)
			{
				sim.undo_ledger_postings(refused->ledger);
				refused->on_refused();
			}
			check(watched && layout().size() == static_cast<std::size_t>(nine_passes),
			      "creature drops (HB-0845): a refused drop unit's pile leaves the ground; the nine that landed stay");
		}
		sim.m_ground.per_tile_max = tile_cap;
		define(tmpl);
		clear_drops();

		// a seeded 9-pass kill (4.5a): primary and gold every pass on tiles 0..17 at death, the nine secondaries
		// together on 18..26 once the one delay has run out
		constexpr std::uint64_t layout_seed = 875;
		constexpr std::size_t at_death_per_pass = 2; // primary, gold
		constexpr std::size_t at_death = at_death_per_pass * nine_passes;
		constexpr std::size_t full_layout = at_death + nine_passes;
		constexpr double ms_per_second = 1000.0;
		constexpr double just_before = 0.001;
		const double delay_min = sim.m_combat.drops.secondary_delay_min_ms / ms_per_second;
		const double delay_max = sim.m_combat.drops.secondary_delay_max_ms / ms_per_second;
		sim.m_combat.drops.item_chance_multiplier = as_authored;
		struct seeded_result
		{
			bool at_death_ok = false;
			bool waited = false;
			bool landed_ok = false;
			double delay = 0.0;
			std::vector<int> amounts;
		};
		const auto seeded_kill = [&]()
		{
			seeded_result result;
			sim.m_drop_roll.seed(layout_seed);
			static_cast<void>(sim.roll_creature_drops(victim, &player, kill_at));
			const std::vector<std::pair<int, const ground_item*>> now_placed = layout();
			result.at_death_ok = now_placed.size() == at_death && sim.m_pending_secondary_drops.size() == 1 &&
			                     sim.corpse_awaits_drops(victim_guid);
			for (std::size_t at = 0; result.at_death_ok && at < now_placed.size(); ++at)
			{
				const bool is_gold_slot = at % at_death_per_pass == at_death_per_pass - 1;
				const ground_item& item = *now_placed[at].second;
				result.at_death_ok = now_placed[at].first == static_cast<int>(at) &&
				                     item.item_id == (is_gold_slot ? gold->id : plain->id);
				result.amounts.push_back(item.quantity);
			}
			if (!result.at_death_ok)
			{
				clear_drops();
				return result;
			}
			const double land_at = sim.m_pending_secondary_drops.front().land_at;
			result.delay = land_at - kill_at;
			sim.land_secondary_drops(land_at - just_before);
			result.waited = layout().size() == at_death && sim.corpse_awaits_drops(victim_guid);
			sim.land_secondary_drops(land_at);
			const std::vector<std::pair<int, const ground_item*>> placed = layout();
			result.landed_ok = placed.size() == full_layout && !sim.corpse_awaits_drops(victim_guid);
			for (std::size_t at = at_death; result.landed_ok && at < placed.size(); ++at)
			{
				result.landed_ok = placed[at].first == static_cast<int>(at) && placed[at].second->item_id == plain->id;
			}
			clear_drops();
			return result;
		};
		const seeded_result first = seeded_kill();
		const seeded_result second = seeded_kill();
		check(first.at_death_ok && second.at_death_ok && first.amounts == second.amounts,
		      "creature drops: a seeded 9-pass kill lays primary and gold on spiral tiles 0..17 at death, repeatably");
		check(first.waited && first.landed_ok && first.delay >= delay_min && first.delay <= delay_max &&
		          first.delay == second.delay,
		      std::format("creature drops: the nine secondaries wait one delay ({:.3f} s, inside {:.3f}..{:.3f}) and "
		                  "land together on tiles 18..26",
		                  first.delay, delay_min, delay_max));

		// the delay range is honoured over many kills, and a fixed range lands exactly on it
		constexpr int delay_trials = 200;
		bool delays_in_range = true;
		for (int trial = 0; trial < delay_trials; ++trial)
		{
			static_cast<void>(sim.roll_creature_drops(victim, &player, kill_at));
			for (const pending_secondary_drop& pending : sim.m_pending_secondary_drops)
			{
				delays_in_range = delays_in_range && pending.land_at - kill_at >= delay_min &&
				                  pending.land_at - kill_at <= delay_max;
			}
			clear_drops();
		}
		constexpr int fixed_delay_ms = 1500;
		sim.m_combat.drops.secondary_delay_min_ms = fixed_delay_ms;
		sim.m_combat.drops.secondary_delay_max_ms = fixed_delay_ms;
		static_cast<void>(sim.roll_creature_drops(victim, &player, kill_at));
		const bool fixed_ok = sim.m_pending_secondary_drops.size() == 1 &&
		                      sim.m_pending_secondary_drops.front().land_at == kill_at + fixed_delay_ms / ms_per_second;
		clear_drops();
		check(delays_in_range && fixed_ok,
		      std::format("creature drops: over {} kills every secondary delay falls in the configured range, and a "
		                  "fixed range lands exactly on it",
		                  delay_trials));

		// through the funnel: a status tick from the player (an id, no session: it pays no experience) still drops
		const game::map_data* field_map = maps.map_of(map_id);
		const bool zone_allows = maps.damage_allowed(map_id) && field_map != nullptr &&
		                         !game::is_no_damage_tile(*field_map, centre.x, centre.y);
		check(zone_allows, "creature drops: the test ground allows damage");
		if (!zone_allows)
		{
			return check.ok();
		}
		constexpr std::uint32_t ticked_guid = victim_guid + 1;
		constexpr int last_hp = 1;
		constexpr int lethal_tick = 10;
		constexpr double tick_at = 1000.0;
		npc ticked_row = self_test_creature(ticked_guid, map_id, centre.x, centre.y);
		ticked_row.creature_id = test_creature_id;
		ticked_row.entity.set_faction(game::faction::enemy);
		ticked_row.max_hp = last_hp;
		ticked_row.current_hp = last_hp;
		constexpr double added_at = 0.0;
		sim.add_npc(std::move(ticked_row), added_at);
		npc& ticked = *sim.find_npc(ticked_guid);
		// a delay past the corpse linger, so the hold is what keeps the corpse
		constexpr int held_delay_ms = 3000;
		constexpr double past_linger = 0.1;
		sim.m_combat.drops.secondary_delay_min_ms = held_delay_ms;
		sim.m_combat.drops.secondary_delay_max_ms = held_delay_ms;
		const health_outcome tick = sim.apply_health_delta(ticked, -lethal_tick, health_source{nullptr, player_id},
		                                                   nullptr, tick_at, damage_delivery::status_tick);
		const std::size_t from_tick = layout().size();
		check(tick.killed && from_tick == at_death,
		      std::format("creature drops: a player's status-tick kill (no experience session) drops ({} placed)",
		                  from_tick));
		const double landing = tick_at + held_delay_ms / ms_per_second;
		sim.land_secondary_drops(tick_at + sim.m_combat.corpse_linger_seconds + past_linger);
		sim.reap_dead_creatures(tick_at + sim.m_combat.corpse_linger_seconds + past_linger);
		const bool held = sim.find_npc(ticked_guid) != nullptr && layout().size() == at_death;
		sim.land_secondary_drops(landing);
		const std::size_t after_landing = layout().size();
		sim.reap_dead_creatures(landing);
		const bool reaped_after = sim.find_npc(ticked_guid) == nullptr;
		clear_drops();
		check(held && after_landing == full_layout && reaped_after,
		      std::format("creature drops: the corpse outlives its linger until the secondary lands ({} placed), then "
		                  "is reaped",
		                  after_landing));

		// a creature's tick (its id, never a player's) kills without a drop
		constexpr std::uint32_t creature_ticked_guid = victim_guid + 2;
		npc creature_ticked_row = self_test_creature(creature_ticked_guid, map_id, centre.x, centre.y);
		creature_ticked_row.creature_id = test_creature_id;
		creature_ticked_row.entity.set_faction(game::faction::enemy);
		creature_ticked_row.max_hp = last_hp;
		creature_ticked_row.current_hp = last_hp;
		sim.add_npc(std::move(creature_ticked_row), added_at);
		npc& creature_ticked = *sim.find_npc(creature_ticked_guid);
		const health_outcome creature_tick =
			sim.apply_health_delta(creature_ticked, -lethal_tick, health_source{nullptr, ticked_guid}, nullptr, tick_at,
			                       damage_delivery::status_tick);
		const std::size_t from_creature_tick = layout().size();
		clear_drops();
		check(creature_tick.killed && from_creature_tick == 0,
		      std::format("creature drops: a kill by a creature's status tick drops nothing ({} placed)",
		                  from_creature_tick));

		// a stackable stack above max_stack lands as full stacks and the remainder, one per spiral tile
		const item_definition* stackable = nullptr;
		for (const auto& [id, def] : rig.items.definitions())
		{
			const bool bounded = def.max_stack > 1 && stack_cap(def) == def.max_stack;
			if (bounded && def.affix_store_id == 0 && id != gold->id && (stackable == nullptr || id < stackable->id))
			{
				stackable = &def;
			}
		}
		check(stackable != nullptr, "creature drops: hb_world holds a stackable item with a max_stack");
		if (stackable == nullptr)
		{
			return check.ok();
		}
		constexpr int full_stacks = 2;
		constexpr int remainder = 1;
		const int cap = stackable->max_stack;
		const int oversized = cap * full_stacks + remainder;
		rig.creatures.self_test_define_drop_list(
			primary_list, {{.item_id = stackable->id, .chance = certain, .qty_min = oversized, .qty_max = oversized}});
		creature_template stack_tmpl = one_pass;
		stack_tmpl.secondary_drop_list_id = 0;
		stack_tmpl.gold_drop_chance = 0;
		define(stack_tmpl);
		static_cast<void>(sim.roll_creature_drops(victim, &player, kill_at));
		const std::vector<std::pair<int, const ground_item*>> stacks = layout();
		const bool split = stacks.size() == static_cast<std::size_t>(full_stacks + remainder) &&
		                   stacks[0].second->quantity == cap && stacks[1].second->quantity == cap &&
		                   stacks[2].second->quantity == remainder && stacks[0].first == 0 && stacks[1].first == 1 &&
		                   stacks[2].first == 2;
		clear_drops();
		check(split, std::format("creature drops: a stack of {} of '{}' (max_stack {}) lands as {}, {} and {} on tiles "
		                         "0..2 ({} stack(s))",
		                         oversized, stackable->item_name, cap, cap, cap, remainder, stacks.size()));
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
