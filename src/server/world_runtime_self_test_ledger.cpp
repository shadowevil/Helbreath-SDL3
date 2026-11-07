#include "world_runtime.h"

#include "persistence_ledger.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/game/item.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// HB-0887: the stackable ledger - postings on a drop and a pickup, the settle's check in grace and enforce mode, the
// overdraft refusal, a refused unit's postings taken back and re-written, the world-entry opening and its S6 test, and
// a giver short of its balance passing on only what it held. Debug builds only. Members declared in world_runtime.h.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_ledger(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;
		check(stack_ledger::self_test(), "ledger: the mirror's balances, loaded holders and cause ranges");
		constexpr int field_half = 4;
		constexpr std::size_t sessions = 2;
		constexpr std::int64_t alice_character = 9871;
		constexpr std::int64_t bob_character = 9872;
		constexpr std::int64_t alice_account = 871;
		constexpr std::int64_t bob_account = 872;
		constexpr std::int64_t guid_floor = 887000;
		constexpr std::int64_t correction_floor = 8870;
		constexpr std::int64_t flag_floor = 8880;
		constexpr std::int64_t opened_at = 1'000'000; // the S6 stamp every test type carries
		constexpr std::int64_t before_opening = opened_at - 1;
		constexpr std::uint64_t gold_guid = 887101;
		constexpr std::uint64_t arrows_guid = 887102;
		constexpr std::int64_t gold_held = 1000;
		constexpr std::int64_t gold_dropped = 300;
		constexpr std::int64_t gold_slipped = 50; // units that appear with no posting
		constexpr std::int64_t short_balance = 10;
		constexpr std::int64_t arrows_held = 40;
		constexpr int arrows_id = 990871;
		constexpr int arrows_stack = 100;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		check(rig.loaded && field.has_value() && gold_def != nullptr, "ledger: the catalogs load, a map is clear, gold exists");
		if (!rig.loaded || !field.has_value() || gold_def == nullptr)
		{
			return check.ok();
		}
		item_definition arrows;
		arrows.id = arrows_id;
		arrows.item_name = "ledger_test_arrows";
		arrows.item_type = static_cast<int>(game::item_type::resource);
		arrows.max_stack = arrows_stack;
		rig.items.self_test_define(arrows);

		world_runtime& sim = *rig.sim;
		const int gold_id = rig.items.gold_item_id();
		check(sim.m_item_guids.seed(guid_floor) && sim.m_stack_correction_ids.seed(correction_floor) &&
		          sim.m_flag_event_ids.seed(flag_floor),
		      "ledger: id sequences seeded");
		// S6 as a boot leaves it: both types covered since `opened_at`, the globals read.
		sim.m_ledger_types[gold_id] = opened_at;
		sim.m_ledger_types[arrows_id] = opened_at;
		sim.m_ledger.mark_globals_loaded();
		check(sim.is_ledgered_type(gold_id) && sim.is_ledgered_type(arrows_id) && sim.ledger_predates(gold_id, before_opening) &&
		          !sim.ledger_predates(gold_id, opened_at),
		      "ledger: S6 - a covered type, and units from before its opening predate it");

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
		const auto hold = [](client_session& who, std::uint64_t guid, int item_id, std::int64_t quantity)
		{
			net::inventory_item row;
			row.guid = guid;
			row.item_id = static_cast<std::uint32_t>(item_id);
			row.quantity = static_cast<std::uint32_t>(quantity);
			row.location = location_inventory;
			who.inventory.push_back(row);
		};
		const ledger_account alice_bag = bag_of(alice_character);
		const ledger_account bob_bag = bag_of(bob_character);
		const auto balance = [&sim](ledger_account account, int item_id)
		{ return sim.m_ledger.balance({.account = account, .item_id = item_id}); };
		const auto units_with = [&rig](std::string_view label)
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == label)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		const auto writes_table = [](const write_unit& unit, std::string_view table)
		{
			return std::ranges::count_if(unit.ops, [table](const write_op& op) { return unshaped(op).table == table; });
		};
		const auto corrections = [&](std::string_view label)
		{
			std::size_t rows = 0;
			for (const write_unit& unit : units_with(label))
			{
				rows += static_cast<std::size_t>(writes_table(unit, stack_corrections_table));
			}
			return rows;
		};
		const auto last_correction = [&]() -> std::optional<write_op>
		{
			std::optional<write_op> found;
			for (const write_unit& unit : units_with(unit_ledger_settle))
			{
				for (const write_op& op : unit.ops)
				{
					if (op.table == stack_corrections_table)
					{
						found = op;
					}
				}
			}
			return found;
		};

		// The bag opened as a world entry leaves it: the database's balance equals the stack.
		hold(alice, gold_guid, gold_id, gold_held);
		sim.m_ledger.mark_loaded(alice_bag);
		sim.m_ledger.mark_loaded(bob_bag);
		sim.m_ledger.set_balance({.account = alice_bag, .item_id = gold_id}, gold_held);

		// --- 1. a drop posts bag -> pile in the drop's own unit; the pile names its placer ---
		sim.handle_drop(alice, net::drop_item_request{.guid = gold_guid, .quantity = static_cast<std::uint32_t>(gold_dropped)});
		const auto pile = std::ranges::find_if(sim.m_ground_items, [gold_id](const ground_item& item)
		                                       { return item.item_id == gold_id; });
		const std::vector<write_unit> drops = units_with(unit_drop);
		const bool drop_posted = !drops.empty() && drops.back().atomic &&
		                         writes_table(drops.back(), stack_balances_table) == 2 && drops.back().ledger.size() == 2;
		check(pile != sim.m_ground_items.end() && pile->placed_by_character_id == alice_character && drop_posted &&
		          balance(alice_bag, gold_id) == gold_held - gold_dropped &&
		          balance(ground_of(pile->instance_id), gold_id) == gold_dropped,
		      "ledger drop: bag -> pile posted as two absolute balances in the drop's atomic unit; the pile's placer kept");
		sim.settle_ledger();
		check(corrections(unit_ledger_settle) == 0, "ledger settle: a posted drop leaves nothing to correct");

		// --- 2. the dropper picks its own gold back up: posted pile -> bag, the pile's balance gone ---
		std::string detail;
		const std::uint32_t pile_id = pile != sim.m_ground_items.end() ? pile->instance_id : 0;
		const bool picked = pile != sim.m_ground_items.end() &&
		                    sim.take_top_ground_item(alice, alice.map_id, pile->x, pile->y, false, detail);
		sim.settle_ledger();
		check(picked && balance(alice_bag, gold_id) == gold_held && balance(ground_of(pile_id), gold_id) == 0 &&
		          ledger_bag_units(alice, gold_id) == gold_held && corrections(unit_ledger_settle) == 0,
		      "ledger pickup: pile -> bag posted; the stack and its balance agree, nothing corrected");

		// --- 3. grace: units that appear with no posting are recorded and the ledger adopts them, unflagged ---
		const auto gold_row = sim.find_inventory_item(alice, gold_guid);
		if (gold_row != alice.inventory.end())
		{
			gold_row->quantity = static_cast<std::uint32_t>(gold_row->quantity + gold_slipped);
		}
		sim.send_inventory_snapshot(alice);
		sim.settle_ledger();
		const std::optional<write_op> graced = last_correction();
		check(graced.has_value() && graced->values.at("is_enforced") == hb::shared::db::value{std::int64_t{0}} &&
		          graced->values.at("check_point") ==
		              hb::shared::db::value{static_cast<std::int64_t>(ledger_check_point::stack_change)} &&
		          graced->values.at("actual_quantity") == hb::shared::db::value{gold_held + gold_slipped} &&
		          balance(alice_bag, gold_id) == gold_held + gold_slipped &&
		          balance(source_account(ledger_source::adjustment), gold_id) == gold_slipped &&
		          std::ranges::none_of(units_with(unit_ledger_settle), [&writes_table](const write_unit& unit)
		                               { return writes_table(unit, flag_events_table) > 0; }),
		      "ledger grace: an unposted stack change is recorded (check point 1), adopted from the adjustment source, "
		      "and flags nobody");

		// --- 4. the overdraft refusal: a drop past the ledger's balance is refused, recorded, and adopted ---
		sim.m_ledger.set_balance({.account = alice_bag, .item_id = gold_id}, short_balance);
		const std::size_t drops_before = units_with(unit_drop).size();
		sim.handle_drop(alice, net::drop_item_request{.guid = gold_guid, .quantity = static_cast<std::uint32_t>(gold_dropped)});
		const std::optional<write_op> overdraft = last_correction();
		check(units_with(unit_drop).size() == drops_before &&
		          ledger_bag_units(alice, gold_id) == gold_held + gold_slipped && overdraft.has_value() &&
		          overdraft->values.at("check_point") ==
		              hb::shared::db::value{static_cast<std::int64_t>(ledger_check_point::overdraft)} &&
		          balance(alice_bag, gold_id) == gold_held + gold_slipped,
		      "ledger overdraft: a drop past the balance is refused (nothing queued), recorded at check point 4, and grace "
		      "adopts the stack so a retry works");

		// --- 5. enforce: the stack is set silently to the ledger and the holder flagged ---
		sim.m_ledger_enforce = true;
		const auto enforced_row = sim.find_inventory_item(alice, gold_guid);
		if (enforced_row != alice.inventory.end())
		{
			enforced_row->quantity = static_cast<std::uint32_t>(enforced_row->quantity + gold_slipped);
		}
		sim.send_inventory_snapshot(alice);
		sim.settle_ledger();
		const std::optional<write_op> enforced = last_correction();
		const bool flagged = std::ranges::any_of(units_with(unit_ledger_settle), [&writes_table](const write_unit& unit)
		                                         { return writes_table(unit, flag_events_table) > 0; });
		check(enforced.has_value() && enforced->values.at("is_enforced") == hb::shared::db::value{std::int64_t{1}} &&
		          ledger_bag_units(alice, gold_id) == gold_held + gold_slipped && flagged,
		      "ledger enforce: an unposted gain is taken back to the ledger amount, recorded as enforced, and the holder "
		      "flagged (flag_events kind 2)");
		sim.m_ledger_enforce = false;
		sim.settle_ledger();

		// --- 6. a refused unit: its postings leave the mirror, and those balances are re-written in their own unit ---
		hold(bob, arrows_guid, arrows_id, arrows_held);
		sim.m_ledger.set_balance({.account = bob_bag, .item_id = arrows_id}, arrows_held);
		const std::size_t drops_seen = units_with(unit_drop).size();
		sim.handle_drop(bob, net::drop_item_request{.guid = arrows_guid, .quantity = 0});
		const std::vector<write_unit> bob_drops = units_with(unit_drop);
		const bool bob_dropped = bob_drops.size() == drops_seen + 1;
		const std::size_t settles_before = units_with(unit_ledger_settle).size();
		if (bob_dropped)
		{
			sim.undo_ledger_postings(bob_drops.back().ledger);
			if (bob_drops.back().on_refused)
			{
				bob_drops.back().on_refused(); // the drop's own undo: the bag row back, the pile gone
			}
		}
		sim.settle_ledger();
		const std::vector<write_unit> settles = units_with(unit_ledger_settle);
		check(bob_dropped && balance(bob_bag, arrows_id) == arrows_held && ledger_bag_units(bob, arrows_id) == arrows_held &&
		          settles.size() == settles_before + 1 && writes_table(settles.back(), stack_balances_table) >= 2 &&
		          writes_table(settles.back(), stack_corrections_table) == 0 && settles.back().on_refused,
		      "ledger refusal: the postings of a refused unit leave the mirror, the undo restores the stack, the balances "
		      "are re-written at once in a unit that keeps them on its own refusal, and the settle corrects nothing");

		// --- 6b. a giver short of its balance passes on only what it held: a posting never mints ---
		constexpr std::uint32_t short_pile = 887999;
		sim.m_ledger.set_balance({.account = bob_bag, .item_id = arrows_id}, short_balance);
		write_unit short_move = atomic_unit(unit_drop);
		sim.ledger_move(short_move, bob_bag, ground_of(short_pile), arrows_id, arrows_held, ledger_move_kind::drop);
		check(balance(bob_bag, arrows_id) == 0 && balance(ground_of(short_pile), arrows_id) == short_balance &&
		          short_move.ledger.size() == 2 && short_move.ledger.back().delta == short_balance,
		      "ledger shortfall: a move past the giver's balance posts only the balance; the receiver's check records the rest");
		sim.m_ledger.set_balance({.account = ground_of(short_pile), .item_id = arrows_id}, 0);
		sim.m_ledger.set_balance({.account = bob_bag, .item_id = arrows_id}, arrows_held);
		sim.m_ledger_touched.clear();

		// --- 7. world entry: a missing balance opens silently only for units that predate the type's opening ---
		alice.inventory.clear();
		hold(alice, arrows_guid + 1, arrows_id, arrows_held);
		hold(alice, gold_guid + 1, gold_id, gold_held);
		std::vector<stored_item> stored(2);
		stored[0].guid = static_cast<std::int64_t>(arrows_guid + 1);
		stored[0].last_updated = before_opening; // older than the ledger: its opening entry
		stored[1].guid = static_cast<std::int64_t>(gold_guid + 1);
		stored[1].last_updated = opened_at; // written since: a balance should exist
		write_unit fixups = atomic_unit(unit_enter_fixup);
		const std::int64_t opening_before = balance(source_account(ledger_source::opening), arrows_id);
		sim.check_entry_ledger(alice, stored, {}, fixups);
		const auto entry_corrections = std::ranges::count_if(fixups.ops, [](const write_op& op)
		                                                     { return op.table == stack_corrections_table; });
		check(balance(alice_bag, arrows_id) == arrows_held &&
		          balance(source_account(ledger_source::opening), arrows_id) == opening_before + arrows_held &&
		          balance(alice_bag, gold_id) == gold_held && entry_corrections == 1,
		      "ledger entry: units from before the opening open silently from the opening source; units written since "
		      "with no balance are a world-entry correction");
		return check.ok();
	}

} // namespace hb::server

#endif
