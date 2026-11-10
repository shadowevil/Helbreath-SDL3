#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "shared/game/item.h"
#include "shared/game/shop.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// HB-0395 groundwork (wave 1, server-B): the fire points' probe and their self-tests. Debug builds only.
// Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	world_runtime::fire_point_recording::fire_point_recording()
	{
		active_fire_point_recording() = this;
	}

	world_runtime::fire_point_recording::~fire_point_recording()
	{
		active_fire_point_recording() = nullptr;
	}

	std::size_t world_runtime::fire_point_recording::count(fire_point point, int cause, std::size_t from,
	                                                         std::uint64_t subject) const
	{
		std::size_t matched = 0;
		for (std::size_t index = from; index < notes.size(); ++index)
		{
			const fire_point_note& note = notes[index];
			const bool cause_matches = cause == any_cause || note.cause == cause;
			const bool subject_matches = subject == 0 || note.subject == subject;
			matched += note.point == point && cause_matches && subject_matches ? 1 : 0;
		}
		return matched;
	}

	world_runtime::fire_point_recording*& world_runtime::active_fire_point_recording()
	{
		static fire_point_recording* active = nullptr;
		return active;
	}

	void world_runtime::note_fire_point(const fire_point_note& note)
	{
		if (fire_point_recording* recording = active_fire_point_recording())
		{
			recording->notes.push_back(note);
		}
	}

	world_runtime::client_session* world_runtime::self_test_log_in(std::int64_t character_id, const map_identity& map,
	                                                               hb::shared::game::tile_coord tile,
	                                                               std::vector<stored_item> items)
	{
		constexpr int first_level = 1;
		pending_entry entry;
		entry.ticket = std::format("{:032x}", character_id);
		entry.account_id = character_id;
		entry.character_id = character_id;
		entry.character_name = std::format("t{}", character_id);
		entry.map_id = map.id;
		entry.spawn = spawn_point{.x = tile.x, .y = tile.y, .direction = 0};
		stored_character_row& row = entry.character.row;
		row.name = entry.character_name;
		for (std::int64_t* stat : {&row.strength, &row.vitality, &row.dexterity, &row.intelligence, &row.magic,
		                           &row.spirit, &row.agility})
		{
			*stat = hb::shared::net::character_stat_base;
		}
		row.level = first_level;
		row.starter_items_granted = true; // HB-0629: an existing character, so the entry grants no creation set
		// HB-0892: every path records a whole row's provenance with it, so the scripted rows arrive recorded
		// HB-0898: a whole row arrives linked, as every path writes one; a stack never is
		for (stored_item& item : items)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(item.item_id));
			if (item.uiid == item_uiid::none && def != nullptr && is_whole(*def, item.affix.has_value()))
			{
				item.uiid = m_item_ids.uiids.seeded() ? m_item_ids.uiids.take().value_or(item_uiid::none)
				                                      : static_cast<item_uiid>(item.row_id + item_id_sequences::self_test_uiid_offset);
			}
			if (item.uiid != item_uiid::none)
			{
				entry.character.presence.provenance[item.uiid] = hb::shared::game::item_holder::player_items;
			}
		}
		entry.character.items = std::move(items);
		hb::shared::net::world_enter_request request;
		request.character = entry.character_name;
		request.ticket = entry.ticket;
		m_pending.reserve(std::move(entry));
		m_clients.push_back(client_session{hb::shared::net::connection(hb::shared::net::tcp_socket{}), false, 0, 0,
		                                   std::string{}, hb::shared::game::player{}, 0.0});
		client_session& session = m_clients.back();
		session.accept_sequence = ++m_accept_sequence;
		return admit_to_world(session, request.serialize()) && session.entered ? &session : nullptr;
	}

	bool world_runtime::self_test_item_fire_points(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::size_t sessions_reserved = 1;
		constexpr std::uint32_t object_id_floor = 395;
		constexpr std::int64_t character_id = 3951;
		constexpr std::uint32_t keeper_ucid = creature_ucid_base + 3951;
		constexpr std::int64_t minted_row_id_floor = 395'000;
		constexpr std::int64_t buyback_id_floor = 395'000;
		constexpr int armor_id = self_test_ids::groundwork_b_armor_id;
		constexpr int potion_id = self_test_ids::groundwork_b_potion_id;
		constexpr int heal_effect_id = self_test_ids::groundwork_b_heal_effect_id;
		constexpr int heal_points = 1;
		constexpr int armor_durability = 10;
		constexpr int armor_sell_price = 10;
		constexpr int potion_stack = 10;
		constexpr int armors_granted = 2;
		// The loaded rows sit below minted_row_id_floor, so no grant mints one of their row ids again.
		constexpr std::uint64_t broken_worn_row_id = 394'001;
		constexpr std::uint64_t potion_row_id = 394'002;
		constexpr std::int64_t gold_paid = 5000;
		constexpr std::uint32_t whole_stack = 0; // a drop or sale of quantity 0 takes the whole stack
		constexpr double now = 10.0;
		constexpr int any = fire_point_recording::any_cause;
		const std::string_view shops_table = "shops";
		const auto cause = [](auto value) { return static_cast<int>(value); };

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "item fire points: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const game::tile_coord centre = field->centre;

		// The test's own items: a durable body armour, and a potion its one use spends.
		effect_definition heal;
		heal.id = heal_effect_id;
		heal.kind = static_cast<int>(game::item_effect::heal);
		heal.trigger = static_cast<int>(game::effect_trigger::on_item_use);
		heal.value_min = heal_points;
		heal.value_max = heal_points;
		rig.items.self_test_define_effect(heal);
		item_definition armor;
		armor.id = armor_id;
		armor.item_name = "self_test_armor";
		armor.equip_position = static_cast<int>(game::equip_position::body);
		armor.item_type = static_cast<int>(game::item_type::armor);
		armor.is_equippable = true;
		armor.max_durability = armor_durability;
		armor.value = armor_sell_price;
		rig.items.self_test_define(armor);
		item_definition potion;
		potion.id = potion_id;
		potion.item_name = "self_test_potion";
		potion.item_type = static_cast<int>(game::item_type::consumable);
		potion.max_stack = potion_stack;
		potion.max_usage = 1;
		potion.effect_ids.front() = heal_effect_id;
		rig.items.self_test_define(potion);

		// A shop that buys and sells, with a buyable ware, and gold in the catalog.
		const shop_definition* shop = nullptr;
		int ware_id = 0;
		for (const hb::shared::db::row_set::row_view row : world.select_rows(std::string(shops_table), {"id"}, {}))
		{
			const shop_definition* candidate = rig.shops.shop_of(static_cast<int>(row.int64(0)));
			if (shop != nullptr || candidate == nullptr || !candidate->can_buy || !candidate->can_sell)
			{
				continue;
			}
			for (const shop_item& listing : rig.shops.items_of(candidate->id))
			{
				const item_definition* ware = rig.items.definition_of(listing.item_id);
				if (ware != nullptr && ware->id != rig.items.gold_item_id())
				{
					shop = candidate;
					ware_id = listing.item_id;
					break;
				}
			}
		}
		check(shop != nullptr && rig.items.definition_of(rig.items.gold_item_id()) != nullptr,
		      "item fire points: the world has gold and a shop that buys and sells");
		if (shop == nullptr || rig.items.definition_of(rig.items.gold_item_id()) == nullptr)
		{
			return check.ok();
		}

		sim.m_clients.reserve(sessions_reserved);
		sim.m_next_object_id = std::max(sim.m_next_object_id, object_id_floor);
		static_cast<void>(sim.m_item_ids.self_test_seed(minted_row_id_floor));
		static_cast<void>(sim.m_buyback_ids.seed(buyback_id_floor));
		fire_point_recording recording;

		// 1. LOGIN: each row arrives loaded; the broken worn one is then taken off through the funnel.
		stored_item broken_worn;
		broken_worn.row_id = static_cast<std::int64_t>(broken_worn_row_id);
		broken_worn.item_id = armor_id;
		broken_worn.quantity = 1;
		broken_worn.location = static_cast<std::int64_t>(location_equipped);
		broken_worn.current_durability = 0;
		stored_item potion_row;
		potion_row.row_id = static_cast<std::int64_t>(potion_row_id);
		potion_row.item_id = potion_id;
		potion_row.quantity = 1;
		potion_row.location = static_cast<std::int64_t>(location_inventory);
		client_session* entered =
			sim.self_test_log_in(character_id, field->identity, centre, {broken_worn, potion_row});
		check(entered != nullptr, "item fire points: the character logs in");
		if (entered == nullptr)
		{
			return check.ok();
		}
		client_session& player = *entered;
		const std::vector<fire_point_note>& notes = recording.notes;
		const auto index_of = [&notes](fire_point point, std::uint64_t subject)
		{
			const auto found = std::find_if(notes.begin(), notes.end(), [point, subject](const fire_point_note& note)
			                                { return note.point == point && note.subject == subject; });
			return found - notes.begin();
		};
		check(recording.count(fire_point::item_arrived, cause(item_origin::loaded), 0) == 2 &&
		          recording.count(fire_point::item_arrived, any, 0) == 2 &&
		          recording.count(fire_point::item_unequipped, cause(unequip_cause::load_fixup), 0, broken_worn_row_id) == 1 &&
		          index_of(fire_point::item_arrived, broken_worn_row_id) <
		              index_of(fire_point::item_unequipped, broken_worn_row_id),
		      "item fire points: login loads each row once, and a broken worn row is unequipped as load_fixup after it "
		      "arrives");

		// 2. USE: the potion's one use spends it.
		std::size_t from = notes.size();
		sim.handle_use_item(player, net::use_item_request{.row_id = potion_row_id}, now);
		check(recording.count(fire_point::item_departing, cause(item_departure::consumed), from, potion_row_id) == 1 &&
		          sim.find_inventory_item(player, potion_row_id) == player.inventory.end(),
		      "item fire points: a potion's last use departs as consumed");

		// 3. GRANT, then the unequip causes: displaced, requested, broken.
		from = notes.size();
		write_unit granted_unit = atomic_unit(unit_item_grant);
		const int granted = grant_item(player, *rig.items.definition_of(armor_id), armors_granted, armor_durability,
		                               sim.m_item_ids, hb::shared::util::now_unix_seconds(), granted_unit);
		check(granted == armors_granted &&
		          recording.count(fire_point::item_arrived, cause(item_origin::granted), from) == armors_granted,
		      "item fire points: each row a grant mints arrives as granted");
		const std::uint64_t first_armor = player.inventory[player.inventory.size() - 2].id;
		const std::uint64_t second_armor = player.inventory.back().id;
		sim.handle_equip(player, net::equip_request{.row_id = first_armor});
		from = notes.size();
		sim.handle_equip(player, net::equip_request{.row_id = second_armor});
		check(recording.count(fire_point::item_unequipped, cause(unequip_cause::displaced), from, first_armor) == 1 &&
		          recording.count(fire_point::item_unequipped, any, from) == 1,
		      "item fire points: an equip that takes a worn piece's slot unequips it as displaced, once");
		from = notes.size();
		sim.handle_unequip(player, net::unequip_request{.row_id = second_armor});
		check(recording.count(fire_point::item_unequipped, cause(unequip_cause::requested), from, second_armor) == 1,
		      "item fire points: taking a piece off passes the funnel as requested");
		sim.handle_equip(player, net::equip_request{.row_id = second_armor});
		from = notes.size();
		sim.wear_item(player, *sim.find_inventory_item(player, second_armor), armor_durability);
		check(recording.count(fire_point::item_unequipped, cause(unequip_cause::broken), from, second_armor) == 1,
		      "item fire points: a piece worn to 0 passes the funnel as broken");

		// 4. GOLD from a sale's credit, then a real sale and its buy-back.
		from = notes.size();
		write_unit gold_unit = atomic_unit(unit_shop_sell);
		const std::int64_t paid = sim.grant_gold(player, gold_paid, gold_source::sale, gold_unit);
		check(paid == gold_paid &&
		          recording.count(fire_point::gold_gaining, cause(gold_source::sale), from) == 1 &&
		          recording.count(fire_point::item_arrived, cause(item_origin::sale_proceeds), from) == 1,
		      "item fire points: gold passes grant_gold as a sale, and its first stack arrives as sale proceeds");
		npc keeper = self_test_creature(keeper_ucid, field->identity.id, centre.x + 1, centre.y);
		static_cast<void>(sim.add_npc(std::move(keeper), now));
		player.talk_npc_ucid = keeper_ucid;
		player.shop_id = static_cast<std::uint32_t>(shop->id);
		from = notes.size();
		sim.handle_shop_sell(player,
		                     net::shop_sell_request{.npc_ucid = keeper_ucid, .row_id = first_armor, .quantity = whole_stack});
		sim.self_test_land_shop_sales(); // HB-0885: the sale landed, so its credit is spendable
		check(recording.count(fire_point::item_departing, cause(item_departure::sold), from, first_armor) == 1 &&
		          recording.count(fire_point::gold_gaining, cause(gold_source::sale), from) == 1 &&
		          recording.count(fire_point::item_arrived, any, from) == 0,
		      "item fire points: a sale departs as sold, its credit passes grant_gold, and a held purse mints nothing");
		check(!player.buyback_pool.empty(), "item fire points: the sale is in the buy-back pool");
		if (player.buyback_pool.empty())
		{
			return check.ok();
		}
		from = notes.size();
		sim.handle_shop_buyback(player, net::shop_buyback_request{
		                                    .npc_ucid = keeper_ucid,
		                                    .buyback_id = static_cast<std::uint64_t>(player.buyback_pool.back().id)});
		check(recording.count(fire_point::item_arrived, cause(item_origin::bought_back), from) == 1,
		      "item fire points: a buy-back arrives as bought_back");
		const std::uint64_t bought_back = player.inventory.back().id;
		const std::size_t rows_before_buy = player.inventory.size();
		from = notes.size();
		sim.handle_shop_buy(player, net::shop_buy_request{.npc_ucid = keeper_ucid,
		                                                  .item_id = static_cast<std::uint32_t>(ware_id),
		                                                  .quantity = 1});
		const std::size_t minted = player.inventory.size() - rows_before_buy;
		check(minted <= 1 && recording.count(fire_point::item_arrived, cause(item_origin::bought), from) == minted &&
		          recording.count(fire_point::item_arrived, any, from) == minted,
		      "item fire points: a purchase's new row arrives as bought, and a top-up mints none");

		// 5. DROP and PICK UP: an item, gold, and a worn piece (taken off as it goes).
		from = notes.size();
		sim.handle_drop(player, net::drop_item_request{.row_id = bought_back, .quantity = whole_stack});
		check(recording.count(fire_point::item_departing, cause(item_departure::dropped), from, bought_back) == 1,
		      "item fire points: a drop departs as dropped");
		from = notes.size();
		sim.handle_pickup(player, net::pickup_request{});
		check(recording.count(fire_point::item_arrived, cause(item_origin::picked_up), from) == 1,
		      "item fire points: a pickup arrives as picked_up");
		const std::uint64_t picked = player.inventory.back().id;
		const auto purse = std::find_if(player.inventory.begin(), player.inventory.end(),
		                                [&rig](const net::inventory_item& item)
		                                { return static_cast<int>(item.item_id) == rig.items.gold_item_id(); });
		const std::uint64_t purse_row_id = purse != player.inventory.end() ? purse->id : 0;
		const std::int64_t purse_held = purse != player.inventory.end() ? static_cast<std::int64_t>(purse->quantity) : 0;
		from = notes.size();
		sim.handle_drop(player, net::drop_item_request{.row_id = purse_row_id, .quantity = whole_stack});
		sim.handle_pickup(player, net::pickup_request{});
		check(purse_row_id != 0 &&
		          recording.count(fire_point::item_departing, cause(item_departure::dropped), from, purse_row_id) == 1 &&
		          recording.count(fire_point::gold_gaining, cause(gold_source::pickup), from) == 1 &&
		          std::any_of(notes.begin() + static_cast<std::ptrdiff_t>(from), notes.end(),
		                      [purse_held](const fire_point_note& note)
		                      { return note.point == fire_point::gold_gaining && note.amount == purse_held; }) &&
		          recording.count(fire_point::item_arrived, cause(item_origin::picked_up), from) == 1,
		      "item fire points: picked-up gold passes grant_gold as a pickup for the whole pile, and its new stack "
		      "arrives as picked_up");
		sim.handle_equip(player, net::equip_request{.row_id = picked});
		from = notes.size();
		sim.handle_drop(player, net::drop_item_request{.row_id = picked, .quantity = whole_stack});
		check(recording.count(fire_point::item_unequipped, cause(unequip_cause::removed), from, picked) == 1 &&
		          recording.count(fire_point::item_departing, cause(item_departure::dropped), from, picked) == 1 &&
		          index_of(fire_point::item_unequipped, picked) < index_of(fire_point::item_departing, picked),
		      "item fire points: a worn piece dropped is taken off through the funnel as removed, then departs");

		// 6. SPENT: paying out the whole purse departs its stack as spent.
		from = notes.size();
		const auto new_purse = std::find_if(player.inventory.begin(), player.inventory.end(),
		                                    [&rig](const net::inventory_item& item)
		                                    { return static_cast<int>(item.item_id) == rig.items.gold_item_id(); });
		const std::uint64_t new_purse_row_id = new_purse != player.inventory.end() ? new_purse->id : 0;
		write_unit spend_unit = atomic_unit(unit_shop_buy);
		const bool spent = sim.spend_gold(player, sim.player_gold(player), spend_unit);
		check(spent && new_purse_row_id != 0 &&
		          recording.count(fire_point::item_departing, cause(item_departure::spent), from, new_purse_row_id) == 1,
		      "item fire points: gold paid out to the last coin departs its stack as spent");

		// 7. LOGOUT: every row still held departs unloaded, once, after the map is left.
		std::vector<std::uint64_t> held;
		for (const net::inventory_item& item : player.inventory)
		{
			held.push_back(item.id);
		}
		from = notes.size();
		sim.service_clients(monotonic_seconds());
		bool each_once = !held.empty();
		for (const std::uint64_t row_id : held)
		{
			each_once = each_once &&
			            recording.count(fire_point::item_departing, cause(item_departure::unloaded), from, row_id) == 1;
		}
		check(each_once && recording.count(fire_point::item_departing, any, from) == held.size() &&
		          recording.count(fire_point::map_left, cause(map_change_reason::logout), from) == 1 &&
		          notes[from].point == fire_point::map_left,
		      "item fire points: a logout leaves the map first, then every held row departs unloaded once");
		return check.ok();
	}

	bool world_runtime::self_test_spawn_kinds(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr int fresh_spawn_id = self_test_ids::groundwork_b_armor_id;
		constexpr int respawn_spawn_id = self_test_ids::groundwork_b_potion_id;
		constexpr int spot_offset = 2;
		constexpr std::uint32_t caster_id = 396;
		constexpr std::int64_t caster_character = 3961;
		constexpr std::uint32_t stranger_id = 397;
		constexpr std::int64_t stranger_character = 3971;
		constexpr std::uint32_t resumed_ucid = creature_ucid_base + 39'601;
		constexpr std::uint32_t placed_ucid = creature_ucid_base + 39'602;
		constexpr int saved_hp = 10;
		constexpr double now = 20.0;
		const auto cause = [](spawn_kind kind) { return static_cast<int>(kind); };

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* tmpl = rig.loaded ? rig.creatures.template_of(slime_id) : nullptr;
		check(rig.loaded && field.has_value() && tmpl != nullptr,
		      "spawn kinds: the catalogs load, a map has clear ground and the slime exists");
		if (!rig.loaded || !field.has_value() || tmpl == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		// The rig's default 50% modifier chance made kills random: an absorbing modifier can leave the prey alive
		sim.m_scripts.set_modifier_chance_percent(0);
		const game::tile_coord centre = field->centre;
		const game::map_data* map = maps.map_of(field->identity.id);
		creature_spawn_def fresh_spawn;
		fresh_spawn.id = fresh_spawn_id;
		fresh_spawn.creature_id = slime_id;
		fresh_spawn.map_id = field->identity.id;
		fresh_spawn.point_x = centre.x;
		fresh_spawn.point_y = centre.y;
		creature_spawn_def respawn_spawn = fresh_spawn;
		respawn_spawn.id = respawn_spawn_id;
		respawn_spawn.point_x = centre.x + spot_offset;
		random_spawn_rule rule;
		rule.map_id = field->identity.id;
		fire_point_recording recording;
		const std::vector<fire_point_note>& notes = recording.notes;
		// A fresh path passes both points once, with its kind, for the one creature it made.
		const auto rolled_then_spawned = [&](std::size_t from, spawn_kind kind)
		{
			return notes.size() == from + 2 && notes[from].point == fire_point::creature_rolled &&
			       notes[from + 1].point == fire_point::creature_spawned && notes[from].cause == cause(kind) &&
			       notes[from + 1].cause == cause(kind) && notes[from].subject == notes[from + 1].subject;
		};

		std::size_t from = notes.size();
		write_unit rows;
		const std::size_t topped = sim.top_up_spawn(fresh_spawn, *map, rows, now);
		check(topped == 1 && rows.ops.size() == 1 && rolled_then_spawned(from, spawn_kind::boot_fresh),
		      "spawn kinds: the boot top-up rolls and spawns as boot_fresh");

		from = notes.size();
		const npc* respawned = sim.spawn_one(respawn_spawn, *map);
		check(respawned != nullptr && rolled_then_spawned(from, spawn_kind::respawn),
		      "spawn kinds: a respawn rolls and spawns as respawn");

		from = notes.size();
		const std::uint32_t random_id =
			sim.add_random_creature(rule, *tmpl, game::tile_coord{centre.x - spot_offset, centre.y}, now);
		check(sim.find_npc(random_id) != nullptr && rolled_then_spawned(from, spawn_kind::random),
		      "spawn kinds: a random spawn rolls and spawns as random");

		from = notes.size();
		saved_creature saved;
		saved.ucid = resumed_ucid;
		saved.max_hp = saved_hp;
		saved.current_hp = saved_hp;
		saved.tile = game::tile_coord{centre.x, centre.y + spot_offset};
		static_cast<void>(sim.resume_creature(saved, fresh_spawn, *tmpl, saved.tile, now));
		check(notes.size() == from + 1 && notes[from].point == fire_point::creature_spawned &&
		          notes[from].cause == cause(spawn_kind::resumed) && notes[from].subject == resumed_ucid,
		      "spawn kinds: a resumed creature is not rolled and spawns as resumed");

		sim.m_clients.reserve(2);
		client_session& caster = sim.self_test_enter_player(caster_id, caster_character, field->identity, centre.x,
		                                                    centre.y - spot_offset);
		spell_outcome_def summon;
		summon.kind = static_cast<int>(game::outcome_kind::summon);
		summon.creature_id = slime_id;
		std::string note;
		from = notes.size();
		const npc* conjured = sim.summon_creature(caster, summon, field->identity.id, now, note);
		check(conjured != nullptr && rolled_then_spawned(from, spawn_kind::summon),
		      "spawn kinds: a summon rolls and spawns as summon");

		// HB-0431: a summon pays no experience to anyone, its summoner or another player.
		const auto kill_by = [&](client_session& killer, std::uint32_t victim_id)
		{
			npc* victim = sim.find_npc(victim_id);
			if (victim != nullptr)
			{
				static_cast<void>(sim.apply_health_delta(*victim, -victim->current_hp,
				                                         health_source{&killer, killer.entity.id()}, nullptr, now,
				                                         damage_delivery::melee));
			}
			return victim != nullptr && victim->dead;
		};
		// HB-0430: the countdown is what is left of the lifetime, and nothing once it has run out.
		constexpr double later = 60.0;
		check(conjured != nullptr && summon_remaining_ms(*conjured, now) ==
		                                 static_cast<std::uint32_t>(
		                                     (conjured->expires_at_seconds - now) *
		                                     hb::shared::units::milliseconds_per_second) &&
		          summon_remaining_ms(*conjured, now + later) < summon_remaining_ms(*conjured, now) &&
		          summon_remaining_ms(*conjured, conjured->expires_at_seconds + later) == 0,
		      "summon countdown: remaining ms counts down from the lifetime and clamps at 0");
		const std::uint64_t caster_before = caster.experience;
		const bool owner_killed = conjured != nullptr && kill_by(caster, conjured->entity.id());
		check(owner_killed && caster.experience == caster_before,
		      "summon experience: its own summoner kills it and gains nothing");
		client_session& stranger = sim.self_test_enter_player(stranger_id, stranger_character, field->identity,
		                                                      centre.x + spot_offset, centre.y - spot_offset);
		const npc* second = sim.summon_creature(caster, summon, field->identity.id, now, note);
		const std::uint64_t stranger_before = stranger.experience;
		const bool stranger_killed = second != nullptr && kill_by(stranger, second->entity.id());
		check(stranger_killed && stranger.experience == stranger_before,
		      "summon experience: another player kills it and gains nothing");

		// HB-0431: a summon's kill is its summoner's, in full: the summoner is paid as for their own blow, the
		// stranger who owns no summon is not.
		constexpr int prey_offset = 3; // clear of the tiles above
		const std::uint32_t prey_a = sim.add_random_creature(
			rule, *tmpl, game::tile_coord{centre.x + prey_offset, centre.y + prey_offset}, now);
		const std::uint32_t prey_b = sim.add_random_creature(
			rule, *tmpl, game::tile_coord{centre.x - prey_offset, centre.y + prey_offset}, now);
		const npc* conjured_pet = sim.summon_creature(caster, summon, field->identity.id, now, note);
		const std::uint32_t pet_id = conjured_pet != nullptr ? conjured_pet->entity.id() : 0;
		// by id: every creature added below can move the list the pointer points into
		const auto pet_now = [&sim, pet_id]() { return sim.find_npc(pet_id); };
		const std::uint64_t paid_before = caster.experience;
		bool pet_killed = false;
		if (npc* prey = sim.find_npc(prey_a); prey != nullptr && pet_now() != nullptr)
		{
			static_cast<void>(sim.apply_health_delta(*prey, -prey->current_hp, sim.struck_by(*pet_now()), nullptr, now,
			                                         damage_delivery::melee));
			pet_killed = prey->dead;
		}
		const std::uint64_t summoner_gain = caster.experience - paid_before;
		const std::uint64_t own_before = caster.experience;
		const bool own_killed = kill_by(caster, prey_b);
		const std::uint64_t own_gain = caster.experience - own_before;
		check(pet_killed && own_killed && own_gain > 0 && summoner_gain > 0,
		      "summon kills: a summon's kill pays its summoner experience, as their own blow does");

		// HB-0431: a summon killing an innocent PLAYER is the summoner's murder, so a summon cannot dodge the PK rules.
		caster.entity.set_faction(game::faction::aresden); // travelers cannot murder or be murdered: same faction does
		stranger.entity.set_faction(game::faction::aresden);
		// A summon's miss or block marks its summoner as the aggressor of record; a dead summoner is not present.
		const auto marked_by_caster = [&stranger, &caster]()
		{
			return std::ranges::any_of(stranger.aggressors, [&caster](const aggression_mark& mark)
			                           { return mark.aggressor_id == caster.entity.id(); });
		};
		stranger.aggressors.clear();
		constexpr double mark_window_seconds = 30.0; // a window long enough that a recorded mark is still live
		sim.m_combat.criminal.mutual_combat_window_seconds = mark_window_seconds;
		if (pet_now() != nullptr)
		{
			caster.dead = true;
			sim.note_blow_unharmed(&stranger, nullptr, sim.struck_by(*pet_now()), blow_result::dodged, now);
			const bool dead_marks = marked_by_caster();
			const std::uint64_t dead_before = caster.experience;
			const std::uint32_t prey_c = sim.add_random_creature(
				rule, *tmpl, game::tile_coord{centre.x, centre.y + prey_offset}, now);
			if (npc* prey = sim.find_npc(prey_c); prey != nullptr)
			{
				static_cast<void>(sim.apply_health_delta(*prey, -prey->current_hp, sim.struck_by(*pet_now()), nullptr, now,
				                                         damage_delivery::melee));
			}
			const bool dead_paid = caster.experience != dead_before;
			caster.dead = false;
			check(!dead_marks && !dead_paid,
			      "summon kills: a dead summoner is not present - no aggressor mark, no experience");
			sim.note_blow_unharmed(&stranger, nullptr, sim.struck_by(*pet_now()), blow_result::blocked, now);
			check(marked_by_caster(), "summon kills: a summon's blocked or missed blow marks its summoner as the aggressor");
		}
		const int criminal_before = caster.entity.get_criminal_count();
		bool stranger_slain = false;
		if (pet_now() != nullptr)
		{
			static_cast<void>(sim.apply_health_delta(stranger, -stranger.current_hp, sim.struck_by(*pet_now()), nullptr, now,
			                                         damage_delivery::melee));
			stranger_slain = stranger.dead;
		}
		check(stranger_slain && caster.entity.get_criminal_count() > criminal_before,
		      "summon kills: a summon killing an innocent player brands its summoner as the murderer");

		from = notes.size();
		static_cast<void>(sim.add_npc(self_test_creature(placed_ucid, field->identity.id, centre.x - spot_offset,
		                                                 centre.y - spot_offset),
		                              now));
		check(notes.size() == from + 1 && notes[from].cause == cause(spawn_kind::placed),
		      "spawn kinds: a creature put in by hand reports placed, which no world path passes");
		return check.ok();
	}

	bool world_runtime::self_test_map_creature_limit(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 4;
		constexpr int slime_id = 1;
		constexpr int spawner_id = self_test_ids::groundwork_b_heal_effect_id;
		constexpr int spawner_cap = 50;
		constexpr int spot_offset = 2;
		constexpr std::uint32_t caster_id = 416;
		constexpr std::int64_t caster_character = 4161;
		constexpr std::int64_t row_less_map = self_test_ids::groundwork_b_row_less_map;
		constexpr int followers_wanted = 4;
		constexpr int places_given = 3;
		constexpr int two_places = 2;
		constexpr double now = 20.0;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* tmpl = rig.loaded ? rig.creatures.template_of(slime_id) : nullptr;
		check(rig.loaded && field.has_value() && tmpl != nullptr,
		      "map creature limit: the catalogs load, a map has clear ground and the slime exists");
		if (!rig.loaded || !field.has_value() || tmpl == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const std::int64_t map_id = field->identity.id;
		const game::tile_coord centre = field->centre;
		const game::map_data* map = maps.map_of(map_id);
		sim.m_now_seconds = now;
		sim.m_clients.reserve(1);
		client_session& caster = sim.self_test_enter_player(caster_id, caster_character, field->identity, centre.x,
		                                                    centre.y - spot_offset);
		creature_spawn_def spawner;
		spawner.id = spawner_id;
		spawner.creature_id = slime_id;
		spawner.map_id = map_id;
		spawner.point_x = centre.x;
		spawner.point_y = centre.y;
		spawner.spawn_limit = spawner_cap;
		random_spawn_rule rule;
		rule.map_id = map_id;
		rule.spawn_limit = spawner_cap;
		rule.min_player_distance_tiles = 0;
		rule.members.push_back({slime_id, 1, followers_wanted, followers_wanted});
		spell_definition conjure;
		spell_outcome_def& summon = conjure.outcomes.emplace_back();
		summon.kind = static_cast<int>(game::outcome_kind::summon);
		summon.creature_id = slime_id;
		std::string note;
		// Lays the newest living non-summon creature of the map dead; false when none is left.
		const auto kill_newest = [&sim, map_id]()
		{
			for (std::size_t index = sim.m_npcs.size(); index > 0; --index)
			{
				npc& candidate = sim.m_npcs[index - 1];
				if (candidate.map_id == map_id && !candidate.dead && !candidate.is_summon())
				{
					sim.kill_creature(candidate, now);
					return true;
				}
			}
			return false;
		};

		// 1. THE DEFAULT: a map with no row takes the named 1000; a row replaces it.
		check(default_map_creature_limit == 1000 &&
		          rig.creatures.creature_limit_of(row_less_map) == default_map_creature_limit,
		      "map creature limit: a map with no row takes the default of 1000");
		rig.creatures.self_test_define_map_limit(row_less_map, spawner_cap);
		check(rig.creatures.creature_limit_of(row_less_map) == spawner_cap,
		      "map creature limit: a map's own row replaces the default");

		// 2. THE COUNT: every kind adds one, a death takes it off once, reaping the corpse takes nothing more.
		const int baseline = sim.creatures_on(map_id);
		// Ucids are taken at once: every add may move the roster, and a pointer into it with it.
		const npc* fixed_one = sim.spawn_one(spawner, *map);
		const std::uint32_t fixed_ucid = fixed_one != nullptr ? fixed_one->entity.id() : 0;
		const std::uint32_t random_id =
			sim.add_random_creature(rule, *tmpl, game::tile_coord{centre.x - spot_offset, centre.y}, now);
		const npc* summoned = sim.summon_creature(caster, summon, map_id, now, note);
		check(fixed_one != nullptr && sim.find_npc(random_id) != nullptr && summoned != nullptr &&
		          sim.creatures_on(map_id) == baseline + places_given,
		      "map creature limit: a fixed, a random and a summoned creature each add one to the map's count");
		const std::uint32_t summoned_ucid = summoned != nullptr ? summoned->entity.id() : 0;
		if (npc* conjured = sim.find_npc(summoned_ucid))
		{
			sim.dismiss_summon(*conjured, scripts::despawn_reason::summon_expired, now);
		}
		check(sim.creatures_on(map_id) == baseline + two_places, "map creature limit: a dismissed summon frees its place");
		if (npc* placed = sim.find_npc(fixed_ucid))
		{
			sim.kill_creature(*placed, now);
		}
		sim.reap_dead_creatures(now + sim.m_combat.corpse_linger_seconds + 1.0);
		check(sim.creatures_on(map_id) == baseline + 1,
		      "map creature limit: a kill frees its place once, and reaping the corpse changes nothing");
		if (npc* placed = sim.find_npc(random_id))
		{
			sim.kill_creature(*placed, now);
		}
		check(sim.creatures_on(map_id) == baseline && sim.random_alive_on(map_id) == 0,
		      "map creature limit: back to the baseline, the random count its own");

		// 3. BELOW THE LIMIT everything proceeds; a group wanting 5 with one place left brings only its lead.
		rig.creatures.self_test_define_map_limit(map_id, baseline + places_given);
		check(sim.map_room(map_id) == places_given && !sim.summon_map_full(caster, conjure),
		      "map creature limit: below the limit the map has room and a summon is not refused");
		check(sim.spawn_one(spawner, *map) != nullptr && sim.spawn_one(spawner, *map) != nullptr &&
		          sim.map_room(map_id) == 1,
		      "map creature limit: below the limit a fixed respawn proceeds");
		check(sim.spawn_random_group(rule, *map, now).size() == 1 && sim.map_room(map_id) == 0,
		      "map creature limit: below the limit a random group starts, its followers trimmed to the room");

		// 4. AT THE LIMIT: a fixed respawn, a random group and a summon are all refused.
		const std::size_t roster_full = sim.m_npcs.size();
		check(sim.spawn_one(spawner, *map) == nullptr, "map creature limit: at the limit a fixed respawn is refused");
		sim.m_spawn_respawn_time.erase(spawner_id);
		sim.respawn_spawn(spawner, now, true);
		check(!sim.m_spawn_respawn_time.contains(spawner_id),
		      "map creature limit: at the limit the fixed respawn countdown does not run");
		check(sim.spawn_random_group(rule, *map, now).empty(),
		      "map creature limit: at the limit a random group is not started");
		check(sim.summon_map_full(caster, conjure),
		      "map creature limit: at the limit the summon cast is refused at the release");
		note.clear();
		check(sim.summon_creature(caster, summon, map_id, now, note) == nullptr && !note.empty(),
		      "map creature limit: at the limit the summon itself is refused with a note");
		check(sim.m_npcs.size() == roster_full, "map creature limit: every refusal left the roster untouched");

		// 5. PLACES FREE and each path proceeds again, a group trimmed to what is free.
		check(kill_newest() && kill_newest() && sim.map_room(map_id) == two_places,
		      "map creature limit: two deaths free two places");
		check(sim.spawn_random_group(rule, *map, now).size() == static_cast<std::size_t>(two_places) &&
		          sim.map_room(map_id) == 0,
		      "map creature limit: a group wanting 5 with 2 places brings the lead and 1 follower");
		check(kill_newest() && sim.map_room(map_id) == 1 && !sim.summon_map_full(caster, conjure) &&
		          sim.summon_creature(caster, summon, map_id, now, note) != nullptr && sim.map_room(map_id) == 0,
		      "map creature limit: one place freed lets a summon in, and the map is full again");
		sim.m_spawn_respawn_time.erase(spawner_id);
		check(kill_newest(), "map creature limit: a creature dies on the full map");
		sim.respawn_spawn(spawner, now, true);
		check(sim.m_spawn_respawn_time.contains(spawner_id),
		      "map creature limit: with a place free the fixed respawn countdown runs again");
		return check.ok();
	}

	bool world_runtime::self_test_creature_mana_regen(hb::shared::db::database& world, map_service& maps)
	{
		hb::shared::util::self_test_checks check;

		constexpr creature_tuning seeded{};
		constexpr int field_half = 3;
		constexpr int slime_id = 1;
		constexpr int max_mp = 1000;
		constexpr int near_full = 995;
		constexpr int small_pool = 10;
		constexpr int whole_percent = 100;
		constexpr std::uint32_t first_ucid = creature_ucid_base + 39'700;
		constexpr std::uint32_t ticked_ucid = creature_ucid_base + 39'999;
		constexpr int creatures_rolled = 200;
		constexpr double start = 1000.0;
		constexpr double step = 0.0625;           // exact in binary, so the grid never drifts
		constexpr double walk_seconds = 60.0;
		constexpr double awake_before_sleep = 2.0;
		constexpr double asleep_seconds = 100.0;
		constexpr double tick_seconds = 0.05;     // one sim tick, for the real-loop check
		constexpr double ticked_sleep_seconds = 30.0;
		constexpr double ticked_awake_seconds = 30.0;
		constexpr double tolerance = 1e-9;
		constexpr double fixed_seconds = 7.0;
		constexpr int fixed_percent = 3;
		constexpr std::int64_t no_map = 0;
		constexpr int least = max_mp * seeded.mana_regen_min_percent / whole_percent;
		constexpr int most = max_mp * seeded.mana_regen_max_percent / whole_percent;

		// THE AMOUNT, pure: the percent of max, floored, at least 1, nothing at 0 percent or 0 max.
		check(mana_regen_amount(max_mp, seeded.mana_regen_min_percent) == least &&
		          mana_regen_amount(max_mp, seeded.mana_regen_max_percent) == most &&
		          mana_regen_amount(small_pool, seeded.mana_regen_min_percent) == 1 && mana_regen_amount(max_mp, 0) == 0 &&
		          mana_regen_amount(0, seeded.mana_regen_max_percent) == 0,
		      "creature mana: a regen is its percent of max MP, floored, at least 1, and nothing at 0% or 0 max");

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const creature_template* tmpl = rig.loaded ? rig.creatures.template_of(slime_id) : nullptr;
		check(rig.loaded && field.has_value() && tmpl != nullptr,
		      "creature mana: the catalogs load, a map has clear ground and the slime exists");
		if (!rig.loaded || !field.has_value() || tmpl == nullptr)
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const auto caster = [&](std::uint32_t ucid, int current)
		{
			npc subject = self_test_creature(ucid, no_map, 0, 0);
			subject.max_mp = max_mp;
			subject.current_mp = current;
			return subject;
		};
		// Steps a creature on the grid for `seconds` from `from`: when each regen landed and what it gave.
		std::vector<double> landed_at;
		std::vector<int> gave;
		const auto walk = [&](npc& subject, double from, double seconds)
		{
			landed_at.clear();
			gave.clear();
			const int steps = static_cast<int>(seconds / step);
			for (int index = 0; index <= steps; ++index)
			{
				const double at = from + index * step;
				const int before = subject.current_mp;
				sim.step_creature_regen(subject, at);
				if (subject.current_mp != before)
				{
					landed_at.push_back(at);
					gave.push_back(subject.current_mp - before);
				}
			}
		};

		// 1. THE INTERVAL: rolled once per creature, inside the range, its next regen staggered from its spawn.
		bool inside = true;
		double shortest = seeded.mana_regen_max_seconds;
		double longest = seeded.mana_regen_min_seconds;
		for (int index = 0; index < creatures_rolled; ++index)
		{
			npc subject = caster(first_ucid + static_cast<std::uint32_t>(index), 0);
			sim.start_mana_regen_clock(subject, start);
			const double interval = subject.mana_regen_interval_seconds;
			inside = inside && interval >= seeded.mana_regen_min_seconds && interval <= seeded.mana_regen_max_seconds &&
			         std::abs(subject.next_mana_regen_seconds - (start + interval)) < tolerance;
			shortest = std::min(shortest, interval);
			longest = std::max(longest, interval);
		}
		const double spread = seeded.mana_regen_max_seconds - seeded.mana_regen_min_seconds;
		check(inside && shortest < seeded.mana_regen_min_seconds + spread / 2 &&
		          longest > seeded.mana_regen_min_seconds + spread / 2,
		      "creature mana: 200 creatures each roll an interval inside 5-10 s, spread across it, due that long after "
		      "they spawn");

		// 2. THE RHYTHM AND THE ROLL: every regen 1-5% of max, its own interval apart, the interval kept.
		npc walker = caster(first_ucid, 0);
		sim.start_mana_regen_clock(walker, start);
		const double kept = walker.mana_regen_interval_seconds;
		walk(walker, start, walk_seconds);
		bool amounts_inside = !gave.empty();
		for (const int amount : gave)
		{
			amounts_inside = amounts_inside && amount >= least && amount <= most;
		}
		bool spaced = !landed_at.empty() && landed_at.front() >= start + kept && landed_at.front() < start + kept + step;
		for (std::size_t index = 1; index < landed_at.size(); ++index)
		{
			const double gap = landed_at[index] - landed_at[index - 1];
			spaced = spaced && gap >= kept - tolerance && gap < kept + step;
		}
		check(amounts_inside && spaced && walker.mana_regen_interval_seconds == kept,
		      "creature mana: each regen restores 1-5% of max MP, one interval apart, and the interval never changes");

		// 3. THE CAP, and max MP 0.
		npc topped = caster(first_ucid, near_full);
		sim.start_mana_regen_clock(topped, start);
		walk(topped, start, walk_seconds);
		npc empty = caster(first_ucid, 0);
		empty.max_mp = 0;
		sim.start_mana_regen_clock(empty, start);
		walk(empty, start, walk_seconds);
		check(topped.current_mp == max_mp && gave.empty() && empty.current_mp == 0,
		      "creature mana: a regen stops at max MP, and a creature with max MP 0 regains nothing");

		// 4. ASLEEP: no step while asleep, and on waking the timer resumes where it stopped - nothing caught up.
		npc sleeper = caster(first_ucid, 0);
		sim.start_mana_regen_clock(sleeper, start);
		walk(sleeper, start, awake_before_sleep);
		const double remaining = sleeper.next_mana_regen_seconds - (start + awake_before_sleep);
		const double woke = start + awake_before_sleep + asleep_seconds;
		walk(sleeper, woke, remaining + step);
		check(landed_at.size() == 1 && landed_at.front() >= woke + remaining - tolerance &&
		          landed_at.front() < woke + remaining + step && sleeper.current_mp == gave.front(),
		      "creature mana: woken after 100 s asleep, its next regen comes the time it had left, once - none caught up");

		// 5. THE REAL LOOP: an asleep creature is never stepped; awake, it regains on its timer.
		npc ticked = caster(ticked_ucid, 0);
		ticked.map_id = field->identity.id;
		ticked.entity.set_tile(static_cast<std::int16_t>(field->centre.x), static_cast<std::int16_t>(field->centre.y));
		apply_creature_template(ticked, *tmpl, 0);
		npc& listed = sim.add_npc(std::move(ticked), start);
		double now = start;
		while (now < start + ticked_sleep_seconds)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		const bool slept_untouched = !listed.awake && listed.current_mp == 0;
		const double woke_at = now;
		const double left = listed.next_mana_regen_seconds - listed.mana_regen_stepped_seconds;
		sim.activate_creature(listed, now, now + ticked_awake_seconds + walk_seconds);
		sim.self_test_tick(now, tick_seconds);
		const bool none_at_wake = listed.current_mp == 0;
		while (now < woke_at + ticked_awake_seconds)
		{
			sim.self_test_tick(now, tick_seconds);
		}
		const int most_regens = static_cast<int>((ticked_awake_seconds - left) / listed.mana_regen_interval_seconds) + 1;
		check(slept_untouched && none_at_wake && listed.current_mp > 0 && listed.current_mp <= most_regens * most,
		      "creature mana: in the world loop an asleep creature regains nothing, and woken it regains on its own "
		      "timer with no burst");

		// 6. THE KEYS: a reload's range is what the next spawn rolls and the next regen restores.
		world_config fixed = build_world_config(nlohmann::json::object());
		fixed.creatures.mana_regen_min_seconds = fixed_seconds;
		fixed.creatures.mana_regen_max_seconds = fixed_seconds;
		fixed.creatures.mana_regen_min_percent = fixed_percent;
		fixed.creatures.mana_regen_max_percent = fixed_percent;
		sim.apply_config(fixed);
		npc keyed = caster(first_ucid, 0);
		sim.start_mana_regen_clock(keyed, start);
		walk(keyed, start, fixed_seconds);
		sim.apply_config(build_world_config(nlohmann::json::object()));
		check(keyed.mana_regen_interval_seconds == fixed_seconds && gave.size() == 1 &&
		          gave.front() == max_mp * fixed_percent / whole_percent,
		      "creature mana: the four creatures.mana_regen_* keys set the interval rolled and the percent restored");
		return check.ok();
	}

	bool world_runtime::self_test_map_and_world_points(hb::shared::db::database& world, map_service& maps)
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr int field_half = 3;
		constexpr std::size_t players_in_world = 2;
		constexpr std::uint32_t object_id_floor = 398;
		constexpr std::int64_t traveller_character = 3981;
		constexpr std::uint32_t bystander_id = 398;
		constexpr std::int64_t bystander_character = 3982;
		constexpr int initial_point = -1; // a teleport to -1/-1 lands on the map's initial point
		constexpr int bystander_offset = 2;
		constexpr double start = 1000.0;
		constexpr double step = 0.0625; // exact in binary
		constexpr int steps = 80;       // five seconds
		constexpr std::size_t ticks_expected = 5;
		const auto cause = [](map_change_reason reason) { return static_cast<int>(reason); };

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "map points: the catalogs load and a map has clear ground");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const std::int64_t home_map = field->identity.id;
		sim.m_clients.reserve(players_in_world);
		sim.m_next_object_id = std::max(sim.m_next_object_id, object_id_floor + 1);
		fire_point_recording recording;
		const std::vector<fire_point_note>& notes = recording.notes;
		const auto only_map_note = [&notes](std::size_t from, fire_point point, int reason, std::int64_t map_id)
		{
			return notes.size() == from + 1 && notes[from].point == point && notes[from].cause == reason &&
			       notes[from].map_id == map_id;
		};

		// LOGIN: one entered point, on the map logged into.
		client_session* entered = sim.self_test_log_in(traveller_character, field->identity, field->centre, {});
		check(entered != nullptr && only_map_note(0, fire_point::map_entered, cause(map_change_reason::login), home_map),
		      "map points: a login enters its map once, as login");
		if (entered == nullptr)
		{
			return check.ok();
		}
		client_session& traveller = *entered;

		// WARP to another map: left on the old map, then entered on the new, once each.
		std::size_t from = notes.size();
		std::int64_t away_map = 0;
		for (const map_identity& candidate : maps.loaded_maps())
		{
			if (away_map == 0 && candidate.id != home_map &&
			    sim.perform_warp(traveller, map_teleport{.dest_map_id = candidate.id,
			                                             .dest_x = initial_point,
			                                             .dest_y = initial_point}))
			{
				away_map = candidate.id;
			}
		}
		check(away_map != 0 && notes.size() == from + 2 && notes[from].point == fire_point::map_left &&
		          notes[from].cause == cause(map_change_reason::warp) && notes[from].map_id == home_map &&
		          notes[from + 1].point == fire_point::map_entered &&
		          notes[from + 1].cause == cause(map_change_reason::warp) && notes[from + 1].map_id == away_map,
		      "map points: a warp leaves the old map, then enters the new, once each, as warp");

		// A SAME-MAP WARP (a recall at home, a nudge) passes neither.
		from = notes.size();
		const bool nudged = sim.perform_warp(
			traveller, map_teleport{.dest_map_id = away_map, .dest_x = initial_point, .dest_y = initial_point});
		check(nudged && notes.size() == from, "map points: a warp on the same map passes no map point");

		// SHUTDOWN: the world point, then every entered player leaves as shutdown.
		static_cast<void>(sim.self_test_enter_player(bystander_id, bystander_character, field->identity,
		                                             field->centre.x + bystander_offset, field->centre.y));
		from = notes.size();
		sim.announce_shutdown();
		check(notes.size() == from + 1 + players_in_world && notes[from].point == fire_point::shutdown &&
		          recording.count(fire_point::map_left, cause(map_change_reason::shutdown), from) == players_in_world,
		      "map points: a clean shutdown passes its point, then every entered player leaves as shutdown");

		// LOGOUT: each closed session leaves its map once, as logout.
		from = notes.size();
		sim.service_clients(monotonic_seconds());
		check(sim.m_clients.empty() &&
		          recording.count(fire_point::map_left, cause(map_change_reason::logout), from) == players_in_world &&
		          recording.count(fire_point::map_left, fire_point_recording::any_cause, from) == players_in_world,
		      "map points: each disconnect leaves its map once, as logout");

		// THE GLOBAL CADENCE: once a second, never at the tick's 20 Hz.
		from = notes.size();
		for (int index = 0; index < steps; ++index)
		{
			sim.step_world_second(start + index * step);
		}
		check(recording.count(fire_point::world_second, fire_point_recording::any_cause, from) == ticks_expected,
		      "map points: world_every_second fires once a second over five seconds of 16 Hz steps");
		return check.ok();
	}

} // namespace hb::server

#endif
