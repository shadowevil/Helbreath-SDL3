#include "world_runtime.h"

#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/game/item.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// HB-0885: whole-item ids, provenance, the hand-off's compare-and-swap, the dupe verdict and its quarantine. A
// memory_row_store stands in for the database: each queued unit lands on it whole, or not at all when a guarded
// statement meets no row, as the worker's transaction would. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_provenance(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		using hb::shared::db::schema_kind;
		using hb::shared::db::value;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::size_t sessions = 4;
		constexpr std::int64_t alice_character = 9851;
		constexpr std::int64_t bob_character = 9852;
		constexpr std::int64_t gm_character = 9853;
		constexpr std::int64_t deleted_character = 9859; // no characters row: a holder deleted since
		constexpr std::int64_t alice_account = 851;
		constexpr std::int64_t bob_account = 852;
		constexpr std::int64_t gm_account = 853;
		constexpr std::int64_t gm_log_id = 88530; // the GM command's chat_command_log id
		constexpr std::int64_t guid_floor = 885000;
		constexpr std::int64_t buyback_floor = 88500;
		constexpr std::int64_t quarantine_floor = 8850;
		constexpr std::int64_t flag_floor = 8860;
		constexpr int sword_id = 990851;   // whole equipment (a one-handed weapon)
		constexpr int trinket_id = 990852; // whole, not equipment
		constexpr int sword_value = 100;
		constexpr int sword_durability = 100;
		constexpr int shop_id = 98851;
		constexpr std::uint32_t keeper_guid = creature_guid_base + 98851;
		constexpr std::uint64_t sword_guid = 885101;
		constexpr std::uint64_t trinket_guid = 885102;
		constexpr std::uint64_t gold_guid = 885103;
		constexpr std::uint64_t dupe_guid = 885104;
		constexpr std::uint64_t orphan_guid = 885105;
		constexpr std::uint64_t unrecorded_guid = 885106;
		constexpr std::uint64_t contested_guid = 885107; // an id the ground also holds
		constexpr std::int64_t injected_buyback_id = 88599;
		constexpr std::int64_t injected_ground_id = 0x30FF0001;
		constexpr std::uint32_t gold_carried = 10000;
		constexpr int gem_id = 990853; // whole, not equipment, never held at the start
		constexpr int split_units = 3;  // a legacy whole row of this many units
		constexpr int split_sale_value = 31; // not a multiple of split_units: the rounding stays on one row
		constexpr std::uint64_t split_guid = 885108;
		constexpr std::uint64_t pool_split_uid = 885109;
		constexpr std::uint64_t sell_guid = 885110;
		constexpr std::uint64_t buyback_guid = 885111;
		constexpr std::uint64_t frozen_gem_guid = 885112;
		constexpr std::uint64_t pool_evict_uid = 885113; // and the next two
		constexpr std::uint64_t twin_uid = 885117;
		constexpr std::int64_t pool_split_id = 88590;
		constexpr std::int64_t pool_evict_id = 88580; // and the next two
		constexpr std::int64_t carol_character = 9854; // sells, then leaves before the refusal
		constexpr std::int64_t carol_account = 854;
		constexpr std::uint64_t carol_gold_guid = 885118;
		constexpr std::uint64_t carol_sword_guid = 885119;
		constexpr std::uint64_t escrow_sword_guid = 885120;
		constexpr std::uint64_t settled_sword_guid = 885121;
		constexpr std::uint32_t carol_gold = 500;
		constexpr std::uint64_t refill_gold_guid = 885122;
		constexpr std::uint64_t adopted_guid = 885123;      // a row of a type a refused boot left unrecorded
		constexpr std::uint64_t forged_units_guid = 885124; // a recorded whole row whose quantity was raised
		constexpr std::uint64_t turned_guid = 885125;       // a stack of a type made whole at a boot
		constexpr std::int64_t legacy_pool_id = 88591;      // a whole pool row sold before ids were kept

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		check(rig.loaded && field.has_value() && gold_def != nullptr, "provenance: the catalogs load, a map is clear, gold exists");
		if (!rig.loaded || !field.has_value() || gold_def == nullptr)
		{
			return check.ok();
		}
		item_definition sword;
		sword.id = sword_id;
		sword.item_name = "provenance_test_sword";
		sword.item_type = static_cast<int>(game::item_type::weapon);
		sword.equip_position = static_cast<int>(game::equip_position::right_hand);
		sword.is_equippable = true;
		sword.value = sword_value;
		sword.max_durability = sword_durability;
		rig.items.self_test_define(sword);
		item_definition trinket;
		trinket.id = trinket_id;
		trinket.item_name = "provenance_test_trinket";
		trinket.item_type = static_cast<int>(game::item_type::resource);
		rig.items.self_test_define(trinket);
		item_definition gem;
		gem.id = gem_id;
		gem.item_name = "provenance_test_gem";
		gem.item_type = static_cast<int>(game::item_type::resource);
		rig.items.self_test_define(gem);
		shop_definition shop;
		shop.id = shop_id;
		shop.internal_name = "provenance_test_shop";
		shop_item ware;
		ware.id = shop_id;
		ware.shop_id = shop_id;
		ware.item_id = sword_id;
		ware.gold_price = sword_value;
		rig.shops.self_test_add_listing(shop, {ware});

		world_runtime& sim = *rig.sim;
		check(sim.m_item_guids.seed(guid_floor) && sim.m_buyback_ids.seed(buyback_floor) &&
		          sim.m_quarantine_ids.seed(quarantine_floor) && sim.m_flag_event_ids.seed(flag_floor),
		      "provenance: id sequences seeded");
		check(is_whole(sword, false) && is_whole(trinket, false) && !is_whole(*gold_def, false) && is_whole(*gold_def, true),
		      "provenance: max_stack 1 or an affix is whole; a stack is not");
		sim.m_clients.reserve(sessions);
		const auto enter = [&](std::int64_t character, std::int64_t account, std::string name, int dx) -> client_session&
		{
			client_session& session = sim.self_test_enter_player(static_cast<std::uint32_t>(character), character,
			                                                     field->identity, field->centre.x + dx, field->centre.y);
			session.account_id = account;
			session.name = std::move(name);
			session.entity.set_faction(game::faction::aresden);
			return session;
		};
		client_session& alice = enter(alice_character, alice_account, "Alice", 0);
		client_session& bob = enter(bob_character, bob_account, "Bob", 1);
		static_cast<void>(enter(gm_character, gm_account, "Gamemaster", -1));
		const auto hold = [](client_session& who, std::uint64_t guid, const item_definition& def, std::uint32_t quantity)
		{
			net::inventory_item row;
			row.guid = guid;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = quantity;
			row.location = location_inventory;
			row.max_durability = static_cast<std::uint16_t>(def.max_durability);
			row.current_durability = row.max_durability;
			who.inventory.push_back(row);
		};
		const auto holds = [](const client_session& who, std::uint64_t guid)
		{ return std::ranges::any_of(who.inventory, [guid](const net::inventory_item& row) { return row.guid == guid; }); };

		// --- the database: the two characters, and each held whole item's row and provenance ---
		memory_row_store store;
		const auto put = [&store](schema_kind schema, std::string_view table, hb::shared::db::fields values,
		                          std::string_view key)
		{
			const value id = values.at(std::string(key));
			store.apply(write_op{write_kind::insert, schema, std::string(table), std::move(values), {{std::string(key), id}}});
		};
		const auto bag_row = [&put](std::uint64_t guid, int item_id, std::int64_t account, std::int64_t character)
		{
			put(schema_kind::player, player_items_table,
			    {{"guid", static_cast<std::int64_t>(guid)}, {"account_id", account}, {"character_id", character},
			     {"item_id", static_cast<std::int64_t>(item_id)}, {"color_id", std::int64_t{0}}, {"affix_id", nullptr},
			     {"quantity", std::int64_t{1}}, {"current_durability", nullptr}, {"usage_count", std::int64_t{0}},
			     {"is_soulbound", std::int64_t{0}}, {"location", std::int64_t{0}}, {"worn_slot", std::int64_t{0}},
			     {"mail_letter_id", nullptr}, {"obtained_when", std::int64_t{1}}},
			    "guid");
		};
		const auto provenance_row = [&put](std::uint64_t guid, int item_id, item_holder holder,
		                                   std::optional<std::int64_t> toucher)
		{
			put(schema_kind::player, item_provenance_table,
			    {{"item_uid", static_cast<std::int64_t>(guid)}, {"item_id", static_cast<std::int64_t>(item_id)},
			     {"holder_kind", static_cast<std::int64_t>(holder)},
			     {"last_touched_by_character_id", toucher.has_value() ? value{*toucher} : value{nullptr}}},
			    "item_uid");
		};
		put(schema_kind::player, "characters", {{"id", alice_character}, {"account_id", alice_account}}, "id");
		put(schema_kind::player, "characters", {{"id", bob_character}, {"account_id", bob_account}}, "id");
		bag_row(sword_guid, sword_id, alice_account, alice_character);
		provenance_row(sword_guid, sword_id, item_holder::player_items, std::nullopt);
		// A unit lands on the store whole, or not at all when a guarded statement meets no row.
		const auto land = [&store](const write_unit& unit)
		{
			memory_row_store probe = store;
			for (const write_op& op : unit.ops)
			{
				const write_op plain = unshaped(op);
				if (plain.must_match && probe.matching(plain) == 0)
				{
					return false;
				}
				probe.apply(plain);
			}
			store = std::move(probe);
			return true;
		};
		const auto last_unit = [&rig](std::string_view label) -> std::optional<write_unit>
		{
			std::optional<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found = std::move(unit);
				}
			}
			return found;
		};
		const auto count_units = [&rig](std::string_view label)
		{
			const std::vector<write_unit> all = rig.writer.self_test_outgoing_units();
			return std::ranges::count_if(all, [label](const write_unit& unit) { return unit.label == label; });
		};
		const auto stored = [&store](schema_kind schema, std::string_view table, std::string_view column,
		                             std::int64_t key, std::string_view wanted) -> std::optional<value>
		{
			const std::optional<hb::shared::db::row_set> rows =
				store.select(schema, std::string(table), {std::string(wanted)}, {{std::string(column), key}});
			if (!rows.has_value() || rows->empty())
			{
				return std::nullopt;
			}
			return (*rows)[0].cell(0);
		};
		const auto holder_of = [&stored](std::uint64_t guid)
		{
			const std::optional<value> cell = stored(schema_kind::player, item_provenance_table, item_uid_column,
			                                         static_cast<std::int64_t>(guid), holder_kind_column);
			return cell.has_value() && std::holds_alternative<std::int64_t>(*cell) ? std::get<std::int64_t>(*cell)
			                                                                         : std::int64_t{0};
		};
		const auto toucher_of = [&stored](std::uint64_t guid)
		{
			const std::optional<value> cell = stored(schema_kind::player, item_provenance_table, item_uid_column,
			                                         static_cast<std::int64_t>(guid), "last_touched_by_character_id");
			return cell.has_value() && std::holds_alternative<std::int64_t>(*cell) ? std::get<std::int64_t>(*cell)
			                                                                         : std::int64_t{0};
		};
		const auto count_rows = [&store](schema_kind schema, std::string_view table, hb::shared::db::where condition)
		{
			const std::optional<hb::shared::db::row_set> rows = store.select(schema, std::string(table), {"item_uid"}, condition);
			return rows.has_value() ? rows->size() : std::size_t{0};
		};

		// --- 1. drop, then pickup by another: the id survives, provenance moves by compare-and-swap ---
		hold(alice, sword_guid, sword, 1);
		sim.handle_drop(alice, net::drop_item_request{.guid = sword_guid, .quantity = 0});
		const auto on_ground = std::ranges::find_if(sim.m_ground_items, [](const ground_item& item)
		                                            { return item.item_uid == static_cast<std::int64_t>(sword_guid); });
		const std::optional<write_unit> drop = last_unit(unit_drop);
		check(on_ground != sim.m_ground_items.end() && !holds(alice, sword_guid) &&
		          sim.m_ground_item_uids.contains(static_cast<std::int64_t>(sword_guid)) && drop.has_value() && land(*drop) &&
		          holder_of(sword_guid) == static_cast<std::int64_t>(item_holder::ground_items) &&
		          toucher_of(sword_guid) == alice_character,
		      "provenance drop: the ground row keeps the guid as item_uid; provenance 1 -> 2, last touched by the dropper");
		std::string detail;
		const bool picked = on_ground != sim.m_ground_items.end() &&
		                    sim.take_top_ground_item(bob, alice.map_id, on_ground->x, on_ground->y, false, detail);
		const std::optional<write_unit> pickup = last_unit(unit_pickup);
		check(picked && holds(bob, sword_guid) && !sim.m_ground_item_uids.contains(static_cast<std::int64_t>(sword_guid)) &&
		          pickup.has_value() && land(*pickup) &&
		          holder_of(sword_guid) == static_cast<std::int64_t>(item_holder::player_items) &&
		          toucher_of(sword_guid) == bob_character &&
		          stored(schema_kind::player, player_items_table, "guid", static_cast<std::int64_t>(sword_guid),
		                 "character_id") == std::optional<value>{bob_character},
		      "provenance pickup: the same guid comes back into the taker's bag; provenance 2 -> 1, touched by the taker");

		// --- 2. sell, then buy back: the pool row carries the id and the buy-back returns it ---
		static_cast<void>(sim.add_npc(self_test_creature(keeper_guid, field->identity.id, bob.entity.tile_x() + 1,
		                                                 bob.entity.tile_y()),
		                              0.0));
		bob.talk_npc_guid = keeper_guid;
		bob.shop_id = static_cast<std::uint32_t>(shop_id);
		hold(bob, gold_guid, *gold_def, gold_carried);
		net::shop_sell_request sell;
		sell.npc_guid = keeper_guid;
		sell.guid = sword_guid;
		sell.quantity = 1;
		sim.handle_shop_sell(bob, sell);
		const auto pooled = std::ranges::find_if(bob.buyback_pool, [](const buyback_pool_row& row)
		                                         { return row.item_uid == static_cast<std::int64_t>(sword_guid); });
		const std::optional<write_unit> sale = last_unit(unit_shop_sell);
		check(pooled != bob.buyback_pool.end() && !holds(bob, sword_guid) && sale.has_value() && land(*sale) &&
		          holder_of(sword_guid) == static_cast<std::int64_t>(item_holder::buyback_history) &&
		          count_rows(schema_kind::gamedata, buyback_history_table, {{"item_uid", static_cast<std::int64_t>(sword_guid)}}) == 1,
		      "provenance sale: the buy-back row carries the guid; provenance 1 -> 3, in the sale's unit");
		net::shop_buyback_request back;
		back.npc_guid = keeper_guid;
		back.buyback_id = pooled != bob.buyback_pool.end() ? static_cast<std::uint64_t>(pooled->id) : 0;
		sim.handle_shop_buyback(bob, back);
		const std::optional<write_unit> bought_back = last_unit(unit_shop_buyback);
		check(holds(bob, sword_guid) && bought_back.has_value() && land(*bought_back) &&
		          holder_of(sword_guid) == static_cast<std::int64_t>(item_holder::player_items) &&
		          count_rows(schema_kind::gamedata, buyback_history_table, {{"item_uid", static_cast<std::int64_t>(sword_guid)}}) == 0,
		      "provenance buy-back: the sold copy returns under its own guid; provenance 3 -> 1, the pool row gone");

		// --- 3. a mint writes provenance: a GM grant records the GM as the maker ---
		std::vector<item_row_change> rows;
		const int granted = sim.give_item(alice_character, trinket_id, 1, false, rows, {gm_character, gm_log_id});
		const std::optional<write_unit> grant = last_unit(unit_world_control_grant);
		const bool grant_landed = grant.has_value() && land(*grant);
		const std::int64_t minted = rows.empty() ? 0 : rows.front().guid;
		check(granted == 1 && grant_landed && minted > guid_floor &&
		          holder_of(static_cast<std::uint64_t>(minted)) == static_cast<std::int64_t>(item_holder::player_items) &&
		          stored(schema_kind::player, item_provenance_table, item_uid_column, minted, "origin_kind") ==
		              std::optional<value>{static_cast<std::int64_t>(item_origin_kind::gm_command)} &&
		          stored(schema_kind::player, item_provenance_table, item_uid_column, minted, "created_by_character_id") ==
		              std::optional<value>{gm_character} &&
		          stored(schema_kind::player, item_provenance_table, item_uid_column, minted, "origin_ref") ==
		              std::optional<value>{gm_log_id},
		      "provenance mint: a GM grant writes provenance (kind 9, ref its chat_command_log id, maker the GM, holder 1) "
		      "in its own unit");

		// --- 4. an injected dupe: both copies quarantined, both holders flagged, memory cleared silently ---
		hold(bob, dupe_guid, sword, 1);
		bag_row(dupe_guid, sword_id, bob_account, bob_character);
		provenance_row(dupe_guid, sword_id, item_holder::player_items, bob_character);
		put(schema_kind::gamedata, buyback_history_table,
		    {{"id", injected_buyback_id}, {"item_uid", static_cast<std::int64_t>(dupe_guid)}, {"account_id", alice_account},
		     {"character_id", alice_character}, {"item_id", static_cast<std::int64_t>(sword_id)}, {"color_id", std::int64_t{0}},
		     {"affix_id", nullptr}, {"quantity", std::int64_t{1}}, {"current_durability", nullptr},
		     {"is_soulbound", std::int64_t{0}}, {"shop_id", static_cast<std::int64_t>(shop_id)},
		     {"sale_value", static_cast<std::int64_t>(sword_value)}},
		    "id");
		buyback_pool_row dupe_pooled;
		dupe_pooled.id = injected_buyback_id;
		dupe_pooled.shop_id = shop_id;
		dupe_pooled.item_id = sword_id;
		dupe_pooled.item_uid = static_cast<std::int64_t>(dupe_guid);
		alice.buyback_pool.push_back(dupe_pooled);
		const item_copies dupes = load_item_copies(store, static_cast<std::int64_t>(dupe_guid));
		const std::size_t bob_mark = bob.conn.queued_bytes().size();
		sim.m_frozen_item_uids.insert(static_cast<std::int64_t>(dupe_guid));
		sim.apply_item_verdict(static_cast<std::int64_t>(dupe_guid), dupes);
		const std::optional<write_unit> quarantine = last_unit(unit_item_quarantine);
		const bool quarantined = quarantine.has_value() && land(*quarantine);
		bool told_bob = false;
		for (const net::message& sent : self_test_queued_messages(bob, bob_mark))
		{
			told_bob = told_bob || net::action_notice::deserialize(sent).has_value();
		}
		check(!dupes.read_failed && dupes.copies.size() == 2 && quarantined &&
		          count_rows(schema_kind::player, item_quarantine_table, {{"item_uid", static_cast<std::int64_t>(dupe_guid)}}) == 2 &&
		          count_rows(schema_kind::player, flag_events_table, {{"account_id", alice_account}}) == 1 &&
		          count_rows(schema_kind::player, flag_events_table, {{"account_id", bob_account}}) == 1 &&
		          holder_of(dupe_guid) == static_cast<std::int64_t>(item_holder::quarantined) &&
		          !stored(schema_kind::player, player_items_table, "guid", static_cast<std::int64_t>(dupe_guid), "guid").has_value() &&
		          count_rows(schema_kind::gamedata, buyback_history_table, {{"item_uid", static_cast<std::int64_t>(dupe_guid)}}) == 0,
		      "provenance dupe: two live copies are both moved to item_quarantine, both holders flagged, provenance 4");
		check(!holds(bob, dupe_guid) && alice.buyback_pool.empty() && !told_bob &&
		          sim.item_frozen(static_cast<std::int64_t>(dupe_guid)),
		      "provenance dupe: every in-memory copy is gone with no notice, and the id stays refused for the run");

		// --- 5. a one-copy refusal: a ghost on the ground, the database's copy in a bag - repaired, never flagged ---
		bag_row(trinket_guid, trinket_id, alice_account, alice_character);
		provenance_row(trinket_guid, trinket_id, item_holder::player_items, alice_character);
		write_unit scratch;
		item_identity ghost;
		ghost.uid = static_cast<std::int64_t>(trinket_guid);
		const std::uint32_t ghost_id = sim.spawn_ground_item(bob.map_id, bob.entity.tile_x(), bob.entity.tile_y(), trinket, 1,
		                                                     std::nullopt, std::nullopt, scratch, 0, std::nullopt, ghost);
		const bool ghost_picked = ghost_id != 0 &&
		                          sim.take_top_ground_item(bob, bob.map_id, bob.entity.tile_x(), bob.entity.tile_y(), false, detail);
		std::optional<write_unit> refused = last_unit(unit_pickup);
		const bool refused_whole = refused.has_value() && !land(*refused);
		if (refused.has_value() && refused->on_refused)
		{
			refused->on_refused(); // what the worker runs on the tick for a unit dropped whole
		}
		const bool frozen_by_refusal = sim.item_frozen(static_cast<std::int64_t>(trinket_guid));
		// the undo ran first: the taker's row is withdrawn and the ghost is back on the ground until the verdict
		const bool undone = !holds(bob, trinket_guid) &&
		                    std::ranges::any_of(sim.m_ground_items, [ghost_id](const ground_item& item)
		                                        { return item.instance_id == ghost_id; });
		const auto flags_before = count_rows(schema_kind::player, flag_events_table, {});
		const auto quarantines_before = count_units(unit_item_quarantine);
		sim.apply_item_verdict(static_cast<std::int64_t>(trinket_guid),
		                       load_item_copies(store, static_cast<std::int64_t>(trinket_guid)));
		check(ghost_picked && refused_whole && frozen_by_refusal && undone && !holds(bob, trinket_guid) &&
		          std::ranges::none_of(sim.m_ground_items, [ghost_id](const ground_item& item)
		                               { return item.instance_id == ghost_id; }) &&
		          !sim.item_frozen(static_cast<std::int64_t>(trinket_guid)) &&
		          count_units(unit_item_quarantine) == quarantines_before &&
		          count_rows(schema_kind::player, flag_events_table, {}) == flags_before &&
		          holder_of(trinket_guid) == static_cast<std::int64_t>(item_holder::player_items),
		      "provenance repair: a refused pickup of a ghost freezes the id; one live copy is no dupe - the taker's "
		      "ghost goes, nothing is quarantined or flagged, the id is free again");

		// --- 6. a deleted holder: a ground copy whose last toucher is gone is quarantined with no holder, unflagged ---
		bag_row(orphan_guid, trinket_id, bob_account, bob_character);
		provenance_row(orphan_guid, trinket_id, item_holder::player_items, deleted_character);
		put(schema_kind::gamedata, ground_items_table,
		    {{"ground_instance_id", injected_ground_id}, {"item_uid", static_cast<std::int64_t>(orphan_guid)},
		     {"item_id", static_cast<std::int64_t>(trinket_id)}, {"color_id", std::int64_t{0}}, {"affix_id", nullptr},
		     {"quantity", std::int64_t{1}}, {"current_durability", nullptr}, {"usage_count", std::int64_t{0}},
		     {"map_id", field->identity.id}, {"x", std::int64_t{1}}, {"y", std::int64_t{1}}},
		    "ground_instance_id");
		const item_copies orphans = load_item_copies(store, static_cast<std::int64_t>(orphan_guid));
		const auto ground_copy = std::ranges::find_if(orphans.copies, [](const item_copy& copy)
		                                              { return copy.source == item_holder::ground_items; });
		const auto bob_flags = count_rows(schema_kind::player, flag_events_table, {{"account_id", bob_account}});
		sim.m_frozen_item_uids.insert(static_cast<std::int64_t>(orphan_guid));
		sim.apply_item_verdict(static_cast<std::int64_t>(orphan_guid), orphans);
		const std::optional<write_unit> orphan_quarantine = last_unit(unit_item_quarantine);
		check(orphans.copies.size() == 2 && ground_copy != orphans.copies.end() && !ground_copy->account_id.has_value() &&
		          !ground_copy->character_id.has_value() && orphan_quarantine.has_value() && land(*orphan_quarantine) &&
		          count_rows(schema_kind::player, item_quarantine_table, {{"item_uid", static_cast<std::int64_t>(orphan_guid)}}) == 2 &&
		          count_rows(schema_kind::player, flag_events_table, {{"account_id", bob_account}}) == bob_flags + 1 &&
		          count_rows(schema_kind::player, flag_events_table, {{"item_uid", static_cast<std::int64_t>(orphan_guid)}}) == 1,
		      "provenance deleted holder: a copy whose holder is gone is quarantined with no holder and flags nobody; the "
		      "living holder is flagged");

		// --- 7. destruction: equipment keeps its provenance as destroyed, anything else loses it ---
		write_unit destroyed;
		sim.queue_whole_item_destroyed(destroyed, static_cast<std::int64_t>(sword_guid), sword, false, item_holder::player_items);
		sim.queue_whole_item_destroyed(destroyed, static_cast<std::int64_t>(trinket_guid), trinket, false, item_holder::player_items);
		sim.queue_whole_item_destroyed(destroyed, static_cast<std::int64_t>(gold_guid), *gold_def, false, item_holder::player_items);
		const bool destroyed_landed = land(destroyed);
		check(destroyed.ops.size() == 2 && destroyed_landed &&
		          holder_of(sword_guid) == static_cast<std::int64_t>(item_holder::destroyed) &&
		          !stored(schema_kind::player, item_provenance_table, item_uid_column, static_cast<std::int64_t>(trinket_guid),
		                  item_uid_column)
		               .has_value(),
		      "provenance destruction: equipment is kept as destroyed (5), a non-equipment row is deleted, a stack writes "
		      "nothing");
		std::vector<item_row_change> taken_rows;
		const int taken = sim.take_item(alice_character, trinket_id, 1, taken_rows);
		const std::optional<write_unit> removal = last_unit(unit_item_remove);
		const bool removes_provenance =
			removal.has_value() && std::ranges::any_of(removal->ops, [minted](const write_op& op)
			                                           {
				                                           return op.kind == write_kind::remove && op.table == item_provenance_table &&
				                                                  op.condition.at(std::string(item_uid_column)) == value{minted};
			                                           });
		check(taken == 1 && removes_provenance,
		      "provenance destruction: /removeitem of a whole non-equipment item deletes its provenance in the same unit");

		// --- 8. HB-0892 the entry check: a whole row no path recorded is forged; one also on the ground is contested ---
		const auto inserts_provenance = [](const write_unit& unit, std::uint64_t guid)
		{
			return std::ranges::any_of(unit.ops, [guid](const write_op& op)
			                           {
				                           return op.kind == write_kind::insert && op.table == item_provenance_table &&
				                                  op.values.at(std::string(item_uid_column)) ==
				                                      value{static_cast<std::int64_t>(guid)};
			                           });
		};
		hold(alice, unrecorded_guid, trinket, 1);
		bag_row(unrecorded_guid, trinket_id, alice_account, alice_character); // a copy under a new guid, no provenance
		hold(alice, contested_guid, trinket, 1); // stands for an id the ground also holds
		item_presence presence;
		presence.ground_rows[static_cast<std::int64_t>(contested_guid)] = 1;
		presence.provenance[static_cast<std::int64_t>(contested_guid)] = item_holder::player_items;
		write_unit fixups;
		sim.check_entry_items(alice, presence, fixups);
		check(!inserts_provenance(fixups, unrecorded_guid) && sim.item_frozen(static_cast<std::int64_t>(contested_guid)) &&
		          sim.item_frozen(static_cast<std::int64_t>(unrecorded_guid)),
		      "provenance entry: a whole row with no provenance is not adopted - it goes to the verdict, as an id the "
		      "ground also holds does");
		const auto alice_flags = count_rows(schema_kind::player, flag_events_table, {{"account_id", alice_account}});
		sim.apply_item_verdict(static_cast<std::int64_t>(unrecorded_guid),
		                       load_item_copies(store, static_cast<std::int64_t>(unrecorded_guid)));
		const std::optional<write_unit> forged_quarantine = last_unit(unit_item_quarantine);
		check(forged_quarantine.has_value() && land(*forged_quarantine) && !holds(alice, unrecorded_guid) &&
		          count_rows(schema_kind::player, item_quarantine_table,
		                     {{"item_uid", static_cast<std::int64_t>(unrecorded_guid)}}) == 1 &&
		          count_rows(schema_kind::player, flag_events_table, {{"account_id", alice_account}}) == alice_flags + 1 &&
		          holder_of(unrecorded_guid) == static_cast<std::int64_t>(item_holder::quarantined) &&
		          !stored(schema_kind::player, player_items_table, "guid", static_cast<std::int64_t>(unrecorded_guid), "guid")
		               .has_value(),
		      "provenance forged copy: one copy with no provenance is quarantined, its holder flagged (kind 1), the bag "
		      "row gone - the same outcome as a second copy of one id");
		{
			// a boot whose unit was refused left a type made whole unrecorded: that run still adopts its rows
			hold(alice, adopted_guid, trinket, 1);
			sim.m_whole_adopt_fallback.insert(trinket_id);
			item_presence recorded;
			for (const net::inventory_item& row : alice.inventory)
			{
				if (row.guid != adopted_guid)
				{
					recorded.provenance[static_cast<std::int64_t>(row.guid)] = item_holder::player_items;
				}
			}
			write_unit lazy;
			sim.check_entry_items(alice, recorded, lazy);
			check(inserts_provenance(lazy, adopted_guid) && !sim.item_frozen(static_cast<std::int64_t>(adopted_guid)),
			      "provenance fallback: after a refused boot unit, a row of a type it made whole is adopted, origin unknown");
			sim.m_whole_adopt_fallback.clear();
			std::erase_if(alice.inventory, [](const net::inventory_item& row) { return row.guid == adopted_guid; });
		}

		// --- 9. a frozen id goes nowhere: the drop is refused and nothing is queued ---
		const auto drops_before = count_units(unit_drop);
		sim.handle_drop(alice, net::drop_item_request{.guid = contested_guid, .quantity = 0});
		check(holds(alice, contested_guid) && count_units(unit_drop) == drops_before,
		      "provenance freeze: a frozen whole item cannot be dropped; nothing is queued");

		// --- 10. the verdict read through a source that fails is no verdict: the id stays frozen ---
		probing_row_source failing(store, item_provenance_table);
		const item_copies unread = load_item_copies(failing, static_cast<std::int64_t>(sword_guid));
		check(unread.read_failed && unread.copies.empty(), "provenance read: a failed read is read_failed, nothing partial");

		// --- 11. legacy whole rows of several units: one row and one id per unit, on the ground, in the bag, in the pool ---
		const auto uids_of = [&sim](int item_id)
		{
			std::vector<std::int64_t> uids;
			for (const ground_item& item : sim.m_ground_items)
			{
				if (item.item_id == item_id && item.item_uid.has_value() && item.quantity == 1)
				{
					uids.push_back(*item.item_uid);
				}
			}
			return uids;
		};
		{
			ground_item legacy;
			legacy.instance_id = sim.m_next_ground_item_id++;
			legacy.item_id = gem_id;
			legacy.map_id = field->identity.id;
			legacy.x = field->centre.x - 2;
			legacy.y = field->centre.y;
			legacy.quantity = split_units;
			sim.m_ground_items.push_back(legacy);
			// HB-0892: the gem was a stack until this boot; the trinket rows were whole before it
			ground_item no_id = legacy;
			no_id.instance_id = sim.m_next_ground_item_id++;
			no_id.item_id = trinket_id;
			no_id.quantity = 1;
			sim.m_ground_items.push_back(no_id);
			ground_item raised = no_id;
			raised.instance_id = sim.m_next_ground_item_id++;
			raised.quantity = split_units;
			raised.item_uid = static_cast<std::int64_t>(forged_units_guid) + 1;
			sim.m_ground_item_uids[*raised.item_uid] = raised.instance_id;
			sim.m_ground_items.push_back(raised);
			const auto adoptions_before = count_units(unit_ground_adoption);
			sim.m_whole_since_boot = {gem_id};
			sim.adopt_ground_items();
			sim.m_whole_since_boot.clear();
			std::vector<std::int64_t> split = uids_of(gem_id);
			std::ranges::sort(split);
			const bool distinct = std::ranges::adjacent_find(split) == split.end();
			check(split.size() == static_cast<std::size_t>(split_units) && distinct &&
			          std::ranges::all_of(split, [&sim](std::int64_t uid) { return sim.m_ground_item_uids.contains(uid); }),
			      "provenance split: a ground stack of a type made whole at this boot becomes 3 rows of 1, each with its "
			      "own id");
			const auto pile = [&sim](std::uint32_t instance_id)
			{
				return std::ranges::find_if(sim.m_ground_items, [instance_id](const ground_item& item)
				                            { return item.instance_id == instance_id; });
			};
			std::size_t quarantined_units = 0;
			std::size_t ground_flags = 0;
			const std::vector<write_unit> boot_units = rig.writer.self_test_outgoing_units();
			for (const write_unit& unit : boot_units)
			{
				for (const write_op& op : unit.ops)
				{
					if (unit.label == unit_ground_adoption && op.table == item_quarantine_table)
					{
						quarantined_units += static_cast<std::size_t>(std::get<std::int64_t>(op.values.at("quantity")));
					}
					ground_flags += unit.label == unit_ground_adoption && op.table == flag_events_table ? 1 : 0;
				}
			}
			check(pile(no_id.instance_id) == sim.m_ground_items.end() && pile(raised.instance_id) != sim.m_ground_items.end() &&
			          pile(raised.instance_id)->quantity == 1 && quarantined_units == static_cast<std::size_t>(split_units) &&
			          ground_flags == 0 && count_units(unit_ground_adoption) > adoptions_before,
			      "provenance forged ground: a whole row with no id is quarantined and leaves the ground; a recorded row of 3 "
			      "keeps its id on 1 unit and the other 2 are quarantined; nobody is flagged");
		}
		{
			// HB-0892: a recorded whole row and a pool row with an id were each made as one unit; their extra units are
			// forged. A pool row sold before ids were kept is adopted and split as before.
			hold(alice, split_guid, trinket, static_cast<std::uint32_t>(split_units));
			buyback_pool_row pooled_block;
			pooled_block.id = pool_split_id;
			pooled_block.shop_id = shop_id;
			pooled_block.item_id = trinket_id;
			pooled_block.quantity = split_units;
			pooled_block.sale_value = split_sale_value;
			pooled_block.item_uid = static_cast<std::int64_t>(pool_split_uid);
			alice.buyback_pool.push_back(pooled_block);
			buyback_pool_row legacy_block = pooled_block;
			legacy_block.id = legacy_pool_id;
			legacy_block.item_uid.reset();
			alice.buyback_pool.push_back(legacy_block);
			item_presence own;
			for (const net::inventory_item& row : alice.inventory)
			{
				own.provenance[static_cast<std::int64_t>(row.guid)] = item_holder::player_items;
			}
			own.provenance[static_cast<std::int64_t>(pool_split_uid)] = item_holder::buyback_history;
			own.buyback_rows[static_cast<std::int64_t>(pool_split_uid)] = 1;
			write_unit split_fixups;
			std::set<std::uint64_t> held_before;
			for (const net::inventory_item& row : alice.inventory)
			{
				held_before.insert(row.guid);
			}
			sim.check_entry_items(alice, own, split_fixups);
			const auto kept = sim.find_inventory_item(alice, split_guid);
			const bool bag_minted = std::ranges::any_of(alice.inventory, [&held_before](const net::inventory_item& row)
			                                            { return !held_before.contains(row.guid); });
			std::vector<std::int64_t> pulled; // the quantity of each quarantine row
			std::size_t flags = 0;
			for (const write_op& op : split_fixups.ops)
			{
				if (op.table == item_quarantine_table)
				{
					pulled.push_back(std::get<std::int64_t>(op.values.at("quantity")));
				}
				flags += op.table == flag_events_table ? 1 : 0;
			}
			int legacy_units = 0;
			int legacy_value = 0;
			std::set<std::int64_t> legacy_uids;
			const buyback_pool_row* forged_pool = nullptr;
			for (const buyback_pool_row& row : alice.buyback_pool)
			{
				if (row.id == pool_split_id)
				{
					forged_pool = &row;
				}
				else if (row.item_id == trinket_id && row.item_uid.has_value() &&
				         *row.item_uid != static_cast<std::int64_t>(pool_split_uid))
				{
					legacy_uids.insert(*row.item_uid);
					legacy_units += row.quantity;
					legacy_value += row.sale_value;
				}
			}
			const bool legacy_recorded = std::ranges::all_of(legacy_uids, [&split_fixups](std::int64_t uid)
			                                                 {
				                                                 return std::ranges::any_of(split_fixups.ops, [uid](const write_op& op)
				                                                                            {
					                                                                            return op.kind == write_kind::insert &&
					                                                                                   op.table == item_provenance_table &&
					                                                                                   op.values.at(std::string(item_uid_column)) == value{uid};
				                                                                            });
			                                                 });
			const auto unit_value = split_sale_value / split_units;
			check(kept != alice.inventory.end() && kept->quantity == 1 && !bag_minted && forged_pool != nullptr &&
			          forged_pool->quantity == 1 &&
			          forged_pool->sale_value == split_sale_value - unit_value * (split_units - 1) &&
			          pulled == std::vector<std::int64_t>{split_units - 1, split_units - 1} && flags == 2,
			      "provenance forged units: a recorded whole bag row and a pool row with an id, each of 3 units, keep 1 unit "
			      "under their id; the other 2 of each are quarantined and the holder flagged, nothing minted");
			check(legacy_uids.size() == static_cast<std::size_t>(split_units) && legacy_units == split_units &&
			          legacy_value == split_sale_value && legacy_recorded,
			      "provenance legacy pool row: a whole pool row of 3 sold before ids were kept is adopted and becomes 3 rows, "
			      "each with its own id and provenance, the sale value kept whole");
		}

		// --- 11b. HB-0892 a boot that makes a type whole records every row of it, a stack one row a unit ---
		{
			turned_whole_row worn_stack;
			worn_stack.guid = static_cast<std::int64_t>(turned_guid);
			worn_stack.account_id = bob_account;
			worn_stack.character_id = bob_character;
			worn_stack.item_id = gem_id;
			worn_stack.quantity = split_units;
			worn_stack.location = static_cast<std::int64_t>(game::item_location::equipped);
			worn_stack.worn_slot = static_cast<std::int64_t>(game::equip_position::right_hand);
			turned_whole_row recorded_one = worn_stack;
			recorded_one.guid = static_cast<std::int64_t>(turned_guid) + 1;
			recorded_one.quantity = 1;
			recorded_one.recorded = true;
			write_unit boot;
			sim.record_turned_whole_rows(boot, turned_whole_read{.rows = {worn_stack, recorded_one}});
			std::size_t provenance_rows = 0;
			std::size_t minted_rows = 0;
			bool minted_in_bag = true;
			bool kept_one = false;
			for (const write_op& op : boot.ops)
			{
				provenance_rows += op.table == item_provenance_table && op.kind == write_kind::insert ? 1 : 0;
				if (op.table == player_items_table && op.kind == write_kind::insert)
				{
					++minted_rows;
					minted_in_bag = minted_in_bag &&
					                op.values.at("location") == value{static_cast<std::int64_t>(game::item_location::inventory)} &&
					                op.values.at("quantity") == value{std::int64_t{1}};
				}
				kept_one = kept_one || (op.table == player_items_table && op.kind == write_kind::update &&
				                        op.condition.at("guid") == value{static_cast<std::int64_t>(turned_guid)} &&
				                        op.values.at("quantity") == value{std::int64_t{1}});
			}
			check(provenance_rows == static_cast<std::size_t>(split_units) &&
			          minted_rows == static_cast<std::size_t>(split_units - 1) && minted_in_bag && kept_one &&
			          inserts_provenance(boot, turned_guid) && !inserts_provenance(boot, turned_guid + 1),
			      "provenance boot: a stack of a type made whole keeps 1 unit under its guid and gets its provenance; the "
			      "other 2 become bag rows of 1, each with its own provenance; a recorded row is left");
		}

		// --- 12. a refused sale puts the bag row, the pool and the gold back (gold writes the absolute quantity) ---
		std::int64_t towns_before = 0;
		for (const auto& [town, held] : sim.m_town_treasuries)
		{
			towns_before += held.gold;
		}
		hold(bob, sell_guid, sword, 1);
		const std::int64_t gold_before_sale = sim.player_gold(bob);
		const std::size_t pool_before_sale = bob.buyback_pool.size();
		sell.guid = sell_guid;
		sim.handle_shop_sell(bob, sell);
		std::optional<write_unit> refused_sale = last_unit(unit_shop_sell);
		const bool paid = sim.player_gold(bob) > gold_before_sale;
		if (refused_sale.has_value() && refused_sale->on_refused)
		{
			refused_sale->on_refused();
		}
		std::int64_t towns_after = 0;
		for (const auto& [town, held] : sim.m_town_treasuries)
		{
			towns_after += held.gold;
		}
		check(paid && sim.player_gold(bob) == gold_before_sale && holds(bob, sell_guid) &&
		          bob.buyback_pool.size() == pool_before_sale && towns_after == towns_before &&
		          sim.item_frozen(static_cast<std::int64_t>(sell_guid)),
		      "provenance refused sale: the row, the pool, the gold and the town's cut are put back; the id goes to the "
		      "verdict");

		// --- 13. a refused buy-back puts the pool row and the gold back, and the bag loses the copy ---
		hold(bob, buyback_guid, sword, 1);
		sell.guid = buyback_guid;
		sim.handle_shop_sell(bob, sell);
		const std::optional<write_unit> landed_sale = last_unit(unit_shop_sell);
		const auto resold = std::ranges::find_if(bob.buyback_pool, [](const buyback_pool_row& row)
		                                         { return row.item_uid == static_cast<std::int64_t>(buyback_guid); });
		const std::int64_t resold_id = resold != bob.buyback_pool.end() ? resold->id : 0;
		const std::int64_t gold_before_buyback = sim.player_gold(bob);
		back.buyback_id = static_cast<std::uint64_t>(resold_id);
		sim.handle_shop_buyback(bob, back);
		std::optional<write_unit> refused_buyback = last_unit(unit_shop_buyback);
		const bool charged = sim.player_gold(bob) < gold_before_buyback && holds(bob, buyback_guid);
		if (refused_buyback.has_value() && refused_buyback->on_refused)
		{
			refused_buyback->on_refused();
		}
		check(landed_sale.has_value() && resold_id != 0 && charged && sim.player_gold(bob) == gold_before_buyback &&
		          !holds(bob, buyback_guid) &&
		          std::ranges::any_of(bob.buyback_pool, [resold_id](const buyback_pool_row& row)
		                              { return row.id == resold_id && row.item_uid == static_cast<std::int64_t>(buyback_guid); }),
		      "provenance refused buy-back: the gold and the pool row come back, the bag gives the copy up");

		// --- 14. R4: a full tile takes no part of a whole drop; the walk puts every unit elsewhere ---
		{
			const int corpse_x = field->centre.x + 2;
			const int corpse_y = field->centre.y + 2;
			write_unit filler;
			for (int slot = 0; slot < sim.m_ground.per_tile_max; ++slot)
			{
				static_cast<void>(sim.spawn_ground_item(field->identity.id, corpse_x, corpse_y, *gold_def, 1, std::nullopt,
				                                        std::nullopt, filler, 0, std::nullopt, {}));
			}
			const std::size_t gems_before = uids_of(gem_id).size();
			write_unit refused_place;
			const std::uint32_t none = sim.spawn_ground_item(field->identity.id, corpse_x, corpse_y, gem, 2, std::nullopt,
			                                                 std::nullopt, refused_place, 0, std::nullopt, {});
			drop_walk walk;
			walk.map_id = field->identity.id;
			walk.corpse_x = corpse_x;
			walk.corpse_y = corpse_y;
			write_unit loot;
			const bool placed = sim.place_creature_drop(walk, drop_copy{.item_id = gem_id, .quantity = split_units}, loot);
			check(none == 0 && refused_place.ops.empty() && placed && walk.placed == static_cast<std::size_t>(split_units) &&
			          walk.lost == 0 && uids_of(gem_id).size() == gems_before + static_cast<std::size_t>(split_units),
			      "provenance R4: a whole drop that does not fit a tile places nothing there; a creature's 3 whole units each "
			      "land on their own tile, none lost");
		}

		// --- 15. the freeze holds on every destroy path: recipe inputs, /removeitem and the pool's eviction ---
		{
			hold(alice, frozen_gem_guid, gem, 1);
			sim.m_frozen_item_uids.insert(static_cast<std::int64_t>(frozen_gem_guid));
			recipe_definition recipe;
			recipe.inputs.push_back(recipe_item{.item_id = gem_id, .qty = 1});
			write_unit cooked;
			sim.take_recipe_inputs(alice, recipe, hb::shared::util::now_unix_seconds(), cooked);
			std::vector<item_row_change> gem_rows;
			const int removed = sim.take_item(alice_character, gem_id, 1, gem_rows);
			check(sim.usable_bag_units(alice, gem_id) == 0 && bag_units_of(alice, gem_id) == 1 && cooked.ops.empty() &&
			          removed == 0 && holds(alice, frozen_gem_guid),
			      "provenance freeze: a frozen whole copy is no recipe input and /removeitem passes it over");
			alice.buyback_pool.clear();
			for (int age = 0; age < split_units; ++age)
			{
				buyback_pool_row row;
				row.id = pool_evict_id + age;
				row.shop_id = shop_id;
				row.item_id = trinket_id;
				row.sold_at = age;
				row.item_uid = static_cast<std::int64_t>(pool_evict_uid) + age;
				alice.buyback_pool.push_back(row);
			}
			sim.m_frozen_item_uids.insert(static_cast<std::int64_t>(pool_evict_uid)); // the oldest
			write_unit trimmed;
			const std::size_t evicted = sim.trim_buyback_pool(alice, shop_id, 1, trimmed);
			check(evicted == 2 && alice.buyback_pool.size() == 1 && alice.buyback_pool.front().id == pool_evict_id,
			      "provenance freeze: the pool's eviction passes over a frozen copy and takes the next oldest");
		}

		// --- 16. guards: a destruction never overwrites a quarantine; every ground copy of an id goes; re-reads bound ---
		{
			write_unit guarded;
			sim.queue_whole_item_destroyed(guarded, static_cast<std::int64_t>(dupe_guid), sword, false, item_holder::player_items);
			check(land(guarded) && holder_of(dupe_guid) == static_cast<std::int64_t>(item_holder::quarantined),
			      "provenance destruction: a destruction expecting the bag leaves a quarantined (4) id as it is");
			for (int copy = 0; copy < 2; ++copy)
			{
				ground_item twin;
				twin.instance_id = sim.m_next_ground_item_id++;
				twin.item_id = trinket_id;
				twin.map_id = field->identity.id;
				twin.item_uid = static_cast<std::int64_t>(twin_uid);
				sim.m_ground_items.push_back(twin);
			}
			sim.drop_item_from_memory(static_cast<std::int64_t>(twin_uid), nullptr);
			check(std::ranges::none_of(sim.m_ground_items, [](const ground_item& item)
			                           { return item.item_uid == static_cast<std::int64_t>(twin_uid); }),
			      "provenance memory: every ground copy of an id goes, not only the one the index names");
			const bool no_rereads_yet = !sim.m_item_verdict_rereads.contains(static_cast<std::int64_t>(orphan_guid));
			if (orphan_quarantine.has_value() && orphan_quarantine->on_refused)
			{
				orphan_quarantine->on_refused();
				orphan_quarantine->on_refused();
			}
			const auto rereads = sim.m_item_verdict_rereads.find(static_cast<std::int64_t>(orphan_guid));
			check(no_rereads_yet && rereads != sim.m_item_verdict_rereads.end() && rereads->second == 1 &&
			          sim.item_frozen(static_cast<std::int64_t>(orphan_guid)) &&
			          !sim.m_item_verdict_rereads.contains(static_cast<std::int64_t>(trinket_guid)),
			      "provenance verdict: only a refused quarantine reads again, once; then the id waits frozen; a repair "
			      "counts nothing");
		}

		// --- 17. a sale's credit is held in escrow until its unit lands: never spent before a refusal can take it ---
		const auto token_of = [&sim](std::int64_t character)
		{
			for (const auto& [token, sale] : sim.m_shop_sales)
			{
				if (sale.character_id == character)
				{
					return token;
				}
			}
			return std::uint64_t{0};
		};
		for (std::uint64_t pending = token_of(bob_character); pending != 0; pending = token_of(bob_character))
		{
			sim.settle_shop_sale(pending); // the sales above, landed
		}
		{
			// online, spent: only the gold held before the sale can be spent; the refusal takes the credit back whole
			hold(bob, escrow_sword_guid, sword, 1);
			const std::int64_t before = sim.spendable_gold(bob);
			sell.guid = escrow_sword_guid;
			sim.handle_shop_sell(bob, sell);
			std::optional<write_unit> sale_unit = last_unit(unit_shop_sell);
			const std::int64_t credit = sim.player_currency(bob, gold_def->id) - before;
			const bool held_back = credit > 0 && sim.spendable_gold(bob) == before && sim.escrowed_gold(bob_character) == credit &&
			                       !sim.plan_currency_debit(bob, gold_def->id, before + 1).has_value();
			write_unit spent;
			const bool spent_before = sim.spend_gold(bob, before, spent);
			if (sale_unit.has_value() && sale_unit->on_refused)
			{
				sale_unit->on_refused();
			}
			check(held_back && spent_before && sim.player_currency(bob, gold_def->id) == 0 &&
			          sim.escrowed_gold(bob_character) == 0 && holds(bob, escrow_sword_guid),
			      "provenance escrow: a sale's credit cannot be spent before its unit lands; spending the rest first, the "
			      "refusal still takes the whole credit back and the bag gets the sword");
			hold(bob, refill_gold_guid, *gold_def, gold_carried); // a purse again for the sections below
		}
		{
			// offline: the leave parks the gold stack with the credit in it; the refusal takes it from there
			client_session& carol = enter(carol_character, carol_account, "Carol", 2);
			carol.talk_npc_guid = keeper_guid;
			carol.shop_id = static_cast<std::uint32_t>(shop_id);
			hold(carol, carol_gold_guid, *gold_def, carol_gold);
			hold(carol, carol_sword_guid, sword, 1);
			sell.guid = carol_sword_guid;
			sim.handle_shop_sell(carol, sell);
			std::optional<write_unit> sale_unit = last_unit(unit_shop_sell);
			sim.park_mail_bag(carol); // the leave: the stack, credit included, rewritten and parked
			const auto parked_mark = rig.writer.self_test_outgoing_units().size();
			sim.m_clients.pop_back(); // carol is gone
			// She asks to come back while the sale is still queued: her preload read is the barrier behind it
			const std::uint64_t reentry_barrier = ++sim.m_write_serial;
			const bool offline_at_refusal = sim.find_session_by_character(carol_character) == nullptr;
			if (sale_unit.has_value() && sale_unit->on_refused)
			{
				sale_unit->on_refused();
			}
			// The refusal's correction is queued behind that read, so the read is stale and the entry is read again
			const bool stale_read_refused = sim.written_since(carol_character, reentry_barrier);
			// The read again sees the corrected stack: the loaded bag is the pre-sale gold, and nothing debits it
			client_session& returned = enter(carol_character, carol_account, "Carol", 2);
			hold(returned, carol_gold_guid, *gold_def, carol_gold);
			const auto after_entry = rig.writer.self_test_outgoing_units().size();
			check(offline_at_refusal && stale_read_refused && sim.player_gold(returned) == carol_gold &&
			          sim.spendable_gold(returned) == carol_gold && sim.escrowed_gold(carol_character) == 0 &&
			          rig.writer.self_test_outgoing_units().size() == after_entry,
			      "provenance escrow: sell, leave, re-enter while the sale is queued, then refused - the credit comes off the "
			      "parked stack, the preload read before the correction is refused as stale, and the bag read after it is "
			      "never debited");
			sim.m_clients.pop_back(); // carol leaves again
			const std::vector<write_unit> after = rig.writer.self_test_outgoing_units();
			const bool rewritten = std::any_of(after.begin() + static_cast<std::ptrdiff_t>(parked_mark), after.end(),
			                                   [](const write_unit& unit)
			                                   {
				                                   return std::ranges::any_of(unit.ops, [](const write_op& op)
				                                                              {
					                                                              return op.table == player_items_table &&
					                                                                     op.values.contains("quantity") &&
					                                                                     op.values.at("quantity") ==
					                                                                         value{std::int64_t{carol_gold}};
				                                                              });
			                                   });
			const auto parked = sim.m_mail_parked.find(carol_character);
			check(rewritten && sim.escrowed_gold(carol_character) == 0 && parked == sim.m_mail_parked.end(),
			      "provenance escrow: a seller who leaves before the refusal has the credit taken from the parked stack "
			      "(written back to the gold it held before the sale), and the parking ends");
		}
		{
			// landed: the settle behind the unit releases the credit
			hold(bob, settled_sword_guid, sword, 1);
			sell.guid = settled_sword_guid;
			sim.handle_shop_sell(bob, sell);
			const std::uint64_t token = token_of(bob_character);
			const bool held_now = token != 0 && sim.escrowed_gold(bob_character) > 0;
			sim.settle_shop_sale(token);
			check(held_now && sim.escrowed_gold(bob_character) == 0 &&
			          sim.spendable_gold(bob) == sim.player_gold(bob),
			      "provenance escrow: once the sale's unit lands the settle releases the credit to spend");
		}

		return check.ok();
	}

} // namespace hb::server

#endif
