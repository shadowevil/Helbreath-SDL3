#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/entity_action.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <ranges>
#include <utility>
#include <vector>

// HB-0637: pending melee swings - harm at the impact, cancelled by a flinch, a death, a step or a warp. Debug builds
// only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	std::vector<hb::shared::net::swing_resolution> world_runtime::self_test_swing_resolutions(client_session& session,
	                                                                                         std::size_t from)
	{
		namespace net = hb::shared::net;
		session.conn.close_batch();
		std::vector<net::swing_resolution> found;
		for (const net::message& sent : self_test_queued_messages(session, from))
		{
			if (const std::optional<net::swing_resolutions> bundle = net::swing_resolutions::deserialize(sent))
			{
				found.insert(found.end(), bundle->entries.begin(), bundle->entries.end());
			}
		}
		return found;
	}

	std::optional<hb::shared::net::attack_event> world_runtime::self_test_landed_gate_swing(
		world_runtime& sim, client_session& observer, std::uint32_t attacker_id, double now, std::size_t from)
	{
		namespace net = hb::shared::net;
		sim.flush_pending_swing(attacker_id, now);
		const std::vector<net::swing_resolution> resolved = self_test_swing_resolutions(observer, from);
		std::optional<net::attack_event> swing;
		for (const net::message& sent : self_test_queued_messages(observer, from))
		{
			if (const std::optional<net::attack_event> event = net::attack_event::deserialize(sent))
			{
				swing = event;
			}
		}
		const auto landed = std::ranges::find(resolved | std::views::reverse, attacker_id,
		                                      &net::swing_resolution::attacker_id);
		if (swing.has_value() && swing->hit == net::attack_hit_pending && landed != (resolved | std::views::reverse).end())
		{
			const net::swing_resolution& outcome = *landed;
			swing->hit = outcome.outcome == net::swing_outcome::landed   ? net::attack_hit_landed
			             : outcome.outcome == net::swing_outcome::evaded ? net::attack_hit_evaded
			                                                             : net::attack_hit_missed;
			swing->damage = outcome.damage;
			swing->killed = outcome.killed;
		}
		return swing;
	}

	bool world_runtime::self_test_swing_resolution_wire()
	{
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr std::uint16_t agreed_id = 0x021E;
		constexpr std::size_t header_bytes = net::message_id_size + sizeof(std::uint8_t);
		constexpr std::int32_t sample_damage = 1234;

		net::swing_resolutions bundle;
		bundle.entries.push_back(net::swing_resolution{.attacker_id = 7,
		                                               .target_id = 0x80000001,
		                                               .outcome = net::swing_outcome::landed,
		                                               .attack_type = attack_type_critical,
		                                               .damage = sample_damage,
		                                               .killed = 1});
		bundle.entries.push_back(net::swing_resolution{
			.attacker_id = 8, .target_id = 9, .outcome = net::swing_outcome::cancelled, .attack_type = attack_type_dash});
		const net::message packed = bundle.serialize();
		const std::optional<net::swing_resolutions> back = net::swing_resolutions::deserialize(packed);
		check(static_cast<std::uint16_t>(net::message_id::swing_resolutions) == agreed_id &&
		          net::swing_resolution_entry_size == 15 &&
		          packed.payload.size() == header_bytes + 2 * net::swing_resolution_entry_size && back.has_value() &&
		          back->entries == bundle.entries,
		      "swing wire: id 0x021E, a u8 count, 15-byte entries, round trip");
		// The layout, byte by byte for the first entry: u32 attacker, u32 target, u8 outcome, u8 type, i32, u8 killed.
		const std::array<std::uint8_t, net::swing_resolution_entry_size> bytes = bundle.entries.front().encode();
		check(bytes[0] == 7 && bytes[4] == 0x01 && bytes[7] == 0x80 && bytes[8] == 0 && bytes[9] == attack_type_critical &&
		          bytes[10] == (sample_damage & 0xFF) && bytes[11] == (sample_damage >> 8) && bytes[14] == 1,
		      "swing wire: attacker, target, outcome, attack_type, damage, killed - little-endian, in that order");
		check(static_cast<int>(net::swing_outcome::landed) == 0 && static_cast<int>(net::swing_outcome::evaded) == 1 &&
		          static_cast<int>(net::swing_outcome::missed) == 2 && static_cast<int>(net::swing_outcome::cancelled) == 3 &&
		          static_cast<int>(net::swing_outcome::dodged) == 4 && static_cast<int>(net::swing_outcome::blocked) == 5 &&
		          net::swing_outcome_last == static_cast<std::uint8_t>(net::swing_outcome::blocked) && net::attack_hit_pending == 3 &&
		          net::attack_hit_dodged == 4 && net::attack_hit_blocked == 5,
		      "swing wire: outcomes landed 0, evaded 1, missed 2, cancelled 3, dodged 4, blocked 5 (the last); attack_event "
		      "hit pending is 3; ranged_impact dodged 4, blocked 5");

		// Refusals: count 0, an unknown outcome, a short entry, a trailing byte, a count over the cap.
		const auto with = [&packed](std::size_t index, std::uint8_t value)
		{
			net::message changed = packed;
			changed.payload[index] = value;
			return net::swing_resolutions::deserialize(changed).has_value();
		};
		constexpr std::size_t count_at = net::message_id_size;
		constexpr std::size_t first_outcome_at = header_bytes + 2 * sizeof(std::uint32_t);
		// the first value past the last outcome (HB-0770 made 4 dodged and 5 blocked)
		constexpr auto unknown_outcome = static_cast<std::uint8_t>(static_cast<int>(net::swing_outcome_last) + 1);
		net::message short_one = packed;
		short_one.payload.pop_back();
		net::message trailing = packed;
		trailing.payload.push_back(0);
		check(!with(count_at, 0) && !with(first_outcome_at, unknown_outcome) &&
		          !with(count_at, static_cast<std::uint8_t>(net::max_swing_resolution_entries + 1)) &&
		          !net::swing_resolutions::deserialize(short_one).has_value() &&
		          !net::swing_resolutions::deserialize(trailing).has_value(),
		      "swing wire: count 0, an unknown outcome, a count over the cap, a short or a trailing byte is refused");
		return check.ok();
	}

	bool world_runtime::self_test_pending_swings(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr std::uint32_t player_id = 0x7F000163;
		constexpr std::int64_t player_character = 9163;
		constexpr std::uint32_t target_ucid = creature_ucid_base + 163;
		constexpr std::uint32_t brute_ucid = creature_ucid_base + 164;
		constexpr int sword_item_id = self_test_ids::swings_sword_item_id;
		constexpr std::uint64_t sword_row_id = 0x6301;
		constexpr int sword_damage = 5;
		constexpr int sword_durability = 1000;
		constexpr int trained_mastery_id = 6; // hb_world masteries 'staff_and_wand' (0050): any seeded id trains
		constexpr int sturdy_hp = 100000;
		constexpr int brute_damage = 3;
		constexpr std::uint8_t stance_combat = 1; // attack_request.stance; stance_peace is the class's
		constexpr double between_swings = 5.0; // past the floor and every impact
		constexpr double just_before = 0.001;
		constexpr int far_tiles = 3;          // out of a basic swing's reach
		constexpr int interrupting_blow = -1;
		constexpr double slowed = 2.0;        // a slowing status's speed scale
		constexpr std::uint64_t progress_per_level = 1'000'000;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "pending swings: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		const game::map_data* field_map = maps.map_of(map_id);
		const bool zone_allows = maps.damage_allowed(map_id) && field_map != nullptr &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x, centre.y) &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x + 1, centre.y) &&
		                         !hb::shared::game::is_no_damage_tile(*field_map, centre.x - 1, centre.y);
		check(zone_allows, "pending swings: the test ground allows damage");
		if (!zone_allows)
		{
			return check.ok();
		}

		item_definition sword;
		sword.id = sword_item_id;
		sword.item_name = "self_test_swing_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon);
		sword.item_sub_type = static_cast<int>(game::item_sub_type::long_sword);
		sword.equip_position = static_cast<int>(game::equip_position::right_hand);
		sword.is_equippable = true;
		sword.damage_min = sword_damage;
		sword.damage_max = sword_damage;
		sword.max_durability = sword_durability;
		sword.mastery_id = trained_mastery_id;
		rig.items.self_test_define(sword);

		world_runtime& sim = *rig.sim;
		sim.m_clients.reserve(1);
		client_session& player = sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		player.max_hp = sturdy_hp;
		player.current_hp = sturdy_hp;
		net::inventory_item sword_row;
		sword_row.id = sword_row_id;
		sword_row.item_id = static_cast<std::uint32_t>(sword.id);
		sword_row.quantity = 1;
		sword_row.location = location_equipped;
		sword_row.max_durability = static_cast<std::uint16_t>(sword.max_durability);
		sword_row.current_durability = sword_row.max_durability;
		player.inventory.push_back(sword_row);

		npc target_row = self_test_creature(target_ucid, map_id, centre.x + 1, centre.y);
		target_row.entity.set_faction(game::faction::enemy);
		target_row.max_hp = sturdy_hp;
		target_row.current_hp = sturdy_hp;
		sim.add_npc(std::move(target_row), 0.0);
		npc brute_row = self_test_creature(brute_ucid, map_id, centre.x - 1, centre.y);
		brute_row.entity.set_faction(game::faction::enemy);
		brute_row.max_hp = sturdy_hp;
		brute_row.current_hp = sturdy_hp;
		brute_row.damage_min = brute_damage;
		brute_row.damage_max = brute_damage;
		sim.add_npc(std::move(brute_row), 0.0);
		const auto target = [&sim]() -> npc& { return *sim.find_npc(target_ucid); };
		const auto brute = [&sim]() -> npc& { return *sim.find_npc(brute_ucid); };

		const auto durability = [&player, sword_row_id]()
		{
			const auto row = std::ranges::find(player.inventory, sword_row_id, &net::inventory_item::id);
			return row == player.inventory.end() ? -1 : static_cast<int>(row->current_durability);
		};
		const auto mastery_points = [&player, progress_per_level, trained_mastery_id]()
		{
			const auto entry =
				std::ranges::find(player.masteries, trained_mastery_id, &net::character_mastery_entry::mastery_id);
			return entry == player.masteries.end()
			           ? std::uint64_t{0}
			           : static_cast<std::uint64_t>(entry->mastery) * progress_per_level + entry->progress;
		};
		// The byte where the next message lands, with any open bundle closed first so its entries are not miscounted.
		const auto mark_now = [&player]()
		{
			player.conn.close_batch();
			return player.conn.queued_bytes().size();
		};
		const auto swing = [&sim, &player, stance_combat](double at, std::uint8_t attack_type = attack_type_basic,
		                                                  std::optional<std::uint8_t> stance = std::nullopt)
		{
			net::attack_request request;
			request.target_id = target_ucid;
			request.attack_type = attack_type;
			request.stance = stance.value_or(stance_combat);
			request.attack_modes = net::attack_mode_safe;
			sim.handle_attack(player, request, at);
		};
		const auto only = [](const std::vector<net::swing_resolution>& seen, net::swing_outcome outcome)
		{
			return seen.size() == 1 && seen.front().outcome == outcome;
		};

		const double swing_seconds =
			static_cast<double>(sim.m_combat.attack_swing_ms) / hb::shared::units::milliseconds_per_second;
		const double swing_floor = swing_seconds - attack_swing_grace_seconds;
		const double impact = sim.player_impact_delay_seconds(1.0, swing_floor, no_swing_slow_pct);

		// 1. IMPACT TIMING: 0.45 of the swing, inside the floor; a slow stretches it, the floor still caps it.
		check(impact == game::attack_impact_fraction * swing_seconds && impact < swing_floor,
		      std::format("pending swings: the impact is {:.3f}s, attack_impact_fraction of the swing", impact));
		check(sim.player_impact_delay_seconds(slowed, swing_floor * slowed, no_swing_slow_pct) == impact * slowed &&
		          sim.player_impact_delay_seconds(slowed, impact, no_swing_slow_pct) == impact,
		      "pending swings: a slow stretches the impact; the swing floor caps it");

		// 2. A BASIC SWING: the motion now with hit pending and no number; the harm at the impact, not before.
		double at = 1000.0;
		int hp_before = target().current_hp;
		int durability_before = durability();
		std::uint64_t mastery_before = mastery_points();
		std::size_t mark = mark_now();
		swing(at);
		std::optional<net::attack_event> shown;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			if (const std::optional<net::attack_event> event = net::attack_event::deserialize(sent))
			{
				shown = event;
			}
		}
		check(shown.has_value() && shown->hit == net::attack_hit_pending && shown->damage == 0 && shown->killed == 0 &&
		          target().current_hp == hp_before && durability() == durability_before &&
		          mastery_points() == mastery_before && sim.m_pending_swings.contains(player_id),
		      "pending swings: the request plays the swing (hit pending, no number) and harms, wears and trains nothing");
		sim.resolve_pending_swings(at + impact - just_before);
		const bool early = target().current_hp != hp_before;
		mark = mark_now();
		sim.resolve_pending_swings(at + impact);
		std::vector<net::swing_resolution> seen = self_test_swing_resolutions(player, mark);
		check(!early && only(seen, net::swing_outcome::landed) && seen.front().damage > 0 &&
		          seen.front().damage == hp_before - target().current_hp && seen.front().attacker_id == player_id &&
		          seen.front().target_id == target_ucid && seen.front().attack_type == attack_type_basic &&
		          mastery_points() > mastery_before && durability() <= durability_before &&
		          !sim.m_pending_swings.contains(player_id),
		      std::format("pending swings: the blow lands at the impact, never before; the resolution carries its {} "
		                  "damage, mastery trains",
		                  seen.empty() ? 0 : seen.front().damage));

		// 3. BACK TO BACK AT THE FLOOR, no poll between: the second request lands the first; each swing lands.
		at += between_swings;
		hp_before = target().current_hp;
		mark = mark_now();
		swing(at);
		swing(at + swing_floor);
		const bool second_accepted = player.last_attack_seconds == at + swing_floor;
		sim.resolve_pending_swings(at + swing_floor + impact);
		seen = self_test_swing_resolutions(player, mark);
		check(second_accepted && seen.size() == 2 && seen[0].outcome == net::swing_outcome::landed &&
		          seen[1].outcome == net::swing_outcome::landed &&
		          hp_before - target().current_hp == seen[0].damage + seen[1].damage,
		      "pending swings: back-to-back swings at the floor each land");

		// 4. CANCELLED BY A FLINCH: a blow on the attacker before the impact - no damage, wear or mastery.
		at += between_swings;
		hp_before = target().current_hp;
		durability_before = durability();
		mastery_before = mastery_points();
		mark = mark_now();
		swing(at);
		static_cast<void>(sim.apply_health_delta(player, interrupting_blow, sim.struck_by(brute()), nullptr, at,
		                                         damage_delivery::melee));
		sim.resolve_pending_swings(at + swing_seconds);
		seen = self_test_swing_resolutions(player, mark);
		check(only(seen, net::swing_outcome::cancelled) && seen.front().damage == 0 && target().current_hp == hp_before &&
		          durability() == durability_before && mastery_points() == mastery_before &&
		          !sim.m_pending_swings.contains(player_id),
		      "pending swings: a flinching blow cancels the swing - no damage, no wear, no mastery");

		// 5. DAMAGE OVER TIME NEVER FLINCHES (user, 2026-10-18): a status tick or a field tick leaves the swing standing.
		for (const damage_delivery dot : {damage_delivery::status_tick, damage_delivery::field})
		{
			at += between_swings;
			hp_before = target().current_hp;
			player.flinch_until = 0.0;
			mark = mark_now();
			swing(at);
			static_cast<void>(sim.apply_health_delta(player, interrupting_blow, health_source{}, nullptr, at, dot));
			const bool standing = sim.m_pending_swings.contains(player_id) && player.flinch_until == 0.0;
			sim.resolve_pending_swings(at + impact);
			seen = self_test_swing_resolutions(player, mark);
			check(standing && only(seen, net::swing_outcome::landed) && target().current_hp < hp_before,
			      std::format("pending swings: a {} tick does not flinch, so the swing lands",
			                  dot == damage_delivery::status_tick ? "status" : "field"));
		}
		check(!delivery_flinches(damage_delivery::status_tick) && !delivery_flinches(damage_delivery::field) &&
		          delivery_flinches(damage_delivery::melee) && delivery_flinches(damage_delivery::arrow) &&
		          delivery_flinches(damage_delivery::spell),
		      "pending swings: only status and field ticks are damage over time");
		// A creature hit by a tick does not flinch either.
		brute().flinch_until = 0.0;
		static_cast<void>(sim.apply_health_delta(brute(), interrupting_blow, health_source{}, nullptr, at,
		                                         damage_delivery::status_tick));
		check(brute().flinch_until == 0.0, "pending swings: a creature hit by a status tick does not flinch");

		// 6. THE RE-CHECKS AT IMPACT: each failure is a miss that wears and trains nothing.
		const auto missed_cleanly = [&](const char* label, const auto& between, const auto& after)
		{
			at += between_swings;
			const int hp_was = target().current_hp;
			const int durability_was = durability();
			const std::uint64_t mastery_was = mastery_points();
			mark = mark_now();
			swing(at);
			between();
			sim.resolve_pending_swings(at + impact);
			const std::vector<net::swing_resolution> got = self_test_swing_resolutions(player, mark);
			const bool clean = only(got, net::swing_outcome::missed) && got.front().damage == 0 &&
			                   target().current_hp == hp_was && durability() == durability_was &&
			                   mastery_points() == mastery_was;
			after();
			check(clean, std::format("pending swings: {} at the impact is a miss - no damage, wear or mastery", label));
		};
		missed_cleanly(
			"a target out of reach", [&]() { sim.self_test_place(target(), centre.x + far_tiles, centre.y); },
			[&]() { sim.self_test_place(target(), centre.x + 1, centre.y); });
		missed_cleanly(
			"a target already dead", [&]() { target().dead = true; }, [&]() { target().dead = false; });
		bool pad_set = false;
		missed_cleanly(
			"a target on a no-damage pad",
			[&]() { pad_set = maps.self_test_set_nodamage(map_id, centre.x + 1, centre.y, true); },
			[&]() { static_cast<void>(maps.self_test_set_nodamage(map_id, centre.x + 1, centre.y, false)); });
		check(pad_set, "pending swings: the no-damage pad was laid for its check");
		missed_cleanly(
			"a weapon swapped mid-swing",
			[&]()
			{
				std::ranges::find(player.inventory, sword_row_id, &net::inventory_item::id)->location = location_inventory;
			},
			[&]()
			{
				std::ranges::find(player.inventory, sword_row_id, &net::inventory_item::id)->location = location_equipped;
			});
		// A peace swing plays and lands nothing.
		at += between_swings;
		hp_before = target().current_hp;
		mastery_before = mastery_points();
		mark = mark_now();
		swing(at, attack_type_basic, stance_peace);
		sim.resolve_pending_swings(at + impact);
		seen = self_test_swing_resolutions(player, mark);
		check(only(seen, net::swing_outcome::missed) && target().current_hp == hp_before &&
		          mastery_points() == mastery_before,
		      "pending swings: a peace swing resolves as a miss and trains nothing");

		// 7. A CANCELLED CRITICAL loses its charge (user, 2026-10-18): spent at the request, never refunded.
		const bool unlimited_was = sim.m_combat.critical_strikes_unlimited;
		sim.m_combat.critical_strikes_unlimited = false;
		player.critical_strikes = 1;
		// HB-0774: below full mastery a critical request goes out as a basic swing and keeps the held charge.
		constexpr int partial_mastery = net::mastery_max - 1;
		check(sim.set_mastery(player, trained_mastery_id, partial_mastery, 0), "pending swings: the sword's mastery is set");
		at += between_swings;
		mark = mark_now();
		swing(at, attack_type_critical);
		const bool charge_kept = player.critical_strikes == 1;
		sim.resolve_pending_swings(at + swing_seconds);
		seen = self_test_swing_resolutions(player, mark);
		check(charge_kept && !seen.empty() && seen.front().attack_type == attack_type_basic,
		      "pending swings: a critical below full mastery lands as a basic swing and keeps the held charge");
		check(sim.set_mastery(player, trained_mastery_id, net::mastery_max, 0),
		      "pending swings: the sword's mastery is raised to full");
		at += between_swings;
		hp_before = target().current_hp;
		mark = mark_now();
		swing(at, attack_type_critical);
		const bool spent = player.critical_strikes == 0;
		static_cast<void>(sim.apply_health_delta(player, interrupting_blow, sim.struck_by(brute()), nullptr, at,
		                                         damage_delivery::melee));
		sim.resolve_pending_swings(at + swing_seconds);
		seen = self_test_swing_resolutions(player, mark);
		check(spent && player.critical_strikes == 0 && only(seen, net::swing_outcome::cancelled) &&
		          seen.front().attack_type == attack_type_critical && target().current_hp == hp_before,
		      "pending swings: a critical's charge is spent at the request and a cancelled one keeps it spent");
		sim.m_combat.critical_strikes_unlimited = unlimited_was;

		// 8. A CREATURE'S SWING: the motion now, the blow at the impact of the attack the client animates.
		at += between_swings;
		player.current_hp = sturdy_hp;
		mark = mark_now();
		sim.creature_strike(brute(), creature_victim{.player = &player}, at, hand_melee_reach_tiles);
		const double brute_impact = sim.creature_impact_delay_seconds(brute(), at);
		const double animated =
			brute().entity.action_duration(static_cast<std::uint8_t>(game::creature_action::attack));
		std::optional<net::attack_event> brute_shown;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			if (const std::optional<net::attack_event> event = net::attack_event::deserialize(sent))
			{
				brute_shown = event;
			}
		}
		const bool untouched = player.current_hp == sturdy_hp;
		sim.resolve_pending_swings(at + brute_impact);
		seen = self_test_swing_resolutions(player, mark);
		check(brute_shown.has_value() && brute_shown->hit == net::attack_hit_pending && untouched &&
		          brute_impact <= game::attack_impact_fraction * animated && only(seen, net::swing_outcome::landed) &&
		          seen.front().attacker_id == brute_ucid && seen.front().damage == sturdy_hp - player.current_hp &&
		          seen.front().damage > 0,
		      std::format("pending swings: a creature's swing plays now and lands at its impact ({:.3f}s of a {:.3f}s attack)",
		                  brute_impact, animated));

		// A creature flinched before its impact lands nothing.
		at += between_swings;
		player.current_hp = sturdy_hp;
		mark = mark_now();
		sim.creature_strike(brute(), creature_victim{.player = &player}, at, hand_melee_reach_tiles);
		static_cast<void>(sim.apply_health_delta(brute(), interrupting_blow, sim.struck_by(player), nullptr, at,
		                                         damage_delivery::melee));
		sim.resolve_pending_swings(at + swing_seconds);
		seen = self_test_swing_resolutions(player, mark);
		check(only(seen, net::swing_outcome::cancelled) && seen.front().attacker_id == brute_ucid &&
		          player.current_hp == sturdy_hp,
		      "pending swings: a creature flinched before its impact is cancelled and lands nothing");

		// 9. A KILLING BLOW is resolved before the victim's hp and death reach the client.
		at += between_swings;
		player.current_hp = 1;
		mark = mark_now();
		sim.creature_strike(brute(), creature_victim{.player = &player}, at, hand_melee_reach_tiles);
		sim.resolve_pending_swings(at + swing_seconds);
		player.conn.close_batch();
		std::optional<std::size_t> resolution_at;
		std::optional<std::size_t> hp_at;
		const std::vector<net::message> sent_on_kill = self_test_queued_messages(player, mark);
		bool killed_flag = false;
		for (std::size_t index = 0; index < sent_on_kill.size(); ++index)
		{
			const std::optional<net::message_id> id = net::peek_message_id(sent_on_kill[index]);
			if (const std::optional<net::swing_resolutions> bundle = net::swing_resolutions::deserialize(sent_on_kill[index]);
			    bundle.has_value() && !resolution_at.has_value())
			{
				resolution_at = index;
				killed_flag = bundle->entries.back().killed == 1;
			}
			if (!hp_at.has_value() && id == net::message_id::entity_hp)
			{
				hp_at = index;
			}
		}
		check(player.dead && killed_flag && resolution_at.has_value() && hp_at.has_value() && *resolution_at < *hp_at,
		      "pending swings: a killing resolution (killed 1) is sent before the victim's entity_hp");

		// 10. CANCELLED BY DEATH: the attacker dies with its swing short of the impact.
		player.dead = false;
		player.current_hp = sturdy_hp;
		at += between_swings;
		hp_before = target().current_hp;
		mark = mark_now();
		swing(at);
		sim.kill_player(player, at);
		sim.resolve_pending_swings(at + swing_seconds);
		seen = self_test_swing_resolutions(player, mark);
		check(only(seen, net::swing_outcome::cancelled) && target().current_hp == hp_before,
		      "pending swings: an attacker killed before the impact lands nothing");
		return check.ok();
	}

} // namespace hb::server

#endif
