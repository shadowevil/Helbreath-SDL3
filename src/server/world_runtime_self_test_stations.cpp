#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/dialogue.h"
#include "shared/game/gameobject.h"
#include "shared/game/item.h"
#include "shared/game/profession.h"
#include "shared/game/skill_curve.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// HB-0660 and HB-0661: placed objects and cooking at stations, on the self-test's real catalogs with a synthetic station
// type, placeable kit, recipe and items installed for the test. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	namespace
	{
		constexpr int field_half = 4;
		constexpr std::int64_t station_type_id = self_test_ids::stations_kit;  // outside every seeded gameobjects id
		constexpr int kit_item_id = self_test_ids::stations_kit;                // outside every seeded item id
		constexpr int kit_effect_id = self_test_ids::stations_kit;              // outside every seeded item_effects id
		constexpr std::uint64_t kit_row_id = self_test_ids::stations_kit;
		constexpr std::uint64_t plain_ucid = self_test_ids::stations_plain_item;       // an item that places nothing
		constexpr int plain_item_id = self_test_ids::stations_plain_item;
		// HB-0670 fixture ids, grepped unused across src/server and src/shared on 2026-10-19: 990680 (item, row id), 60680.
		constexpr int gated_kit_item_id = self_test_ids::stations_gated_kit;          // a kit whose use needs a profession (HB-0670)
		constexpr std::uint64_t gated_kit_row_id = self_test_ids::stations_gated_kit;
		constexpr std::uint16_t gated_profession_id = 60'680;  // a u16 on the wire; outside every seeded professions id
		constexpr int lifetime_seconds = 300;
		constexpr double now = 1000.0;
		constexpr double first_tail_probe = 5.0;  // the first object's tail (cut at +1 s) ends at +6 s
		constexpr double first_tail_over = 6.5;
		constexpr double second_tail_over = 8.0;  // the second's (cut at +2 s) ends at +7 s
		constexpr std::uint16_t station_art_id = 1;         // any art id: nothing draws in a test
		constexpr std::uint32_t player_id = 0x7F000660;
		constexpr std::uint32_t other_id = 0x7F000661;
		constexpr std::int64_t player_character = 90'660;
		constexpr std::int64_t other_character = 90'661;
		constexpr std::int64_t minted_row_floor = 660'000;
		constexpr std::int64_t minted_row_id_floor = 661'000;
		constexpr std::uint32_t full_remaining_ms = lifetime_seconds * 1000;
		constexpr std::uint32_t tail_ms = 5000;

		// A station type on the given art: cooking, usable from one tile, blocking its anchor.
		[[nodiscard]] gameobject_definition synthetic_station()
		{
			gameobject_definition definition;
			definition.display_id = station_art_id;
			definition.category = hb::shared::game::gameobject_category::station;
			definition.footprint = {hb::shared::game::footprint_offset{.dx = 0, .dy = 0}};
			definition.use_rule = gameobject_use_rule{};
			definition.station = hb::shared::game::station_type::cooking;
			return definition;
		}
	} // namespace

	bool world_runtime::self_test_placed_objects(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "placed objects: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		static_cast<void>(sim.m_placed_object_ids.seed(minted_row_floor));
		sim.m_now_seconds = now;
		sim.m_clients.reserve(2); // held by reference below

		// The rig: a station type, a kit that places it for 300 s, and an item that places nothing.
		const gameobject_catalog served = maps.gameobjects();
		gameobject_catalog with_station = served;
		with_station.self_test_define(station_type_id, synthetic_station());
		static_cast<void>(maps.replace_gameobjects(with_station));
		rig.items.self_test_define_effect(effect_definition{.id = kit_effect_id,
		                                                    .effect_name = "self_test_places_station",
		                                                    .kind = static_cast<int>(game::item_effect::places_gameobject),
		                                                    .trigger = static_cast<int>(game::effect_trigger::on_item_use),
		                                                    .gameobject_id = static_cast<int>(station_type_id),
		                                                    .lifetime_seconds = lifetime_seconds});
		item_definition kit;
		kit.id = kit_item_id;
		kit.item_name = "self_test_kit";
		kit.effect_ids[0] = kit_effect_id;
		rig.items.self_test_define(kit);
		item_definition plain;
		plain.id = plain_item_id;
		plain.item_name = "self_test_plain";
		rig.items.self_test_define(plain);
		item_definition gated_kit = kit;
		gated_kit.id = gated_kit_item_id;
		gated_kit.item_name = "self_test_gated_kit";
		gated_kit.profession_id = gated_profession_id;
		rig.items.self_test_define(gated_kit);

		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		client_session& other = sim.self_test_enter_player(other_id, other_character, field->identity, centre.x,
		                                                   centre.y + 1);
		const auto hold = [](client_session& holder, std::uint64_t row_id, int item_id)
		{
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.location = location_inventory;
			holder.inventory.push_back(item);
		};
		hold(player, kit_row_id, kit_item_id);
		hold(player, plain_ucid, plain_item_id);
		hold(player, gated_kit_row_id, gated_kit_item_id);
		const auto notice_sent = [](client_session& who, std::size_t mark, net::notice_code code)
		{
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(code))
				{
					return true;
				}
			}
			return false;
		};
		const auto lifetimes_sent = [](client_session& who, std::size_t mark)
		{
			std::vector<net::placed_object_lifetime_entry> entries;
			for (const net::message& sent : self_test_queued_messages(who, mark))
			{
				if (const auto bundle = net::placed_object_lifetimes::deserialize(sent); bundle.has_value())
				{
					entries.insert(entries.end(), bundle->entries.begin(), bundle->entries.end());
				}
			}
			return entries;
		};
		const auto place = [&sim, &player](std::uint64_t row_id, int x, int y, double at)
		{
			sim.m_now_seconds = at; // the lifetimes bundle counts from the loop's clock
			sim.handle_place_gameobject(player, net::place_gameobject_request{row_id, static_cast<std::int16_t>(x),
			                                                                  static_cast<std::int16_t>(y)}, at);
		};
		const game::map_data* tiles = maps.map_of(map_id);

		// 1. THE REFUSALS, each with its notice and nothing placed.
		std::size_t mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x + 2, centre.y, now);
		check(notice_sent(player, mark, net::notice_code::placement_not_adjacent) && sim.m_placed_objects.empty(),
		      "placed objects: a tile two away is refused as placement_not_adjacent");
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x, centre.y, now);
		check(notice_sent(player, mark, net::notice_code::placement_not_adjacent) && sim.m_placed_objects.empty(),
		      "placed objects: the player's own tile is no neighbour: placement_not_adjacent");
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x, centre.y + 1, now);
		check(notice_sent(player, mark, net::notice_code::placement_blocked) && sim.m_placed_objects.empty(),
		      "placed objects: a tile another player stands on is refused as placement_blocked");
		other.dead = true;
		sim.sync_tile(other); // a corpse leaves the index, so only the corpse rule can refuse now
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x, centre.y + 1, now);
		check(notice_sent(player, mark, net::notice_code::placement_blocked) && sim.m_placed_objects.empty(),
		      "placed objects: a tile with a corpse on it is refused as placement_blocked");
		other.dead = false;
		sim.self_test_place(other, centre.x - 1, centre.y - 1);
		mark = player.conn.queued_bytes().size();
		place(plain_ucid, centre.x + 1, centre.y, now);
		place(kit_row_id + 100, centre.x + 1, centre.y, now); // a row id the player does not hold
		check(player.conn.queued_bytes().size() == mark && sim.m_placed_objects.empty(),
		      "placed objects: an item that places nothing and an unheld row are dropped without a word");
		player.dead = true;
		place(kit_row_id, centre.x + 1, centre.y, now);
		player.dead = false;
		check(sim.m_placed_objects.empty(), "placed objects: a dead player places nothing");

		// 2. A VALID PLACEMENT: the object appears (blocking its tile), its lifetime follows, the kit is kept.
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x + 1, centre.y, now);
		check(sim.m_placed_objects.size() == 1, "placed objects: a free neighbour tile takes the object");
		const std::uint32_t first_id = sim.m_placed_objects.empty() ? 0 : sim.m_placed_objects.begin()->first;
		const std::vector<net::placed_object_lifetime_entry> first_lifetimes = lifetimes_sent(player, mark);
		check(first_id != 0 && maps.object_on(map_id, first_id) != nullptr && tiles != nullptr &&
		          tiles->is_object_blocked(centre.x + 1, centre.y) && known_contains(player.known_object_ids, first_id) &&
		          first_lifetimes.size() == 1 && first_lifetimes[0].object_id == first_id &&
		          first_lifetimes[0].remaining_ms == full_remaining_ms &&
		          first_lifetimes[0].flags == net::placed_object_flag_yours &&
		          find_inventory_item(player, kit_row_id) != player.inventory.end(),
		      "placed objects: the object blocks its tile, streams with its lifetime flagged as the owner's, and the kit stays");
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x + 1, centre.y, now);
		check(notice_sent(player, mark, net::notice_code::placement_blocked) && sim.m_placed_objects.size() == 1,
		      "placed objects: a tile an object already holds is refused as placement_blocked");

		// A viewer who is not the owner sees the same lifetime without the flag.
		const std::size_t other_mark = other.conn.queued_bytes().size();
		other.known_object_ids.clear();
		sim.m_now_seconds = now;
		sim.stream_objects(other);
		const std::vector<net::placed_object_lifetime_entry> other_lifetimes = lifetimes_sent(other, other_mark);
		check(other_lifetimes.size() == 1 && other_lifetimes[0].flags == 0 && other_lifetimes[0].object_id == first_id,
		      "placed objects: another viewer's bundle carries the same object without the owner flag");

		// 2b. THROTTLE and STATION LOCK (HB-0660 review): a second placement inside 1 s, or one at a station, is dropped.
		constexpr double inside_throttle = 0.5;
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x - 1, centre.y, now + inside_throttle);
		check(sim.m_placed_objects.size() == 1 && player.conn.queued_bytes().size() == mark,
		      "placed objects: a placement inside the 1 s throttle is dropped without a word");
		player.station_locked = true;
		place(kit_row_id, centre.x - 1, centre.y, now + 1.0);
		player.station_locked = false;
		check(sim.m_placed_objects.size() == 1, "placed objects: nothing is placed while at a station");

		// 3. ONE PER OWNER: a second placement sends the first into the 5 s tail and tells every viewer.
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x - 1, centre.y, now + 1.0);
		check(sim.m_placed_objects.size() == 2, "placed objects: a second placement stands beside the first");
		std::uint32_t second_id = 0;
		for (const auto& [object_id, state] : sim.m_placed_objects)
		{
			second_id = object_id != first_id ? object_id : second_id;
		}
		const placed_object_state first_state = sim.m_placed_objects[first_id];
		const std::vector<net::placed_object_lifetime_entry> tail_cut = lifetimes_sent(player, mark);
		const bool tail_announced = std::ranges::any_of(
			tail_cut, [first_id](const net::placed_object_lifetime_entry& entry)
			{ return entry.object_id == first_id && entry.remaining_ms == tail_ms; });
		check(first_state.in_tail && first_state.row_id == 0 && tail_announced &&
		          sim.m_placed_objects[second_id].row_id != 0 && !sim.m_placed_objects[second_id].in_tail,
		      "placed objects: the earlier object keeps 5 s (announced), loses its row; the new one holds the row");

		// 4. DESPAWN: only the owner, only an object not already in its tail.
		mark = player.conn.queued_bytes().size();
		sim.handle_despawn_placed_object(other, net::despawn_placed_object_request{second_id}, now + 2.0);
		sim.handle_despawn_placed_object(player, net::despawn_placed_object_request{first_id}, now + 2.0);
		check(!sim.m_placed_objects[second_id].in_tail && lifetimes_sent(player, mark).empty(),
		      "placed objects: another player's Despawn and a Despawn of an object already in its tail are dropped");
		sim.handle_despawn_placed_object(player, net::despawn_placed_object_request{second_id}, now + 2.0);
		const placed_object_state second_state = sim.m_placed_objects[second_id];
		check(second_state.in_tail && second_state.row_id == 0 &&
		          second_state.expires_at_seconds == now + 2.0 + placed_object_tail_seconds,
		      "placed objects: the owner's Despawn moves the fire to the 5 s tail and lets its row go");

		// 5. EXPIRY on the 1 s tick: the tail objects go, the tiles clear, viewers see them vanish.
		sim.m_last_placed_tick_seconds = now;
		sim.tick_placed_objects(now + first_tail_probe);
		check(sim.m_placed_objects.size() == 2, "placed objects: nothing goes before its 5 s are up");
		sim.tick_placed_objects(now + first_tail_over);
		check(!sim.m_placed_objects.contains(first_id) && sim.m_placed_objects.contains(second_id) &&
		          maps.object_on(map_id, first_id) == nullptr && !tiles->is_object_blocked(centre.x + 1, centre.y),
		      "placed objects: the first object's tail ends on the tick; its tile opens");
		sim.tick_placed_objects(now + second_tail_over);
		check(sim.m_placed_objects.empty() && !tiles->is_object_blocked(centre.x - 1, centre.y) &&
		          !known_contains(player.known_object_ids, second_id),
		      "placed objects: the despawned object's tail ends; viewers have it vanish");

		// 6. THE FULL LIFETIME: a fresh placement lasts its 300 s, then goes on the tick.
		place(kit_row_id, centre.x + 1, centre.y, now + 10.0);
		sim.tick_placed_objects(now + 10.0 + lifetime_seconds - 2.0);
		check(sim.m_placed_objects.size() == 1, "placed objects: an object outlives 298 of its 300 s");
		sim.tick_placed_objects(now + 10.0 + lifetime_seconds + 1.0);
		check(sim.m_placed_objects.empty() && !tiles->is_object_blocked(centre.x + 1, centre.y),
		      "placed objects: the 300 s are up: the object is removed on the tick and its tile opens");

		// 6b. HB-0670: a kit of a profession the character has not learned is refused (placement and plain use), the
		// notice carrying the profession id; learned, it places. A GM is not exempt: this is knowing the skill.
		sim.m_placed_objects.clear();
		constexpr double gated_at = now + 500.0;
		player.gm_available = true;
		player.role_level = hb::shared::game::gm_role_level;
		constexpr std::uint16_t gated_durability = 3;
		const auto gated_held = find_inventory_item(player, gated_kit_row_id);
		gated_held->max_durability = gated_durability;
		gated_held->current_durability = gated_durability;
		const std::size_t bag_before = player.inventory.size();
		mark = player.conn.queued_bytes().size();
		place(gated_kit_row_id, centre.x + 1, centre.y, gated_at);
		sim.handle_use_item(player, net::use_item_request{.row_id = gated_kit_row_id}, gated_at);
		std::size_t gated_notices = 0;
		bool gated_names_profession = true;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
			if (notice.has_value() && notice->code == static_cast<std::uint16_t>(net::notice_code::placement_requires_profession))
			{
				++gated_notices;
				gated_names_profession = gated_names_profession && notice->subject_item_id == gated_profession_id;
			}
		}
		const auto gated_after = find_inventory_item(player, gated_kit_row_id);
		check(gated_after != player.inventory.end() && player.inventory.size() == bag_before &&
		          gated_after->quantity == 1 && gated_after->current_durability == gated_durability,
		      "placed objects: a refused gated kit stays in the bag with its quantity and durability untouched");
		check(sim.m_placed_objects.empty() && gated_notices == 2 && gated_names_profession,
		      "placed objects: an unlearned profession refuses the placement and the plain use (GM too), naming the profession");
		player.professions.push_back(net::profession_skill_entry{.profession_id = gated_profession_id});
		place(gated_kit_row_id, centre.x + 1, centre.y, gated_at + 2.0);
		check(sim.m_placed_objects.size() == 1, "placed objects: once the profession is learned the same kit places");
		player.professions.clear();
		sim.tick_placed_objects(gated_at + 2.0 + lifetime_seconds + 1.0); // expire it: the map object must go too
		sim.m_placed_objects.clear();
		player.gm_available = false;
		player.role_level = 0;

		// 7. A CATALOG FAULT: a kit naming a non-station type places nothing.
		sim.m_placed_objects.clear();
		static_cast<void>(maps.replace_gameobjects(served));
		mark = player.conn.queued_bytes().size();
		place(kit_row_id, centre.x + 1, centre.y, now + 400.0);
		check(sim.m_placed_objects.empty(), "placed objects: a kit whose type the catalog lacks places nothing");
		return check.ok();
	}

	bool world_runtime::self_test_cooking(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		// 0. THE PROFESSION CURVE per skill_max: Mining's 400 / 2500 as before, Cooking's own 100 / 10000.
		constexpr int mining_top_cost = 2500;
		constexpr int cooking_top_cost = 10000;
		constexpr int cooking_skill_max = 100;
		constexpr std::uint32_t huge_progress = 1'000'000;
		const game::skill_curve mining_curve = game::profession_curve_of(game::profession_skill_max);
		const game::skill_curve cooking_curve = game::profession_curve_of(cooking_skill_max);
		const game::skill_advance past_the_top =
			game::advance_skill(cooking_curve, cooking_skill_max, 0, huge_progress, cooking_top_cost);
		const game::skill_advance mining_past_100 =
			game::advance_skill(mining_curve, cooking_skill_max, 0, huge_progress, mining_top_cost);
		check(mining_curve.span == game::profession_curve.span &&
		          mining_curve.step_cost_floor == game::profession_curve.step_cost_floor &&
		          mining_curve.progress_scale == game::profession_curve.progress_scale &&
		          game::skill_step_cost(mining_curve, game::profession_skill_max - 1, mining_top_cost) == mining_top_cost &&
		          game::skill_step_cost(cooking_curve, cooking_skill_max - 1, cooking_top_cost) == cooking_top_cost &&
		          past_the_top.value == cooking_skill_max && past_the_top.progress == 0 &&
		          mining_past_100.value > cooking_skill_max,
		      "cooking: a profession's curve spans its own skill_max: Mining 400 as before, Cooking tops out at 100");

		// 1. THE WIRE: recipes round trip; the professions blob carries kind last, and an older blob reads kind 0.
		net::recipe_cache_row recipe_row;
		recipe_row.id = 7;
		recipe_row.profession_id = 2;
		recipe_row.required_skill = 300; // above a byte: the u16 must carry it whole
		recipe_row.station_type = static_cast<std::uint8_t>(game::station_type::cooking);
		recipe_row.cook_ms = 2000;
		recipe_row.inputs = {net::recipe_item_cache_row{.item_id = 136, .qty = 1}};
		recipe_row.outputs = {net::recipe_item_cache_row{.item_id = 146, .qty = 2},
		                      net::recipe_item_cache_row{.item_id = 147, .qty = 1}};
		const std::vector<std::uint8_t> recipes_blob = net::serialize_recipes_blob({recipe_row});
		const std::vector<net::recipe_cache_row> recipes_back = net::parse_recipes_blob(recipes_blob);
		const std::vector<std::uint8_t> recipes_cut(recipes_blob.begin(), recipes_blob.end() - 1);
		check(recipes_back.size() == 1 && recipes_back[0] == recipe_row && net::parse_recipes_blob(recipes_cut).empty(),
		      "cooking: the recipes blob round-trips (inputs, outputs, a u16 skill) and a truncated one parses as nothing");
		net::profession_cache_row profession_row;
		profession_row.id = 2;
		profession_row.internal_name = "cooking";
		profession_row.skill_max = cooking_skill_max;
		profession_row.learn_cost_gold = 250;
		profession_row.kind = static_cast<std::uint8_t>(game::profession_kind::secondary);
		std::vector<std::uint8_t> professions_blob = net::serialize_professions_blob({profession_row});
		const std::vector<net::profession_cache_row> with_kind = net::parse_professions_blob(professions_blob);
		professions_blob.pop_back(); // the blob from before kind existed
		const std::vector<net::profession_cache_row> without_kind = net::parse_professions_blob(professions_blob);
		check(with_kind.size() == 1 && with_kind[0] == profession_row && without_kind.size() == 1 &&
		          without_kind[0].kind == 0 && without_kind[0].learn_cost_gold == 250 &&
		          without_kind[0].skill_max == cooking_skill_max,
		      "cooking: the professions blob carries kind last, and an older blob reads kind 0 with the rest intact");
		const net::message cook_message = net::cook_request{.object_id = 5, .recipe_id = 6, .count = 7}.serialize();
		const std::optional<net::cook_request> cook_back = net::cook_request::deserialize(cook_message);
		const net::message zero_count = net::cook_request{.object_id = 5, .recipe_id = 6, .count = 0}.serialize();
		const net::message huge_count =
			net::cook_request{.object_id = 5, .recipe_id = 6, .count = net::cook_count_max + 1}.serialize();
		check(cook_back.has_value() && cook_back->object_id == 5 && cook_back->recipe_id == 6 && cook_back->count == 7 &&
		          !net::cook_request::deserialize(zero_count).has_value() &&
		          !net::cook_request::deserialize(huge_count).has_value() &&
		          static_cast<std::uint16_t>(net::message_id::place_gameobject_request) == 0x0227 &&
		          static_cast<std::uint16_t>(net::message_id::placed_object_lifetimes) == 0x0228 &&
		          static_cast<std::uint16_t>(net::message_id::cook_request) == 0x0229 &&
		          static_cast<std::uint16_t>(net::message_id::cook_cancel_request) == 0x022A &&
		          static_cast<std::uint16_t>(net::message_id::cook_progress) == 0x022B &&
		          static_cast<std::uint16_t>(net::message_id::despawn_placed_object_request) == 0x022C,
		      "cooking: a cook request round-trips and refuses a count of 0 or past 999; the wire ids are 0x0227..0x022C");

		// 2. THE RIG: a profession id 2 of Cooking's shape, a station, a recipe, items.
		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "cooking: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		static_cast<void>(sim.m_placed_object_ids.seed(minted_row_floor));
		sim.m_now_seconds = now;
		sim.m_clients.reserve(1);
		constexpr std::int64_t cooking_id = game::profession_cooking_id;
		std::erase_if(sim.m_profession_roster, [](const profession_definition& row) { return row.id == cooking_id; });
		sim.m_profession_roster.push_back(profession_definition{.id = static_cast<std::uint16_t>(cooking_id),
		                                                        .internal_name = "cooking",
		                                                        .kind = game::profession_kind::secondary,
		                                                        .skill_max = cooking_skill_max,
		                                                        .top_step_cost = cooking_top_cost,
		                                                        .learn_cost_gold = 250});
		constexpr int raw_item_id = self_test_ids::cooking_raw_item;
		constexpr int cooked_item_id = self_test_ids::cooking_cooked_item;
		constexpr std::int64_t recipe_id = self_test_ids::cooking_recipe;
		constexpr int stack_max = 500;
		item_definition raw;
		raw.id = raw_item_id;
		raw.item_name = "self_test_raw";
		raw.max_stack = stack_max;
		rig.items.self_test_define(raw);
		item_definition cooked;
		cooked.id = cooked_item_id;
		cooked.item_name = "self_test_cooked";
		cooked.max_stack = stack_max;
		rig.items.self_test_define(cooked);
		recipe_definition recipe;
		recipe.id = recipe_id;
		recipe.internal_name = "self_test_cook";
		recipe.profession_id = cooking_id;
		recipe.required_skill = 1;
		recipe.station = game::station_type::cooking;
		recipe.cook_ms = game::recipe_cook_ms_default;
		recipe.skill_gain_percent = game::recipe_skill_gain_percent_max;
		recipe.inputs = {recipe_item{.item_id = raw_item_id, .qty = 1}};
		recipe.outputs = {recipe_item{.item_id = cooked_item_id, .qty = 1}};
		sim.m_recipes.self_test_define(recipe);
		check(sim.m_recipes.find(recipe_id) != nullptr && sim.m_recipes.find(recipe_id + 1) == nullptr,
		      "cooking: the catalog finds a recipe by id");
		recipe_catalog judged;
		recipe_definition too_hard = recipe;
		too_hard.id = recipe_id + 1;
		too_hard.required_skill = cooking_skill_max + 1;
		recipe_definition unknown_profession = recipe;
		unknown_profession.id = recipe_id + 2;
		unknown_profession.profession_id = cooking_id + 1000;
		judged.self_test_define(recipe);
		judged.self_test_define(too_hard);
		judged.self_test_define(unknown_profession);
		const std::size_t dropped = judged.drop_unresolved(
			[&sim](std::int64_t profession_id)
			{
				const profession_definition* profession = sim.profession_of(profession_id);
				return profession != nullptr ? profession->skill_max : 0;
			},
			[](std::int64_t) { return true; });
		check(dropped == 2 && judged.find(recipe_id) != nullptr && judged.find(recipe_id + 1) == nullptr &&
		          judged.find(recipe_id + 2) == nullptr,
		      "cooking: a recipe above its profession's skill_max, or of an unknown profession, is left out at load");

		const gameobject_catalog served = maps.gameobjects();
		gameobject_catalog with_station = served;
		with_station.self_test_define(station_type_id, synthetic_station());
		static_cast<void>(maps.replace_gameobjects(with_station));
		const game::tile_coord centre = field->centre;
		const std::int64_t map_id = field->identity.id;
		client_session& player =
			sim.self_test_enter_player(player_id, player_character, field->identity, centre.x, centre.y);
		constexpr int test_hp = 100; // the default session holds 1 hp, which the hit checks below would kill
		player.max_hp = test_hp;
		player.current_hp = test_hp;
		const auto hold = [&player](std::uint64_t row_id, int item_id, std::uint32_t quantity)
		{
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(item_id);
			item.quantity = quantity;
			item.location = location_inventory;
			player.inventory.push_back(item);
		};
		const auto units = [&player](int item_id) { return bag_units_of(player, item_id); };
		const auto clear_bag = [&player]() { player.inventory.clear(); };
		placed_object_state owned_by_other;
		owned_by_other.owner_character_id = other_character; // everyone may cook at any fire
		owned_by_other.source_item_id = kit_item_id;
		owned_by_other.map_id = map_id;
		owned_by_other.expires_at_seconds = now + lifetime_seconds;
		const std::optional<std::uint32_t> fire =
			sim.spawn_placed_object(owned_by_other, station_type_id, centre.x + 1, centre.y);
		check(fire.has_value(), "cooking: a station stands beside the player");
		if (!fire.has_value())
		{
			return check.ok();
		}
		const std::uint32_t fire_id = *fire;
		const auto notice_sent = [&player](std::size_t mark, net::notice_code code)
		{
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent);
				if (notice.has_value() && notice->code == static_cast<std::uint16_t>(code))
				{
					return true;
				}
			}
			return false;
		};
		const auto progress_since = [&player](std::size_t mark)
		{
			std::vector<net::cook_progress> seen;
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const auto progress = net::cook_progress::deserialize(sent); progress.has_value())
				{
					seen.push_back(*progress);
				}
			}
			return seen;
		};
		const auto states = [](const std::vector<net::cook_progress>& progress)
		{
			std::vector<net::cook_state> order;
			for (const net::cook_progress& entry : progress)
			{
				order.push_back(entry.state);
			}
			return order;
		};
		const auto dialog_end_reason = [&player](std::size_t mark) -> std::optional<std::uint8_t>
		{
			for (const net::message& sent : self_test_queued_messages(player, mark))
			{
				if (const auto ended = net::object_dialog_end::deserialize(sent); ended.has_value())
				{
					return ended->reason;
				}
			}
			return std::nullopt;
		};
		const auto open_station = [&sim, &player, fire_id](double at)
		{ sim.handle_object_interact(player, net::object_interact_request{.object_id = fire_id}, at); };
		const auto cook = [&sim, &player, fire_id](std::uint16_t count, double at)
		{
			sim.handle_cook_request(
				player,
				net::cook_request{.object_id = fire_id, .recipe_id = static_cast<std::uint32_t>(recipe_id), .count = count},
				at);
		};

		// 3. OPENING: only for those who learned Cooking; the window locks movement.
		std::size_t mark = player.conn.queued_bytes().size();
		open_station(now);
		check(notice_sent(mark, net::notice_code::profession_not_learned) && player.dialog_object_id == 0 &&
		          !player.station_locked,
		      "cooking: a station refuses a player who has not learned Cooking with profession_not_learned");
		constexpr int full_chance_skill = 1 + game::profession_harvest_chance_full_gap; // 100% on a recipe of skill 1
		sim.load_character_professions(player, {stored_profession{cooking_id, full_chance_skill, 0}});
		mark = player.conn.queued_bytes().size();
		open_station(now);
		bool opened_cooking_window = false;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			const std::optional<net::object_dialog_open> open = net::object_dialog_open::deserialize(sent);
			opened_cooking_window =
				opened_cooking_window ||
				(open.has_value() && open->object_id == fire_id &&
			     open->dialog_kind == static_cast<std::uint8_t>(game::gameobject_dialog_kind::cooking_station));
		}
		check(opened_cooking_window && player.station_locked && player.dialog_object_id == fire_id,
		      "cooking: a player who learned Cooking opens any fire's window (cooking_station) and is locked");
		net::move_request step;
		step.from_x = static_cast<std::int16_t>(centre.x);
		step.from_y = static_cast<std::int16_t>(centre.y);
		step.to_x = static_cast<std::int16_t>(centre.x);
		step.to_y = static_cast<std::int16_t>(centre.y - 1);
		step.direction = static_cast<std::uint8_t>(game::direction_from_delta(0, -1));
		mark = player.conn.queued_bytes().size();
		sim.handle_move(player, step, now);
		bool locked_in_place = false;
		for (const net::message& sent : self_test_queued_messages(player, mark))
		{
			const std::optional<net::move_reject> refused = net::move_reject::deserialize(sent);
			locked_in_place =
				locked_in_place || (refused.has_value() && refused->reason == net::move_reject_reason::immobile);
		}
		check(locked_in_place && player.entity.tile_x() == centre.x && player.entity.tile_y() == centre.y,
		      "cooking: a step during a station use is refused as immobile");

		// 4. THE REFUSALS at the request, each with its notice and a cancelled progress for the window.
		clear_bag();
		mark = player.conn.queued_bytes().size();
		cook(1, now);
		check(notice_sent(mark, net::notice_code::cook_missing_ingredients) && !player.cook.has_value() &&
		          states(progress_since(mark)) == std::vector<net::cook_state>{net::cook_state::cancelled},
		      "cooking: missing inputs are refused with cook_missing_ingredients and a cancelled progress");
		hold(1, raw_item_id, 3);
		const int bag_limit = sim.m_ground.inventory_max;
		sim.m_ground.inventory_max = sim.bag_slots_used(player);
		mark = player.conn.queued_bytes().size();
		cook(1, now);
		check(notice_sent(mark, net::notice_code::cook_bag_full) && !player.cook.has_value() && units(raw_item_id) == 3,
		      "cooking: an output with no room is refused with cook_bag_full and nothing is consumed");
		sim.m_ground.inventory_max = bag_limit;
		sim.handle_cook_request(player,
		                        net::cook_request{.object_id = fire_id + 1,
		                                          .recipe_id = static_cast<std::uint32_t>(recipe_id),
		                                          .count = 1},
		                        now);
		sim.handle_cook_request(player, net::cook_request{.object_id = fire_id, .recipe_id = 12345, .count = 1}, now);
		check(!player.cook.has_value(), "cooking: a request for another object or an unknown recipe is dropped");

		// 5. A BATCH: nothing is consumed at the start; each 2 s wait consumes one input and grants one output.
		constexpr double wait = 2.0;
		constexpr double early = 1.9;
		constexpr double just_past = 2.01;
		mark = player.conn.queued_bytes().size();
		cook(2, now);
		const std::vector<net::cook_progress> started = progress_since(mark);
		check(player.cook.has_value() && units(raw_item_id) == 3 && units(cooked_item_id) == 0 &&
		          states(started) == std::vector<net::cook_state>{net::cook_state::started} &&
		          started[0].remaining == 2 && started[0].cook_ms == game::recipe_cook_ms_default,
		      "cooking: a batch starts (remaining 2, 2000 ms) and consumes nothing yet");
		const std::size_t reopen_mark = player.conn.queued_bytes().size(); // `mark` stays at the batch's start
		open_station(now + 0.2);
		bool reopened = false;
		for (const net::message& sent : self_test_queued_messages(player, reopen_mark))
		{
			reopened = reopened || net::object_dialog_open::deserialize(sent).has_value();
		}
		check(!reopened && player.cook.has_value(), "cooking: re-clicking the open station mid-craft is ignored");
		cook(1, now + 0.5); // a second request while one runs is dropped
		sim.step_cooking(now + early);
		check(units(raw_item_id) == 3 && player.cook.has_value(), "cooking: before the wait is over, nothing is consumed");
		sim.step_cooking(now + just_past);
		check(units(raw_item_id) == 2 && units(cooked_item_id) == 1 && player.cook.has_value() &&
		          player.cook->remaining == 1,
		      "cooking: the first wait completes: one input consumed, one output granted, the next craft begins");
		sim.step_cooking(now + just_past + wait);
		const std::vector<net::cook_state> expected_batch = {net::cook_state::started, net::cook_state::succeeded,
		                                                    net::cook_state::started, net::cook_state::succeeded,
		                                                    net::cook_state::finished};
		check(units(raw_item_id) == 1 && units(cooked_item_id) == 2 && !player.cook.has_value() &&
		          states(progress_since(mark)) == expected_batch,
		      "cooking: the batch ends finished; progress ran started, succeeded, started, succeeded, finished");
		const net::profession_skill_entry* learned = learned_profession(player, cooking_id);
		check(learned != nullptr &&
		          learned->progress == 2 * static_cast<std::uint32_t>(game::profession_gain_floor_percent) &&
		          player.professions_unsent,
		      "cooking: each craft gains skill by the shared falloff (the 10 hundredths floor at gap 50), sent once");

		// 6. CANCEL stops the craft in hand and frees the player; nothing is consumed.
		mark = player.conn.queued_bytes().size();
		cook(1, now + 10.0);
		sim.step_cooking(now + 11.0);
		sim.handle_cook_cancel(player, net::cook_cancel_request{.object_id = fire_id});
		check(!player.cook.has_value() && units(raw_item_id) == 1 && units(cooked_item_id) == 2 &&
		          !player.station_locked &&
		          dialog_end_reason(mark) == static_cast<std::uint8_t>(net::object_dialog_end_reason::closed) &&
		          states(progress_since(mark)) ==
		              std::vector<net::cook_state>{net::cook_state::started, net::cook_state::cancelled},
		      "cooking: Cancel mid-craft cancels it, consumes nothing, closes the window and frees movement");

		// 7. A HIT interrupts: cook_interrupted, a cancelled progress, the window closed.
		open_station(now + 12.0);
		cook(1, now + 12.0);
		sim.apply_health_delta(player, -1, health_source{}, nullptr, now + 12.0, damage_delivery::status_tick);
		check(player.cook.has_value() && player.station_locked,
		      "cooking: a damage-over-time tick does not interrupt the craft or close the window");
		sim.apply_health_delta(player, -1, health_source{}, nullptr, now + 12.0, damage_delivery::melee);
		check(!player.cook.has_value() && !player.station_locked, "cooking: a flinching blow interrupts the craft");
		open_station(now + 12.0);
		cook(1, now + 12.0);
		mark = player.conn.queued_bytes().size();
		sim.interrupt_station_use(player);
		check(!player.cook.has_value() && units(raw_item_id) == 1 && !player.station_locked &&
		          notice_sent(mark, net::notice_code::cook_interrupted) &&
		          dialog_end_reason(mark) == static_cast<std::uint8_t>(net::object_dialog_end_reason::player_state) &&
		          states(progress_since(mark)) == std::vector<net::cook_state>{net::cook_state::cancelled},
		      "cooking: a hit (or a swing or a cast) stops the craft with cook_interrupted, consumes nothing and "
		      "closes the window");

		// 8. THE FIRE GOING takes the window and the craft with it.
		open_station(now + 13.0);
		cook(1, now + 13.0);
		mark = player.conn.queued_bytes().size();
		sim.remove_placed_object(fire_id);
		check(!player.cook.has_value() && units(raw_item_id) == 1 && !player.station_locked &&
		          dialog_end_reason(mark) == static_cast<std::uint8_t>(net::object_dialog_end_reason::object_gone),
		      "cooking: a fire that despawns ends the window (object_gone) and the craft, consuming nothing");

		// 9. A FAILED CRAFT loses its inputs and grants nothing: skill 1 succeeds 10% of the time.
		const std::optional<std::uint32_t> second_fire =
			sim.spawn_placed_object(owned_by_other, station_type_id, centre.x + 1, centre.y);
		check(second_fire.has_value(), "cooking: a second fire stands for the failure run");
		if (!second_fire.has_value())
		{
			return check.ok();
		}
		const std::uint32_t fire_two = *second_fire;
		sim.load_character_professions(player, {stored_profession{cooking_id, 1, 0}});
		clear_bag();
		constexpr std::uint32_t failure_run_inputs = 60;
		hold(2, raw_item_id, failure_run_inputs);
		sim.handle_object_interact(player, net::object_interact_request{.object_id = fire_two}, now + 20.0);
		mark = player.conn.queued_bytes().size();
		sim.handle_cook_request(player,
		                        net::cook_request{.object_id = fire_two,
		                                          .recipe_id = static_cast<std::uint32_t>(recipe_id),
		                                          .count = static_cast<std::uint16_t>(failure_run_inputs)},
		                        now + 20.0);
		double clock = now + 20.0;
		for (std::uint32_t craft = 0; craft < failure_run_inputs && player.cook.has_value(); ++craft)
		{
			clock += just_past;
			sim.step_cooking(clock);
		}
		int succeeded = 0;
		int failed = 0;
		for (const net::cook_progress& entry : progress_since(mark))
		{
			succeeded += entry.state == net::cook_state::succeeded ? 1 : 0;
			failed += entry.state == net::cook_state::failed ? 1 : 0;
		}
		check(failed > 0 && succeeded + failed == static_cast<int>(failure_run_inputs) && units(raw_item_id) == 0 &&
		          units(cooked_item_id) == succeeded && !player.cook.has_value(),
		      std::format("cooking: at skill 1 some crafts fail ({} of {}): every craft consumed its input, only "
		                  "successes granted an output",
		                  failed, failure_run_inputs));
		sim.remove_placed_object(fire_two);

		// 10. THE LEARN RULE: a Traveler (or no path) is refused with path_required and pays nothing; a GM never is;
		//     a chosen non-Traveler path learns.
		int trainer_creature = 0;
		std::uint16_t trained_profession = 0;
		constexpr int creature_id_scan_end = 1000; // past every authored creature id
		for (int id = 1; id < creature_id_scan_end && trainer_creature == 0; ++id)
		{
			for (const npc_offering& offering : rig.dialogue.offerings_of(id))
			{
				if (offering.kind == static_cast<int>(game::offering_kind::profession_trainer))
				{
					trainer_creature = id;
					trained_profession = static_cast<std::uint16_t>(offering.profession_id);
				}
			}
		}
		const profession_definition* trained = sim.profession_of(trained_profession);
		check(trainer_creature != 0 && trained != nullptr,
		      std::format("cooking: a creature carries a profession_trainer offering ({})", trainer_creature));
		if (trainer_creature != 0 && trained != nullptr)
		{
			constexpr std::uint32_t trainer_ucid = creature_ucid_base + 661;
			npc trainer = self_test_creature(trainer_ucid, map_id, centre.x - 1, centre.y);
			trainer.creature_id = trainer_creature;
			static_cast<void>(sim.add_npc(std::move(trainer), now));
			constexpr std::uint8_t traveler_path = 201;
			constexpr std::uint8_t other_path = 202;
			sim.m_archetype_roster = {net::archetype_cache_row{.id = traveler_path, .internal_name = "traveler"},
			                          net::archetype_cache_row{.id = other_path, .internal_name = "self_test_path"}};
			constexpr std::int64_t purse = 5000;
			player.talk_npc_ucid = trainer_ucid;
			const net::profession_learn_request learn{.npc_ucid = trainer_ucid, .profession_id = trained->id};
			const auto learn_outcome =
				[&sim, &player, &learn](std::size_t from_mark) -> std::optional<net::profession_outcome>
			{
				sim.handle_profession_learn(player, learn);
				std::optional<net::profession_outcome> found;
				for (const net::message& sent : self_test_queued_messages(player, from_mark))
				{
					if (const auto reply = net::profession_learn_result::deserialize(sent); reply.has_value())
					{
						found = reply->result;
					}
				}
				return found;
			};
			const auto reset_learner = [&](std::uint8_t path, bool gm)
			{
				player.professions.clear();
				player.archetype_id = path;
				player.role_level = gm ? game::gm_role_level : 0;
				player.gm_available = gm;
				clear_bag();
				write_unit gold_unit = atomic_unit(unit_profession_learn);
				static_cast<void>(
					sim.grant_gold(player, trained->learn_cost_gold + purse, gold_source::sale, gold_unit));
			};
			reset_learner(traveler_path, false);
			mark = player.conn.queued_bytes().size();
			check(learn_outcome(mark) == net::profession_outcome::path_required &&
			          learned_profession(player, trained->id) == nullptr &&
			          sim.player_gold(player) == trained->learn_cost_gold + purse,
			      "cooking: a Traveler is refused any profession with path_required, charged nothing");
			reset_learner(0, false);
			mark = player.conn.queued_bytes().size();
			check(learn_outcome(mark) == net::profession_outcome::path_required &&
			          learned_profession(player, trained->id) == nullptr,
			      "cooking: a character with no path chosen is refused with path_required");
			constexpr std::uint8_t unrostered_path = 203;
			reset_learner(unrostered_path, false);
			mark = player.conn.queued_bytes().size();
			check(learn_outcome(mark) == net::profession_outcome::path_required,
			      "cooking: a path id missing from the roster fails closed with path_required");
			reset_learner(other_path, false);
			mark = player.conn.queued_bytes().size();
			check(learn_outcome(mark) == net::profession_outcome::done &&
			          learned_profession(player, trained->id) != nullptr && sim.player_gold(player) == purse,
			      "cooking: a character on a chosen non-Traveler path learns, and pays the price");
			reset_learner(traveler_path, true);
			mark = player.conn.queued_bytes().size();
			check(learn_outcome(mark) == net::profession_outcome::done &&
			          learned_profession(player, trained->id) != nullptr && sim.player_gold(player) == purse,
			      "cooking: a GM who is a Traveler learns all the same, and still pays the price");
			reset_learner(traveler_path, true);
			player.gm_available = false; // the role is granted but the account's gate is off: no GM, no bypass
			mark = player.conn.queued_bytes().size();
			check(learn_outcome(mark) == net::profession_outcome::path_required,
			      "cooking: a role without the account's GM gate does not bypass the rule");
			player.role_level = 0;
			player.archetype_id = 0;
		}

		// 11. THE PROFESSION STEP COST on the wire follows each profession's own span.
		const auto step_cost_sent = [&sim, &player](int skill, std::uint32_t fallback)
		{
			sim.load_character_professions(player, {stored_profession{cooking_id, skill, 0}});
			const std::size_t from_mark = player.conn.queued_bytes().size();
			sim.send_profession_skills(player);
			std::uint32_t cost = fallback;
			for (const net::message& sent : self_test_queued_messages(player, from_mark))
			{
				if (const auto skills = net::profession_skills::deserialize(sent);
				    skills.has_value() && !skills->professions.empty())
				{
					cost = skills->professions.front().step_cost;
				}
			}
			return cost;
		};
		check(step_cost_sent(cooking_skill_max - 1, 0) == cooking_top_cost * game::profession_progress_scale,
		      "cooking: the step into Cooking's top (skill 100) costs its top_step_cost, on its own 100-point curve");
		check(step_cost_sent(cooking_skill_max, 1) == 0,
		      "cooking: a profession at its own skill_max sends no step cost");

		static_cast<void>(maps.replace_gameobjects(served));
		return check.ok();
	}

} // namespace hb::server

#endif // DEF_CLAUDE_TESTING
