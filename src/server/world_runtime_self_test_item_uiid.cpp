#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_ledger.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/game/affix.h"
#include "shared/game/item.h"
#include "shared/net/protocol.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// HB-0898: the item's three numbers kept apart - the row id, the provenance id and the uiid. The stack rule's guard, the
// uiid sequence and its end, the boot sweep, S6's fold of a type joining the ledger, and the wire's uiid fields. Debug
// builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	void world_runtime::self_test_link_whole(client_session& session)
	{
		for (hb::shared::net::inventory_item& item : session.inventory)
		{
			if (item.uiid != 0 || !is_whole_held(session, item))
			{
				continue;
			}
			const std::optional<item_uiid> minted = m_item_ids.uiids.take();
			item.uiid = minted.has_value() ? static_cast<std::uint32_t>(*minted) : 0;
		}
	}

	bool world_runtime::self_test_item_uiid(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		using hb::shared::db::schema_kind;
		using hb::shared::db::value;
		hb::shared::util::self_test_checks check;
		constexpr int whole_id = self_test_ids::item_uiid_whole_id;   // max_stack 1
		constexpr int stack_id = self_test_ids::item_uiid_stack_id;   // max_stack 50
		constexpr int joined_id = self_test_ids::item_uiid_joined_id;  // a stack type joining the ledger at this boot
		constexpr int stack_cap_units = 50;
		constexpr std::int64_t row_floor = 898000;
		constexpr std::int64_t quarantine_floor = 8980;
		constexpr std::int64_t flag_floor = 8990;
		constexpr std::int64_t account = 898;
		constexpr std::int64_t character = 9898;
		constexpr std::uint16_t affix_id = 1;
		const auto link_of = [](std::uint32_t uiid) { return static_cast<item_uiid>(uiid); };

		item_definition whole;
		whole.id = whole_id;
		whole.item_name = "uiid_test_whole";
		whole.max_stack = 1;
		item_definition stack;
		stack.id = stack_id;
		stack.item_name = "uiid_test_stack";
		stack.max_stack = stack_cap_units;
		item_definition joined = stack;
		joined.id = joined_id;
		joined.item_name = "uiid_test_joined";

		// --- 1. the stack rule's guard (design 4.4): the five cases ---
		check(check_link_rule(stack, false, item_uiid::none, 1) && !check_link_rule(whole, false, item_uiid::none, 2) &&
		          !check_link_rule(stack, false, link_of(7), 3) && !check_link_rule(stack, true, item_uiid::none, 4) &&
		          check_link_rule(stack, true, link_of(8), 5) && check_link_rule(whole, false, link_of(9), 6),
		      "uiid rule: a stack with no link passes; a whole row with none, a stack with one, and an affixed stack with "
		      "none are refused; an affixed stack and a whole row with a link pass");
		{
			write_unit refused;
			const bool queued_refused =
				queue_item_row_insert(refused, whole, false, row_floor + 1, item_uiid::none, {{"item_id", whole_id}});
			write_unit kept;
			const bool queued_kept = queue_item_row_insert(kept, whole, false, row_floor + 2, link_of(11), {{"item_id", whole_id}});
			const bool link_written = kept.ops.size() == 1 &&
			                          kept.ops.front().values.contains(std::string(item_provenance_link)) &&
			                          kept.ops.front().values.at(std::string(item_provenance_link)) == value{std::int64_t{11}};
			check(!queued_refused && refused.ops.empty() && queued_kept && link_written,
			      "uiid rule: a refused insert appends nothing; an accepted one carries its link as a typed column");
		}

		// --- 2. the sequences: apart, blocks reserved ahead, the end refused ---
		{
			item_id_sequences ids;
			constexpr std::int64_t row_high = 100;
			constexpr std::int64_t uiid_high = 5000;
			std::vector<std::uint32_t> raised;
			ids.uiids.on_raise([&raised](std::uint32_t through) { raised.push_back(through); });
			const bool seeded = ids.row_ids.seed(row_high) && ids.uiids.seed(uiid_high);
			const std::int64_t row_id = ids.row_ids.take();
			const std::optional<item_uiid> uiid = ids.uiids.take();
			check(seeded && row_id == row_high + 1 && uiid == link_of(static_cast<std::uint32_t>(uiid_high) + 1) &&
			          raised == std::vector<std::uint32_t>{static_cast<std::uint32_t>(uiid_high) + uiid_sequence::block},
			      "uiid sequences: row ids and uiids count apart from their own highs; the first take reserves a block");
			for (std::uint32_t taken = 1; taken < uiid_sequence::block; ++taken)
			{
				static_cast<void>(ids.uiids.take());
			}
			check(raised.size() == 1 && ids.uiids.take().has_value() && raised.size() == 2,
			      "uiid sequences: a block's uiids take no write; the next block is reserved before its first uiid");

			uiid_sequence end;
			const bool near_end = end.seed(static_cast<std::int64_t>(uiid_sequence::last) - 1);
			const std::optional<item_uiid> last = end.take();
			const std::optional<item_uiid> past = end.take();
			uiid_sequence full;
			const bool full_seeded = full.seed(static_cast<std::int64_t>(uiid_sequence::last));
			uiid_sequence beyond;
			uiid_sequence failed;
			uiid_sequence unseeded;
			check(near_end && last == link_of(static_cast<std::uint32_t>(uiid_sequence::last)) && !past.has_value() &&
			          end.remaining() == 0 && full_seeded && !full.take().has_value() &&
			          !beyond.seed(static_cast<std::int64_t>(uiid_sequence::last) + 1) && !failed.seed(-1) &&
			          !unseeded.take().has_value(),
			      "uiid sequences: 4294967295 is the last uiid; past it, a stored high beyond it, a failed read or no seed, "
			      "nothing is issued - it never wraps");
		}

		self_test_rig rig(world, maps);
		check(rig.loaded, "uiid: the catalogs load");
		if (!rig.loaded)
		{
			return check.ok();
		}
		rig.items.self_test_define(whole);
		rig.items.self_test_define(stack);
		rig.items.self_test_define(joined);
		world_runtime& sim = *rig.sim;
		check(sim.m_item_ids.self_test_seed(row_floor) && sim.m_quarantine_ids.seed(quarantine_floor) &&
		          sim.m_flag_event_ids.seed(flag_floor),
		      "uiid: id sequences seeded");

		// --- 3. the boot sweep: each planted breach quarantined, the rows within the rule left ---
		{
			memory_row_store store;
			const auto plant = [&store](std::int64_t row_id, int item_id, std::optional<std::int64_t> link, bool affixed)
			{
				store.apply(item_row_insert(row_id, uiid_of_link(link),
				                            {{"account_id", account},
				                             {"character_id", character},
				                             {"item_id", static_cast<std::int64_t>(item_id)},
				                             {"color_id", std::int64_t{0}},
				                             {"affix_id", affixed ? value{std::int64_t{affix_id}} : value{nullptr}},
				                             {"quantity", std::int64_t{1}},
				                             {"current_durability", nullptr},
				                             {"usage_count", std::int64_t{0}},
				                             {"is_soulbound", std::int64_t{0}},
				                             {"location", std::int64_t{0}},
				                             {"worn_slot", std::int64_t{0}},
				                             {"mail_letter_id", nullptr},
				                             {"obtained_when", std::int64_t{1}}}));
			};
			constexpr std::int64_t whole_linked = row_floor + 11;
			constexpr std::int64_t whole_unlinked = row_floor + 12;   // breach
			constexpr std::int64_t stack_plain = row_floor + 13;
			constexpr std::int64_t stack_linked = row_floor + 14;     // breach
			constexpr std::int64_t affixed_unlinked = row_floor + 15; // breach
			constexpr std::int64_t affixed_linked = row_floor + 16;
			constexpr std::int64_t joined_linked = row_floor + 17;    // S6's to fold, never a breach here
			plant(whole_linked, whole_id, 21, false);
			plant(whole_unlinked, whole_id, std::nullopt, false);
			plant(stack_plain, stack_id, std::nullopt, false);
			plant(stack_linked, stack_id, 22, false);
			plant(affixed_unlinked, stack_id, std::nullopt, true);
			plant(affixed_linked, stack_id, 23, true);
			plant(joined_linked, joined_id, 24, false);
			sim.m_ledger_joined = {joined_id};
			const std::size_t before = rig.writer.self_test_outgoing_units().size();
			const bool swept = sim.sweep_item_links(store);
			sim.m_ledger_joined.clear();
			const std::vector<write_unit> units = rig.writer.self_test_outgoing_units();
			std::vector<std::int64_t> removed;
			std::size_t quarantine_rows = 0;
			std::size_t flags = 0;
			for (std::size_t at = before; at < units.size(); ++at)
			{
				for (const write_op& op : units[at].ops)
				{
					if (op.table == player_items_table && op.kind == write_kind::remove)
					{
						removed.push_back(std::get<std::int64_t>(op.condition.at("id")));
					}
					quarantine_rows += op.table == item_quarantine_table && op.kind == write_kind::insert ? 1 : 0;
					flags += op.table == flag_events_table ? 1 : 0;
				}
			}
			std::ranges::sort(removed);
			check(swept && removed == std::vector<std::int64_t>{whole_unlinked, stack_linked, affixed_unlinked} &&
			          quarantine_rows == removed.size() && flags == removed.size(),
			      "uiid sweep: a whole row with no link, a stack with one and an affixed stack with none are quarantined and "
			      "flagged; rows within the rule, and a type S6 is folding, are left");
			probing_row_source failing(store, player_items_table);
			check(!sim.sweep_item_links(failing), "uiid sweep: a failed read refuses the boot");
		}

		// --- 4. S6, whole -> stack: every unaffixed copy unlinked, its provenance folded (6) ---
		{
			constexpr std::uint32_t bag_uiid = 31;
			constexpr std::uint32_t pool_uiid = 32;
			constexpr std::uint32_t ground_uiid = 33;
			constexpr std::int64_t bag_row_id = row_floor + 21;
			constexpr std::int64_t pool_row_id = 89801;
			ground_item pile;
			pile.instance_id = sim.m_next_ground_item_id++;
			pile.item_id = joined_id;
			pile.quantity = 1;
			pile.uiid = link_of(ground_uiid);
			sim.m_ground_items.push_back(pile);
			sim.m_ground_item_uiids[pile.uiid] = pile.instance_id;
			sim.m_ledger_joined = {joined_id};
			joining_links links;
			links.bag_rows.push_back({.row_id = bag_row_id, .uiid = link_of(bag_uiid)});
			links.pool_rows.push_back({.row_id = pool_row_id, .uiid = link_of(pool_uiid)});
			write_unit boot;
			sim.fold_joining_rows(boot, links);
			sim.m_ledger_joined.clear();
			const auto unlinks = [&boot](std::string_view table)
			{
				return std::ranges::count_if(boot.ops, [table](const write_op& op)
				                             {
					                             return op.table == table && op.kind == write_kind::update &&
					                                    op.values.contains(std::string(item_provenance_link)) &&
					                                    std::holds_alternative<std::nullptr_t>(
					                                        op.values.at(std::string(item_provenance_link)));
				                             });
			};
			std::vector<std::int64_t> folded;
			bool unlinked_first = true;
			for (const write_op& op : boot.ops)
			{
				if (op.table == item_provenance_table && op.values.contains(std::string(holder_kind_column)) &&
				    op.values.at(std::string(holder_kind_column)) ==
				        value{static_cast<std::int64_t>(item_holder::folded)})
				{
					folded.push_back(std::get<std::int64_t>(op.condition.at(std::string(item_provenance_key))));
				}
				else if (!folded.empty())
				{
					unlinked_first = false;
				}
			}
			std::ranges::sort(folded);
			const auto kept = std::ranges::find(sim.m_ground_items, pile.instance_id, &ground_item::instance_id);
			check(unlinks(player_items_table) == 1 && unlinks(buyback_history_table) == 1 && unlinks(ground_items_table) == 1 &&
			          folded == std::vector<std::int64_t>{bag_uiid, pool_uiid, ground_uiid} && unlinked_first &&
			          kept != sim.m_ground_items.end() && kept->uiid == item_uiid::none &&
			          !sim.m_ground_item_uiids.contains(link_of(ground_uiid)),
			      "uiid S6: a type joining the ledger has its bag, pool and ground copies unlinked first, then each "
			      "provenance row set folded (6); the uiid is retired");
			std::erase_if(sim.m_ground_items, [&pile](const ground_item& item) { return item.instance_id == pile.instance_id; });
		}

		// --- 5. destroying one copy of an undetected dupe: refused by the key, the verdict takes every copy ---
		{
			constexpr int trinket_id = self_test_ids::item_uiid_trinket_id; // whole, not equipment
			constexpr std::int64_t alice_character = 98981;
			constexpr std::int64_t bob_character = 98982;
			constexpr std::int64_t alice_account = 9981;
			constexpr std::int64_t bob_account = 9982;
			constexpr int shop_id = 98981;
			constexpr std::int64_t sale_value = 10;
			constexpr int field_half = 2;
			item_definition trinket;
			trinket.id = trinket_id;
			trinket.item_name = "uiid_test_trinket";
			trinket.item_type = static_cast<int>(hb::shared::game::item_type::resource);
			trinket.max_stack = 1;
			rig.items.self_test_define(trinket);
			const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
			check(field.has_value(), "uiid dupe destroy: a map is clear");
			if (!field.has_value())
			{
				return check.ok();
			}
			sim.m_clients.reserve(2);
			client_session& alice = sim.self_test_enter_player(static_cast<std::uint32_t>(alice_character), alice_character,
			                                                   field->identity, field->centre.x, field->centre.y);
			client_session& bob = sim.self_test_enter_player(static_cast<std::uint32_t>(bob_character), bob_character,
			                                                 field->identity, field->centre.x + 1, field->centre.y);
			alice.account_id = alice_account;
			bob.account_id = bob_account;
			const auto case_of = [&](std::uint64_t row_id, std::int64_t pool_id, bool affixed, std::string_view label)
			{
				const item_uiid uiid = *sim.m_item_ids.uiids.take();
				const std::int64_t pid = provenance_id_of(uiid);
				memory_row_store store;
				const auto put = [&store](schema_kind schema, std::string_view table, hb::shared::db::fields values)
				{
					const value id = values.at("id");
					store.apply(write_op{write_kind::insert, schema, std::string(table), std::move(values), {{"id", id}}});
				};
				const value affix_cell = affixed ? value{std::int64_t{affix_id}} : value{nullptr};
				put(schema_kind::player, item_provenance_table,
				    {{"id", pid}, {std::string(uiid_column), pid}, {"item_id", std::int64_t{trinket_id}},
				     {std::string(holder_kind_column), static_cast<std::int64_t>(item_holder::player_items)}});
				put(schema_kind::player, player_items_table,
				    {{"id", static_cast<std::int64_t>(row_id)}, {std::string(item_provenance_link), pid},
				     {"account_id", alice_account}, {"character_id", alice_character},
				     {"item_id", std::int64_t{trinket_id}}, {"color_id", std::int64_t{0}}, {"affix_id", affix_cell},
				     {"quantity", std::int64_t{1}}, {"current_durability", nullptr}, {"usage_count", std::int64_t{0}},
				     {"is_soulbound", std::int64_t{0}}, {"location", std::int64_t{0}}, {"worn_slot", std::int64_t{0}},
				     {"mail_letter_id", nullptr}, {"obtained_when", std::int64_t{1}}});
				put(schema_kind::gamedata, buyback_history_table,
				    {{"id", pool_id}, {std::string(item_provenance_link), pid}, {"account_id", bob_account},
				     {"character_id", bob_character}, {"item_id", std::int64_t{trinket_id}}, {"color_id", std::int64_t{0}},
				     {"affix_id", affix_cell}, {"quantity", std::int64_t{1}}, {"current_durability", nullptr},
				     {"is_soulbound", std::int64_t{0}}, {"shop_id", std::int64_t{shop_id}}, {"sale_value", sale_value}});
				net::inventory_item held;
				held.id = row_id;
				held.uiid = static_cast<std::uint32_t>(uiid);
				held.item_id = static_cast<std::uint32_t>(trinket_id);
				held.quantity = 1;
				held.location = location_inventory;
				alice.inventory.push_back(held);
				if (affixed)
				{
					alice.item_affixes[row_id] = hb::shared::game::item_affix_roll{.affix_id = affix_id};
				}
				buyback_pool_row pooled;
				pooled.id = pool_id;
				pooled.shop_id = shop_id;
				pooled.item_id = trinket_id;
				pooled.uiid = uiid;
				bob.buyback_pool.push_back(pooled);

				// the copy is used up: one statement for its row, one for its provenance, nothing touching the dupe
				std::vector<item_row_change> taken;
				const int took = sim.take_item(alice_character, trinket_id, 1, taken);
				std::optional<write_unit> removal;
				for (write_unit& unit : rig.writer.self_test_outgoing_units())
				{
					removal = unit.label == unit_item_remove ? std::optional<write_unit>(std::move(unit)) : removal;
				}
				const bool touches_dupe =
					removal.has_value() && std::ranges::any_of(removal->ops, [](const write_op& op)
					                                           { return op.table == buyback_history_table; });
				check(took == 1 && removal.has_value() && removal->atomic && removal->on_refused && !touches_dupe,
				      std::format("uiid dupe destroy ({}): the destruction is one atomic unit, watched, and never "
				                  "unlinks the other copy",
				                  label));
				// the key refuses it (the pool row still links the provenance): the whole unit is dropped
				if (removal.has_value() && removal->on_refused)
				{
					removal->on_refused();
				}
				const bool frozen = sim.item_frozen(uiid);
				const item_copies copies = load_item_copies(store, uiid);
				const std::size_t before = rig.writer.self_test_outgoing_units().size();
				sim.apply_item_verdict(uiid, copies);
				const std::vector<write_unit> after = rig.writer.self_test_outgoing_units();
				std::size_t pulled = 0;
				for (std::size_t at = before; at < after.size(); ++at)
				{
					for (const write_op& op : after[at].ops)
					{
						pulled += op.table == item_quarantine_table && op.kind == write_kind::insert ? 1 : 0;
					}
				}
				const bool pool_cleared = std::ranges::none_of(bob.buyback_pool, [uiid](const buyback_pool_row& row)
				                                               { return row.uiid == uiid; });
				// the seller enters again: nothing is left for the entry to adopt under a fresh uiid
				write_unit entry;
				sim.check_entry_items(bob, item_presence{}, entry);
				const bool adopted = std::ranges::any_of(entry.ops, [](const write_op& op)
				                                         { return op.table == item_provenance_table; });
				check(frozen && !copies.read_failed && copies.copies.size() == 2 && pulled == 2 && pool_cleared &&
				          !adopted,
				      std::format("uiid dupe destroy ({}): the refusal sends the uiid to the verdict, both copies are "
				                  "quarantined, the pool copy leaves memory and nothing is adopted later",
				                  label));
				alice.item_affixes.erase(row_id);
			};
			case_of(row_floor + 31, 89811, false, "plain");
			case_of(row_floor + 32, 89812, true, "affixed, not equipment");
		}

		// --- 6. the wire: inventory_item and shop_sold_row carry the uiid last (41 and 26 bytes) ---
		{
			constexpr std::uint64_t row_id = 0x0102030405060708;
			constexpr std::uint32_t uiid = 0xFEDCBA98;
			net::inventory_update update;
			net::inventory_item item;
			item.id = row_id;
			item.item_id = static_cast<std::uint32_t>(whole_id);
			item.quantity = 1;
			item.uiid = uiid;
			net::inventory_item heap = item;
			heap.id = row_id + 1;
			heap.uiid = 0;
			heap.quantity = stack_cap_units;
			update.items = {item, heap};
			const std::optional<net::inventory_update> read = net::inventory_update::deserialize(update.serialize());
			check(read.has_value() && read->items.size() == 2 && read->items[0].id == row_id && read->items[0].uiid == uiid &&
			          read->items[1].id == row_id + 1 && read->items[1].uiid == 0 &&
			          read->items[1].quantity == static_cast<std::uint32_t>(stack_cap_units),
			      "uiid wire: inventory_item round-trips its row id and its uiid (0 for a stack)");
			net::shop_state state;
			net::shop_sold_row sold;
			sold.buyback_id = row_id;
			sold.item_id = static_cast<std::uint32_t>(whole_id);
			sold.uiid = uiid;
			state.sold = {sold};
			const std::optional<net::shop_state> sold_read = net::shop_state::deserialize(state.serialize());
			check(sold_read.has_value() && sold_read->sold.size() == 1 && sold_read->sold[0].buyback_id == row_id &&
			          sold_read->sold[0].uiid == uiid,
			      "uiid wire: shop_sold_row round-trips its uiid");
			net::message truncated = state.serialize();
			truncated.payload.pop_back();
			check(!net::shop_state::deserialize(truncated).has_value(),
			      "uiid wire: a shop row short of its uiid is refused");
		}
		return check.ok();
	}

} // namespace hb::server

#endif
