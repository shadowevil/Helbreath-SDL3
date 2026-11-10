#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_character.h"
#include "persistence_ledger.h"
#include "persistence_mail.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/game/item.h"
#include "shared/util/self_test.h"
#include "shared/util/units.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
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
		constexpr std::int64_t row_id_floor = 887000;
		constexpr std::int64_t correction_floor = 8870;
		constexpr std::int64_t flag_floor = 8880;
		constexpr std::int64_t opened_at = 1'000'000; // the S6 stamp every test type carries
		constexpr std::uint64_t gold_row_id = 887101;
		constexpr std::uint64_t arrows_row_id = 887102;
		constexpr std::int64_t gold_held = 1000;
		constexpr std::int64_t gold_dropped = 300;
		constexpr std::int64_t gold_slipped = 50; // units that appear with no posting
		constexpr std::int64_t short_balance = 10;
		constexpr std::int64_t arrows_held = 40;
		constexpr int arrows_id = self_test_ids::ledger_arrows_id;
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
		check(sim.m_item_ids.self_test_seed(row_id_floor) && sim.m_stack_correction_ids.seed(correction_floor) &&
		          sim.m_flag_event_ids.seed(flag_floor),
		      "ledger: id sequences seeded");
		// S6 as a boot leaves it: both types covered since `opened_at`, the globals read.
		sim.m_ledger_types[gold_id] = opened_at;
		sim.m_ledger_types[arrows_id] = opened_at;
		sim.m_ledger.mark_globals_loaded();
		check(sim.is_ledgered_type(gold_id) && sim.is_ledgered_type(arrows_id) &&
		          !sim.ledger_opens_silently(bag_of(alice_character), gold_id) &&
		          !sim.ledger_opens_silently(treasury_of(game::faction::aresden), gold_id),
		      "ledger: S6 - covered types opened at an earlier boot: no holder opens silently");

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
		const auto hold = [](client_session& who, std::uint64_t row_id, int item_id, std::int64_t quantity)
		{
			net::inventory_item row;
			row.id = row_id;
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
		hold(alice, gold_row_id, gold_id, gold_held);
		sim.m_ledger.mark_loaded(alice_bag);
		sim.m_ledger.mark_loaded(bob_bag);
		sim.m_ledger.set_balance({.account = alice_bag, .item_id = gold_id}, gold_held);

		// --- 1. a drop posts bag -> pile in the drop's own unit; the pile names its placer ---
		sim.handle_drop(alice, net::drop_item_request{.row_id = gold_row_id, .quantity = static_cast<std::uint32_t>(gold_dropped)});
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
		const auto gold_row = sim.find_inventory_item(alice, gold_row_id);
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
		sim.handle_drop(alice, net::drop_item_request{.row_id = gold_row_id, .quantity = static_cast<std::uint32_t>(gold_dropped)});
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
		const auto enforced_row = sim.find_inventory_item(alice, gold_row_id);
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
		hold(bob, arrows_row_id, arrows_id, arrows_held);
		sim.m_ledger.set_balance({.account = bob_bag, .item_id = arrows_id}, arrows_held);
		const std::size_t drops_seen = units_with(unit_drop).size();
		sim.handle_drop(bob, net::drop_item_request{.row_id = arrows_row_id, .quantity = 0});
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

		// --- 7. HB-0893 world entry: a missing balance never opens from the row's own timestamp ---
		const auto count_corrections = [](const write_unit& unit)
		{ return std::ranges::count_if(unit.ops, [](const write_op& op) { return op.table == stack_corrections_table; }); };
		alice.inventory.clear();
		hold(alice, arrows_row_id + 1, arrows_id, arrows_held); // a new row, last_updated backdated past the opening
		hold(alice, gold_row_id + 1, gold_id, gold_held);
		// a buy-back stack with no balance (sold before the ledger, or raised and its balance deleted offline)
		constexpr std::int64_t unopened_pool_row = 88799;
		constexpr int unopened_pool_units = 7;
		buyback_pool_row unopened_pool;
		unopened_pool.id = unopened_pool_row;
		unopened_pool.item_id = arrows_id;
		unopened_pool.quantity = unopened_pool_units;
		alice.buyback_pool.push_back(unopened_pool);
		write_unit fixups = atomic_unit(unit_enter_fixup);
		const std::int64_t opening_before = balance(source_account(ledger_source::opening), arrows_id);
		const std::int64_t adjusted_before = balance(source_account(ledger_source::adjustment), arrows_id);
		sim.check_entry_ledger(alice, {}, fixups);
		check(balance(alice_bag, arrows_id) == arrows_held &&
		          balance(source_account(ledger_source::opening), arrows_id) == opening_before &&
		          balance(source_account(ledger_source::adjustment), arrows_id) ==
		              adjusted_before + arrows_held + unopened_pool_units &&
		          balance(buyback_of(unopened_pool_row), arrows_id) == unopened_pool_units &&
		          balance(alice_bag, gold_id) == gold_held && count_corrections(fixups) == 3,
		      "ledger entry: a bag or buy-back stack with no balance is a world-entry correction whatever its rows say "
		      "(grace adopts it from the adjustment source, never the opening one)");
		alice.buyback_pool.clear();

		// --- 8. HB-0893 a boot whose opening unit was refused: that run opens its joining types as holders load ---
		alice.inventory.clear();
		hold(alice, arrows_row_id + 2, arrows_id, arrows_held);
		sim.m_ledger_joined = {arrows_id};
		write_unit refused_boot = atomic_unit(unit_ledger_open);
		sim.arm_boot_fallback(refused_boot);
		const bool opens_before = sim.ledger_opens_silently(alice_bag, arrows_id);
		if (refused_boot.on_refused)
		{
			refused_boot.on_refused();
		}
		write_unit fallback_entry = atomic_unit(unit_enter_fixup);
		const std::int64_t opening_fallback = balance(source_account(ledger_source::opening), arrows_id);
		sim.check_entry_ledger(alice, {}, fallback_entry);
		check(!opens_before && sim.ledger_opens_silently(ground_of(1), arrows_id) &&
		          sim.ledger_opens_silently(alice_bag, arrows_id) && count_corrections(fallback_entry) == 0 &&
		          balance(source_account(ledger_source::opening), arrows_id) == opening_fallback + arrows_held,
		      "ledger fallback: a joining type opens silently only on piles and treasuries; after a refused boot unit "
		      "every holder of it opens from the opening source, unrecorded");
		sim.m_ledger_open_fallback.clear();
		sim.m_ledger_joined.clear();

		// --- 9. HB-0893 the boot opens every database holder of a joining type, offline, to what it holds ---
		{
			constexpr std::int64_t offline_character = 9879;
			constexpr std::int64_t offline_letter = 88701;
			constexpr std::int64_t offline_storage = 879;
			constexpr std::int64_t stale_pool_row = 88702;
			constexpr std::int64_t bag_units = 25;
			constexpr std::int64_t letter_units = 6;
			constexpr std::int64_t stale_balance = 10;
			constexpr std::int64_t pool_units = 4;
			constexpr std::int64_t storage_balance = 7;
			const auto key = [arrows_id](ledger_holder kind, std::int64_t id)
			{ return ledger_key{.account = {.kind = kind, .id = id}, .item_id = arrows_id}; };
			joining_holdings holdings;
			holdings.held[key(ledger_holder::bag, offline_character)] = bag_units;
			holdings.held[key(ledger_holder::letter, offline_letter)] = letter_units;
			holdings.held[key(ledger_holder::buyback, stale_pool_row)] = pool_units;
			holdings.balances.push_back({.key = key(ledger_holder::letter, offline_letter), .quantity = letter_units});
			holdings.balances.push_back({.key = key(ledger_holder::buyback, stale_pool_row), .quantity = stale_balance});
			holdings.balances.push_back({.key = key(ledger_holder::storage, offline_storage), .quantity = storage_balance});
			const std::int64_t opening = balance(source_account(ledger_source::opening), arrows_id);
			const std::int64_t retired = balance(sink_account(ledger_sink::retired_type), arrows_id);
			write_unit boot = atomic_unit(unit_ledger_open);
			sim.open_joining_holders(boot, holdings, "the self-test");
			const auto written = [&boot](const ledger_key& wanted) -> std::optional<std::int64_t>
			{
				std::optional<std::int64_t> found;
				for (const write_op& op : boot.ops)
				{
					const write_op plain = unshaped(op);
					if (plain.table != stack_balances_table ||
					    plain.condition.at("holder_kind") != hb::shared::db::value{static_cast<std::int64_t>(wanted.account.kind)} ||
					    plain.condition.at("holder_id") != hb::shared::db::value{wanted.account.id})
					{
						continue;
					}
					found = plain.kind == write_kind::remove ? 0 : std::get<std::int64_t>(plain.values.at("quantity"));
				}
				return found;
			};
			check(written(key(ledger_holder::bag, offline_character)) == std::optional<std::int64_t>{bag_units} &&
			          !written(key(ledger_holder::letter, offline_letter)).has_value() &&
			          written(key(ledger_holder::buyback, stale_pool_row)) == std::optional<std::int64_t>{pool_units} &&
			          written(key(ledger_holder::storage, offline_storage)) == std::optional<std::int64_t>{0} &&
			          balance(source_account(ledger_source::opening), arrows_id) == opening + bag_units &&
			          balance(sink_account(ledger_sink::retired_type), arrows_id) ==
			              retired + (stale_balance - pool_units) + storage_balance &&
			          !sim.m_ledger.is_loaded(bag_of(offline_character)) &&
			          balance(bag_of(offline_character), arrows_id) == 0 && count_corrections(boot) == 0,
			      "ledger boot opening: an offline bag opens with what it holds, a letter already opened is left, a stale "
			      "buy-back balance and a storage holding none retire to sink 13; nothing stays in the mirror, no "
			      "correction");
		}
		return check.ok();
	}

	// HB-0889: the audit and the orphan sweep (contract sect. 4.10), cases 8-23. The reads run over the scripted store;
	// the completions are driven with the values a read would hand them, as finish_ledger_forget's are.
	bool world_runtime::self_test_ledger_audit(hb::shared::db::database& world, map_service& maps)
	{
		using hb::shared::db::schema_kind;
		using hb::shared::db::value;
		hb::shared::util::self_test_checks check;
		constexpr std::int64_t minted = 100;
		constexpr std::int64_t destroyed = 30;
		constexpr std::int64_t bag_held = 50;
		constexpr std::int64_t pile_held = 15;
		constexpr std::int64_t drift = 10;
		constexpr std::int64_t living_character = 98901;
		constexpr std::int64_t deleted_character = 98902;
		constexpr std::int64_t loaded_character = 98903;
		constexpr std::int64_t enqueued_character = 98904; // loaded when its sweep read was queued, gone since
		constexpr std::int64_t reused_character = 98905;   // an id handed out again after its first holder was deleted
		constexpr std::int64_t gone_letter = 98911;
		constexpr std::int64_t orphan_units = 40;
		constexpr std::int64_t stale_gold = 500;
		constexpr std::int64_t opened_stamp = 1'000'000;     // when the test types joined the ledger (S6)
		constexpr std::int64_t living_created = self_test_ids::ledger_living_created;     // a character older than the ledger
		constexpr std::int64_t reused_created = 2'000'000;   // the reused id's new holder, created after the ledger opened
		// past the clock-skew margin before the creation, and a few seconds before it (skew, kept)
		constexpr std::int64_t written_before = reused_created - ledger_reused_id_margin_seconds - 1;
		constexpr std::int64_t skew_seconds = 5;
		constexpr std::int64_t written_in_skew = reused_created - skew_seconds;
		constexpr std::int64_t written_since = reused_created + 1;
		constexpr std::uint32_t gone_pile = 0x3088'0001;
		constexpr std::uint32_t lying_pile = 0x3088'0002;
		constexpr std::uint32_t named_pile_offset = 500;
		constexpr std::int64_t audit_floor = 8890;
		constexpr std::int64_t correction_floor = 8895;
		constexpr std::int64_t table_max = 3;
		constexpr std::int64_t balance_max = 9;
		constexpr double start_seconds = 100.0;
		constexpr double a_second_later = 1.0;
		constexpr int cycle_pass_limit = 64; // a cycle here is a list, the tick's sweep and 4 database sweeps
		constexpr int field_half = 4;
		constexpr int arrows_id = self_test_ids::ledger_arrows_id_2;
		constexpr int arrows_stack = 100;
		constexpr std::int64_t arrows_held = 40;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "ledger audit: the catalogs load, a map is clear");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		item_definition arrows;
		arrows.id = arrows_id;
		arrows.item_name = "ledger_audit_test_arrows";
		arrows.item_type = static_cast<int>(hb::shared::game::item_type::resource);
		arrows.max_stack = arrows_stack;
		rig.items.self_test_define(arrows);
		world_runtime& sim = *rig.sim;
		const auto gold_id = static_cast<std::int64_t>(rig.items.gold_item_id());
		sim.m_ledger_types[gold_id] = opened_stamp;
		sim.m_ledger_types[arrows_id] = opened_stamp;
		sim.m_ledger.mark_globals_loaded();
		check(sim.m_ledger_audit_ids.seed(audit_floor) && sim.m_stack_correction_ids.seed(correction_floor),
		      "ledger audit: id sequences seeded");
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
		const auto balance = [&sim](ledger_account account, std::int64_t item_id)
		{ return sim.m_ledger.balance({.account = account, .item_id = item_id}); };
		// a read completing as the worker would hand it back
		const auto read_type = [&sim](const ledger_audit_finding& finding, std::uint64_t refusals)
		{
			const std::uint64_t serial = sim.start_ledger_audit_job(ledger_audit_job::type, finding.item_id);
			sim.finish_ledger_audit_type(serial, finding.item_id, refusals, finding);
		};
		const auto sweep_read_at = [&sim](ledger_holder kind, const std::set<std::int64_t>& loaded, std::uint64_t writes,
		                                  const ledger_orphan_read& read)
		{
			const std::uint64_t serial = sim.start_ledger_audit_job(ledger_audit_job::orphans);
			sim.finish_ledger_orphan_sweep(serial, kind, loaded, writes, read);
		};
		const auto sweep_read = [&sim, &sweep_read_at](ledger_holder kind, const std::set<std::int64_t>& loaded,
		                                               const ledger_orphan_read& read)
		{ sweep_read_at(kind, loaded, sim.m_write_serial, read); };
		const auto in_flight = [&sim]() { return sim.m_ledger_audit.job != ledger_audit_job::none; };
		const ledger_account sink_adjust = sink_account(ledger_sink::adjustment);
		const ledger_account source_adjust = source_account(ledger_source::adjustment);
		const ledger_account holder_gone = sink_account(ledger_sink::holder_gone);

		// --- 8. the fold, and the reads over a store: the database's sums, the orphans by existence ---
		const ledger_audit_finding folded = fold_ledger_audit(
			gold_id, {{static_cast<std::int64_t>(ledger_holder::world_source), minted},
			          {static_cast<std::int64_t>(ledger_holder::world_sink), destroyed},
			          {static_cast<std::int64_t>(ledger_holder::bag), bag_held},
			          {static_cast<std::int64_t>(ledger_holder::ground_pile), pile_held}});
		const ledger_audit_finding empty = fold_ledger_audit(gold_id, {});
		check(folded.minted == minted && folded.destroyed == destroyed && folded.held == bag_held + pile_held &&
		          folded.drift() == minted - destroyed - bag_held - pile_held && empty.drift() == 0 && empty.held == 0,
		      "ledger audit: the fold - kind 7 minted, kind 8 destroyed, kinds 1-6 held; a missing kind is 0");
		memory_row_store store;
		const auto put = [&store](schema_kind schema, std::string table, hb::shared::db::row values)
		{
			hb::shared::db::where key = values; // the whole row is its own key here
			store.apply(write_op{.kind = write_kind::insert, .schema = schema, .table = std::move(table),
			                     .values = std::move(values), .condition = std::move(key)});
		};
		const auto put_balance = [&put](ledger_holder kind, std::int64_t id, std::int64_t item_id, std::int64_t quantity,
		                                std::int64_t updated_at)
		{
			put(schema_kind::player, std::string(stack_balances_table),
			    {{"holder_kind", static_cast<std::int64_t>(kind)}, {"holder_id", id}, {"item_id", item_id},
			     {"quantity", quantity}, {"updated_at", updated_at}});
		};
		put_balance(ledger_holder::world_source, static_cast<std::int64_t>(ledger_source::creature_drop), gold_id, minted,
		            written_since);
		put_balance(ledger_holder::world_sink, static_cast<std::int64_t>(ledger_sink::shop_charge), gold_id, destroyed,
		            written_since);
		put_balance(ledger_holder::bag, living_character, gold_id, bag_held, written_since);
		put_balance(ledger_holder::bag, deleted_character, gold_id, orphan_units, written_since);
		put_balance(ledger_holder::bag, reused_character, gold_id, orphan_units, written_before);
		put_balance(ledger_holder::letter, gone_letter, gold_id, pile_held, written_since);
		put(schema_kind::player, std::string(characters_table),
		    {{std::string(characters_key), living_character}, {std::string(holder_created_at_column), living_created}});
		put(schema_kind::player, std::string(characters_table),
		    {{std::string(characters_key), reused_character}, {std::string(holder_created_at_column), reused_created}});
		const std::optional<std::vector<std::int64_t>> listed = read_ledger_audit_types(store);
		const std::optional<ledger_audit_finding> read = read_ledger_audit_type(store, gold_id);
		const std::optional<ledger_orphan_read> bag_orphans = read_ledger_orphans(store, ledger_holder::bag, opened_stamp);
		const std::optional<ledger_orphan_read> letter_orphans =
			read_ledger_orphans(store, ledger_holder::letter, opened_stamp);
		const std::optional<ledger_orphan_read> ground_orphans =
			read_ledger_orphans(store, ledger_holder::ground_pile, opened_stamp);
		probing_row_source failing(store, stack_balances_table);
		check(listed.has_value() && *listed == std::vector<std::int64_t>{gold_id} && read.has_value() &&
		          read->minted == minted && read->destroyed == destroyed &&
		          read->held == bag_held + orphan_units + orphan_units + pile_held && bag_orphans.has_value() &&
		          bag_orphans->gone.size() == 1 && bag_orphans->gone.front().key.account.id == deleted_character &&
		          bag_orphans->gone.front().quantity == orphan_units && letter_orphans.has_value() &&
		          letter_orphans->gone.size() == 1 && !read_ledger_audit_type(failing, gold_id).has_value() &&
		          !read_ledger_orphans(failing, ledger_holder::bag, opened_stamp).has_value() &&
		          ground_orphans.has_value() && ground_orphans->gone.empty() && ground_orphans->suspects.empty(),
		      "ledger audit reads: the type list, one type's sums per kind, a holder whose row is gone and not one that "
		      "exists; a failed read is nullopt; ground and treasury are the tick's");

		// --- 9. a clean type writes nothing ---
		const std::size_t audits_before = units_with(unit_ledger_audit).size();
		read_type({.item_id = gold_id, .minted = minted, .destroyed = destroyed, .held = minted - destroyed},
		          sim.m_ledger_refusals);
		check(units_with(unit_ledger_audit).size() == audits_before, "ledger audit: a type in balance writes no unit");

		// --- 10. drift either way: its record and the world counter only, the same with enforce on ---
		constexpr std::int64_t bag_balance = 70;
		const ledger_account living_bag = bag_of(living_character);
		sim.m_ledger.mark_loaded(living_bag);
		sim.m_ledger.set_balance({.account = living_bag, .item_id = gold_id}, bag_balance);
		const std::int64_t sink_before = balance(sink_adjust, gold_id);
		const ledger_audit_finding leaking{.item_id = gold_id, .minted = minted, .destroyed = 0, .held = minted - drift};
		read_type(leaking, sim.m_ledger_refusals);
		const std::vector<write_unit> after_leak = units_with(unit_ledger_audit);
		const bool leak_recorded =
			after_leak.size() == audits_before + 1 && after_leak.back().atomic &&
			writes_table(after_leak.back(), ledger_audits_table) == 1 &&
			writes_table(after_leak.back(), stack_balances_table) == 1 &&
			writes_table(after_leak.back(), stack_corrections_table) == 0 &&
			writes_table(after_leak.back(), flag_events_table) == 0 && after_leak.back().ledger.size() == 1 &&
			std::ranges::any_of(after_leak.back().ops, [](const write_op& op)
		                        { return op.table == ledger_audits_table && op.values.at("drift") == value{drift}; });
		const ledger_audit_finding refolded{.item_id = gold_id, .minted = leaking.minted,
		                                    .destroyed = leaking.destroyed + drift, .held = leaking.held};
		check(leak_recorded && balance(sink_adjust, gold_id) == sink_before + drift && refolded.drift() == 0 &&
		          balance(living_bag, gold_id) == bag_balance,
		      "ledger audit drift +: a ledger_audits row and sink 15 raised by the drift in one atomic unit; no "
		      "holder balance, correction or flag; the next audit reads 0");
		sim.m_ledger_enforce = true;
		const std::int64_t source_before = balance(source_adjust, gold_id);
		read_type({.item_id = gold_id, .minted = minted, .destroyed = 0, .held = minted + drift}, sim.m_ledger_refusals);
		const std::vector<write_unit> after_gain = units_with(unit_ledger_audit);
		check(after_gain.size() == audits_before + 2 && balance(source_adjust, gold_id) == source_before + drift &&
		          balance(living_bag, gold_id) == bag_balance &&
		          writes_table(after_gain.back(), stack_corrections_table) == 0,
		      "ledger audit drift -: source 17 raised by the drift; with enforce on too, no holder is touched");
		sim.m_ledger_enforce = false;

		// --- 11. a read that overlapped a refusal is read again; a waiting re-write holds the next read ---
		sim.m_now_seconds = start_seconds;
		sim.m_ledger_audit = {};
		const std::uint64_t stale = sim.m_ledger_refusals;
		sim.undo_ledger_postings({}); // a refusal reaches the tick while the read is queued
		read_type(leaking, stale);
		check(units_with(unit_ledger_audit).size() == audits_before + 2 && sim.m_ledger_audit.types.size() == 1 &&
		          sim.m_ledger_audit.types.front() == gold_id && sim.m_ledger_audit.resume_at > start_seconds,
		      "ledger audit: a read queued before a refusal reached the tick is discarded and the type read again later");
		sim.m_ledger_audit.running = true;
		sim.m_ledger_audit.listed = true;
		sim.m_ledger_audit.resume_at = 0.0;
		sim.m_ledger_rewrite.insert(ledger_key{.account = living_bag, .item_id = gold_id});
		sim.step_ledger_audit();
		const bool held_back = !in_flight();
		sim.m_ledger_rewrite.clear();
		sim.step_ledger_audit();
		check(held_back && sim.m_ledger_audit.job == ledger_audit_job::type && sim.m_ledger_audit.types.empty(),
		      "ledger audit: no type is read while a refused re-write waits; it is read once the re-write is queued");
		sim.m_ledger_audit = {};

		// --- 12. a refused adjustment: the mirror's counter goes back ---
		const std::int64_t sink_now = balance(sink_adjust, gold_id);
		sim.undo_ledger_postings(after_leak.back().ledger);
		check(balance(sink_adjust, gold_id) == sink_now - drift,
		      "ledger audit: a refused adjustment unit takes its raise back out of the mirror");

		// --- 13. the orphan sweep ---
		const std::size_t sweeps_before = units_with(unit_ledger_audit).size();
		const std::int64_t gone_before = balance(holder_gone, gold_id);
		const ledger_account deleted_bag = bag_of(deleted_character);
		const ledger_account loaded_bag = bag_of(loaded_character);
		sim.m_ledger.mark_loaded(loaded_bag);
		sim.m_ledger.set_balance({.account = loaded_bag, .item_id = gold_id}, orphan_units);
		const auto orphan_row = [](ledger_account account, std::int64_t item_id, std::int64_t quantity,
		                           std::optional<std::int64_t> updated_at)
		{
			return stored_balance{.key = {.account = account, .item_id = item_id}, .quantity = quantity,
			                      .updated_at = updated_at};
		};
		sweep_read(ledger_holder::bag, {enqueued_character},
		           ledger_orphan_read{.gone = {orphan_row(deleted_bag, gold_id, orphan_units, written_since),
		                                       orphan_row(loaded_bag, gold_id, orphan_units, written_since),
		                                       orphan_row(bag_of(enqueued_character), gold_id, orphan_units,
		                                                  written_since)}});
		const std::vector<write_unit> swept = units_with(unit_ledger_audit);
		check(swept.size() == sweeps_before + 1 && balance(holder_gone, gold_id) == gone_before + orphan_units &&
		          writes_table(swept.back(), stack_corrections_table) == 0 &&
		          writes_table(swept.back(), flag_events_table) == 0 &&
		          writes_table(swept.back(), stack_balances_table) == 2 && !sim.m_ledger.is_loaded(deleted_bag) &&
		          balance(deleted_bag, gold_id) == 0 && balance(loaded_bag, gold_id) == orphan_units &&
		          sim.m_ledger.is_loaded(loaded_bag),
		      "ledger sweep: a gone holder's balance burned to sink 12 and no correction or flag; a holder loaded now or "
		      "at the read's enqueue is left for a later cycle");
		ground_item lying;
		lying.instance_id = lying_pile;
		lying.item_id = static_cast<int>(gold_id);
		lying.quantity = static_cast<int>(pile_held);
		sim.m_ground_items.push_back(lying);
		sim.m_ledger.set_balance({.account = ground_of(lying_pile), .item_id = gold_id}, pile_held);
		sim.m_ledger.set_balance({.account = ground_of(gone_pile), .item_id = gold_id}, pile_held);
		const std::int64_t gone_mid = balance(holder_gone, gold_id);
		sim.sweep_held_orphans();
		check(balance(ground_of(gone_pile), gold_id) == 0 && balance(ground_of(lying_pile), gold_id) == pile_held &&
		          balance(holder_gone, gold_id) == gone_mid + pile_held &&
		          units_with(unit_ledger_audit).size() == sweeps_before + 2,
		      "ledger sweep: a pile balance with no pile is burned on the tick; a lying pile's is not");
		sim.m_ground_items.pop_back();
		sim.m_ledger.set_balance({.account = ground_of(lying_pile), .item_id = gold_id}, 0);

		// --- 14. the id seeding: past the table and every balance's holder id ---
		row_id_sequence letters;
		check(ledger_seed_floor(table_max, balance_max) == balance_max &&
		          ledger_seed_floor(balance_max, table_max) == balance_max && ledger_seed_floor(0, 0) == 0 &&
		          ledger_seed_floor(hb::shared::db::database::failed_call, balance_max) < 0 &&
		          ledger_seed_floor(table_max, hb::shared::db::database::failed_call) < 0 &&
		          letters.seed(ledger_seed_floor(table_max, balance_max)) && letters.take() == balance_max + 1 &&
		          !row_id_sequence{}.seed(ledger_seed_floor(hb::shared::db::database::failed_call, balance_max)),
		      "ledger seeding: a letter or buy-back sequence starts past both its table and the balances; a failed "
		      "read refuses the seed");
		const std::uint32_t next_before = sim.m_next_ground_item_id;
		const std::uint32_t named_pile = next_before + named_pile_offset;
		sim.m_ledger.set_balance({.account = ground_of(named_pile), .item_id = gold_id}, pile_held);
		sim.raise_ground_ids_past_balances();
		const std::uint32_t raised = sim.m_next_ground_item_id;
		sim.raise_ground_ids_past_balances();
		check(raised == named_pile + 1 && sim.m_next_ground_item_id == raised,
		      "ledger seeding: new ground ids start past every pile id a balance names");
		sim.m_ledger.set_balance({.account = ground_of(named_pile), .item_id = gold_id}, 0);

		// --- 15. the cadence: a whole cycle at the first pass, then one interval of rest ---
		const auto run_cycle = [&]()
		{
			int passes = 0;
			while (sim.m_ledger_audit.running && passes < cycle_pass_limit)
			{
				sim.step_ledger_audit();
				if (sim.m_ledger_audit.job == ledger_audit_job::orphans)
				{
					sim.finish_ledger_orphan_sweep(sim.m_ledger_audit.job_serial, ledger_holder::buyback, {},
					                               sim.m_write_serial, ledger_orphan_read{});
				}
				++passes;
			}
			return passes < cycle_pass_limit;
		};
		sim.m_ledger_audit = {};
		sim.m_now_seconds = start_seconds;
		sim.step_ledger_audit();
		const bool started = sim.m_ledger_audit.running && sim.m_ledger_audit.job == ledger_audit_job::types;
		sim.finish_ledger_audit_types(sim.m_ledger_audit.job_serial, std::vector<std::int64_t>{});
		const bool finished = run_cycle();
		const double interval = static_cast<double>(sim.m_ledger_audit_minutes) * hb::shared::units::seconds_per_minute;
		const bool rested = !sim.m_ledger_audit.running && sim.m_ledger_audit.resume_at == start_seconds + interval;
		sim.m_now_seconds = start_seconds + a_second_later;
		sim.step_ledger_audit();
		const bool waited = !sim.m_ledger_audit.running && !in_flight();
		check(started && finished && rested && waited,
		      "ledger audit cadence: the first pass starts a cycle, one read at a time; the next waits "
		      "ledger.audit_minutes");

		// --- 16. a cycle always finishes: a failing type, a failing list, a stuck re-write ---
		// a cycle started as the loop starts one, its list naming one type
		const auto start_cycle_on = [&](std::int64_t item_id)
		{
			sim.m_ledger_audit = {};
			sim.m_now_seconds = start_seconds;
			sim.step_ledger_audit();
			sim.finish_ledger_audit_types(sim.m_ledger_audit.job_serial, std::vector<std::int64_t>{item_id});
		};
		start_cycle_on(gold_id);
		int failed_reads = 0;
		while (!sim.m_ledger_audit.types.empty() && failed_reads <= ledger_audit_type_tries_max)
		{
			sim.m_now_seconds = std::max(sim.m_now_seconds, sim.m_ledger_audit.resume_at);
			sim.step_ledger_audit();
			if (sim.m_ledger_audit.job == ledger_audit_job::type)
			{
				sim.finish_ledger_audit_type(sim.m_ledger_audit.job_serial, gold_id, sim.m_ledger_refusals, std::nullopt);
				++failed_reads;
			}
		}
		sim.step_ledger_audit();
		check(failed_reads == ledger_audit_type_tries_max && sim.m_ledger_audit.types.empty() &&
		          sim.m_ledger_audit.job == ledger_audit_job::orphans && run_cycle(),
		      "ledger audit budget: a type whose read keeps failing is given up after ledger_audit_type_tries_max and the "
		      "cycle goes on to the sweep and ends");
		sim.m_ledger_audit = {};
		sim.m_now_seconds = start_seconds;
		int failed_lists = 0;
		while (!sim.m_ledger_audit.listed && failed_lists <= ledger_audit_type_tries_max)
		{
			sim.m_now_seconds = std::max(sim.m_now_seconds, sim.m_ledger_audit.resume_at);
			sim.step_ledger_audit();
			if (sim.m_ledger_audit.job == ledger_audit_job::types)
			{
				sim.finish_ledger_audit_types(sim.m_ledger_audit.job_serial, std::nullopt);
				++failed_lists;
			}
		}
		sim.step_ledger_audit();
		check(failed_lists == ledger_audit_type_tries_max && sim.m_ledger_audit.types.empty() &&
		          sim.m_ledger_audit.job == ledger_audit_job::orphans && run_cycle(),
		      "ledger audit budget: a type list that keeps failing is given up after the same tries and the cycle only "
		      "sweeps, then ends");
		start_cycle_on(gold_id);
		sim.m_ledger_rewrite.insert(ledger_key{.account = living_bag, .item_id = gold_id});
		sim.step_ledger_audit();
		const bool waiting = !in_flight() && sim.m_ledger_audit.types.size() == 1;
		sim.m_now_seconds = start_seconds + ledger_audit_rewrite_wait_max_seconds;
		sim.step_ledger_audit();
		check(waiting && sim.m_ledger_audit.types.empty() && sim.m_ledger_audit.job == ledger_audit_job::orphans &&
		          run_cycle(),
		      "ledger audit budget: a re-write refused past ledger_audit_rewrite_wait_max_seconds no longer holds the "
		      "reads; the cycle sweeps and ends");
		sim.m_ledger_rewrite.clear();

		// --- 17. a read with no completion is given up on (list, type, sweep); its late completion counts for nothing ---
		sim.m_ledger_audit = {};
		sim.m_now_seconds = start_seconds;
		sim.step_ledger_audit();
		const std::uint64_t lost_list = sim.m_ledger_audit.job_serial;
		const bool list_queued = sim.m_ledger_audit.job == ledger_audit_job::types;
		sim.m_now_seconds = start_seconds + ledger_audit_job_timeout_seconds;
		sim.step_ledger_audit();
		const bool list_expired = !in_flight() && sim.m_ledger_audit.running && !sim.m_ledger_audit.listed &&
		                          sim.m_ledger_audit.list_tries == 1 &&
		                          sim.m_ledger_audit.resume_at == sim.m_now_seconds + ledger_refusal_backoff_seconds;
		sim.finish_ledger_audit_types(lost_list, std::vector<std::int64_t>{gold_id});
		check(list_queued && list_expired && !sim.m_ledger_audit.listed && sim.m_ledger_audit.types.empty(),
		      "ledger audit: a type list in flight past ledger_audit_job_timeout_seconds is given up and asked again "
		      "later; the late answer is ignored");
		start_cycle_on(gold_id);
		sim.step_ledger_audit();
		const std::uint64_t lost_type = sim.m_ledger_audit.job_serial;
		const bool type_queued = sim.m_ledger_audit.job == ledger_audit_job::type;
		const std::size_t audits_then = units_with(unit_ledger_audit).size();
		sim.m_now_seconds = start_seconds + ledger_audit_job_timeout_seconds;
		sim.step_ledger_audit();
		const bool type_expired = !in_flight() && sim.m_ledger_audit.types.size() == 1 &&
		                          sim.m_ledger_audit.types.front() == gold_id && sim.m_ledger_audit.tries.at(gold_id) == 1;
		sim.finish_ledger_audit_type(lost_type, gold_id, sim.m_ledger_refusals, leaking);
		check(type_queued && type_expired && units_with(unit_ledger_audit).size() == audits_then,
		      "ledger audit: a type read with no answer is given up as a failed try and read again; its late finding "
		      "posts nothing");
		sim.m_ledger_audit = {};
		sim.m_now_seconds = start_seconds;
		sim.step_ledger_audit();
		sim.finish_ledger_audit_types(sim.m_ledger_audit.job_serial, std::vector<std::int64_t>{});
		sim.step_ledger_audit();
		const std::uint64_t lost_sweep = sim.m_ledger_audit.job_serial;
		const bool sweep_queued = sim.m_ledger_audit.job == ledger_audit_job::orphans;
		const std::size_t kinds_left = sim.m_ledger_audit.orphan_kinds.size();
		sim.m_now_seconds = start_seconds + ledger_audit_job_timeout_seconds;
		sim.step_ledger_audit();
		const bool sweep_expired = !in_flight();
		sim.step_ledger_audit();
		const bool moved_on =
			sim.m_ledger_audit.job == ledger_audit_job::orphans && sim.m_ledger_audit.orphan_kinds.size() + 1 == kinds_left;
		const std::uint64_t next_sweep = sim.m_ledger_audit.job_serial;
		sim.finish_ledger_orphan_sweep(lost_sweep, ledger_holder::bag, {}, sim.m_write_serial, ledger_orphan_read{});
		check(sweep_queued && sweep_expired && moved_on && sim.m_ledger_audit.job_serial == next_sweep && in_flight() &&
		          run_cycle(),
		      "ledger audit: an orphan read with no answer is given up, that kind waits for the next cycle and the sweep "
		      "goes on to the next; the late answer is ignored");

		// --- 18. a reused id: balances from before the holder was created are burned, at entry and in the sweep ---
		sim.m_ledger_audit = {};
		sim.m_clients.reserve(2);
		client_session& reused = sim.self_test_enter_player(static_cast<std::uint32_t>(reused_character), reused_character,
		                                                    field->identity, field->centre.x, field->centre.y);
		client_session& elder = sim.self_test_enter_player(static_cast<std::uint32_t>(living_character), living_character,
		                                                   field->identity, field->centre.x + 1, field->centre.y);
		const ledger_account reused_bag = bag_of(reused_character);
		const std::int64_t gold_gone = balance(holder_gone, gold_id);
		const std::int64_t arrows_gone = balance(holder_gone, arrows_id);
		write_unit entry = atomic_unit(unit_enter_fixup);
		sim.check_entry_ledger(reused,
		                       {orphan_row(reused_bag, gold_id, stale_gold, written_before),
		                        orphan_row(reused_bag, arrows_id, arrows_held, std::nullopt)},
		                       entry, reused_created);
		const bool entry_burned = balance(holder_gone, gold_id) == gold_gone + stale_gold &&
		                          balance(holder_gone, arrows_id) == arrows_gone + arrows_held &&
		                          balance(reused_bag, gold_id) == 0 && balance(reused_bag, arrows_id) == 0 &&
		                          writes_table(entry, stack_corrections_table) == 0;
		write_unit kept_entry = atomic_unit(unit_enter_fixup);
		sim.check_entry_ledger(reused, {orphan_row(reused_bag, gold_id, stale_gold, reused_created)}, kept_entry,
		                       reused_created);
		const bool own_kept = balance(holder_gone, gold_id) == gold_gone + stale_gold;
		write_unit elder_entry = atomic_unit(unit_enter_fixup);
		sim.check_entry_ledger(elder, {orphan_row(bag_of(living_character), gold_id, bag_held, std::nullopt)},
		                       elder_entry, living_created);
		check(entry_burned && own_kept && balance(holder_gone, gold_id) == gold_gone + stale_gold,
		      "ledger reused id: at entry, a dated balance from before the character's creation and an opening from "
		      "before it are burned to sink 12, never trusted; one written since is kept, and a character older than the "
		      "ledger keeps its opening row");
		sim.m_ledger.forget_holder(reused_bag);
		sim.m_ledger.forget_holder(bag_of(living_character));
		const std::int64_t gold_mid = balance(holder_gone, gold_id);
		const ledger_account suspect_bag = bag_of(reused_character + 1);
		sweep_read(ledger_holder::bag, {},
		           ledger_orphan_read{.suspects = {orphan_row(suspect_bag, gold_id, stale_gold, written_before),
		                                           orphan_row(suspect_bag, arrows_id, arrows_held, written_since)},
		                              .created_at = {{suspect_bag.id, reused_created}}});
		check(bag_orphans.has_value() && bag_orphans->suspects.size() == 1 &&
		          bag_orphans->suspects.front().key.account.id == reused_character &&
		          bag_orphans->created_at.contains(reused_character) && !bag_orphans->created_at.contains(living_character) &&
		          balance(holder_gone, gold_id) == gold_mid + stale_gold && !sim.m_ledger.is_loaded(suspect_bag) &&
		          balance(suspect_bag, arrows_id) == 0,
		      "ledger reused id: the sweep reads a holder created after one of its rows as a suspect (an older holder is "
		      "not), burns only the rows from before, and leaves the rest in the table unloaded");

		// --- 19. clock skew: a row a few seconds before its holder's creation is the holder's own ---
		const stored_balance skewed = orphan_row(reused_bag, gold_id, stale_gold, written_in_skew);
		const stored_balance stale_row = orphan_row(reused_bag, gold_id, stale_gold, written_before);
		const stored_balance opening = orphan_row(reused_bag, gold_id, stale_gold, std::nullopt);
		check(!balance_predates_holder(skewed, reused_created, std::nullopt) &&
		          balance_predates_holder(stale_row, reused_created, std::nullopt) &&
		          !balance_predates_holder(opening, reused_created, written_in_skew) &&
		          balance_predates_holder(opening, reused_created, written_before) &&
		          !balance_predates_holder(opening, reused_created, std::nullopt) &&
		          reused_id_bound(reused_created) == reused_created - ledger_reused_id_margin_seconds,
		      "ledger skew: only a write more than ledger_reused_id_margin_seconds before the creation predates it; an "
		      "opening dates from its type's opening, and with none known is trusted");
		const std::int64_t gold_before_skew = balance(holder_gone, gold_id);
		write_unit skew_entry = atomic_unit(unit_enter_fixup);
		sim.check_entry_ledger(reused, {skewed}, skew_entry, reused_created);
		memory_row_store skew_store;
		skew_store.apply(write_op{.kind = write_kind::insert, .schema = schema_kind::player,
		                          .table = std::string(stack_balances_table),
		                          .values = {{"holder_kind", static_cast<std::int64_t>(ledger_holder::bag)},
		                                     {"holder_id", reused_character}, {"item_id", gold_id},
		                                     {"quantity", stale_gold}, {"updated_at", written_in_skew}},
		                          .condition = {{"holder_id", reused_character}}});
		skew_store.apply(write_op{.kind = write_kind::insert, .schema = schema_kind::player,
		                          .table = std::string(characters_table),
		                          .values = {{std::string(characters_key), reused_character},
		                                     {std::string(holder_created_at_column), reused_created}},
		                          .condition = {{std::string(characters_key), reused_character}}});
		const std::optional<ledger_orphan_read> skew_read = read_ledger_orphans(skew_store, ledger_holder::bag, opened_stamp);
		check(balance(holder_gone, gold_id) == gold_before_skew && skew_read.has_value() && skew_read->suspects.empty() && skew_read->gone.empty(),
		      "ledger skew: a balance written seconds before its character's creation is kept at entry and is no suspect "
		      "in the sweep");
		sim.m_ledger.forget_holder(reused_bag);

		// --- 20. no double burn: a holder whose entry read the same rows is left to that entry ---
		constexpr std::string_view reserved_ticket = "ledger-audit-test";
		constexpr std::int64_t reserved_account = 98990;
		constexpr double far_deadline = 1.0e9;
		const ledger_account raced_bag = bag_of(reused_character + 2);
		const ledger_account raced_gone = bag_of(reused_character + 3);
		const ledger_orphan_read raced{.gone = {orphan_row(raced_gone, gold_id, stale_gold, written_before)},
		                               .suspects = {orphan_row(raced_bag, gold_id, stale_gold, written_before)},
		                               .created_at = {{raced_bag.id, reused_created}}};
		const std::int64_t gold_before_race = balance(holder_gone, gold_id);
		for (const std::int64_t reserved : {raced_bag.id, raced_gone.id})
		{
			sim.m_pending.reserve(pending_entry{.ticket = std::string(reserved_ticket) + std::to_string(reserved),
			                                    .account_id = reserved_account + reserved,
			                                    .character_id = reserved,
			                                    .deadline_seconds = far_deadline});
		}
		sweep_read(ledger_holder::bag, {}, raced);
		const bool reserved_left = balance(holder_gone, gold_id) == gold_before_race;
		for (const std::int64_t reserved : {raced_bag.id, raced_gone.id})
		{
			sim.m_pending.cancel(std::string(reserved_ticket) + std::to_string(reserved));
		}
		const std::uint64_t writes_then = sim.m_write_serial;
		sim.m_character_last_write[raced_bag.id] = ++sim.m_write_serial;
		sim.m_character_last_write[raced_gone.id] = sim.m_write_serial;
		sweep_read_at(ledger_holder::bag, {}, writes_then, raced);
		const bool written_left = balance(holder_gone, gold_id) == gold_before_race;
		const std::uint64_t before_burn = sim.m_write_serial;
		sweep_read(ledger_holder::bag, {}, raced);
		check(reserved_left && written_left && balance(holder_gone, gold_id) == gold_before_race + stale_gold + stale_gold &&
		          sim.written_since(raced_bag.id, before_burn) && sim.written_since(raced_gone.id, before_burn),
		      "ledger sweep: a character with a preload reserved, or written since the read was queued (an id reused in "
		      "the read window too), is left to its entry; a burn counts as the character's write, so a preload read "
		      "queued before it reads again");

		// --- 21. HB-0890 R10 (a, b): only a burned suspect is written; its entry is pruned behind the burn ---
		const ledger_account burned_bag = bag_of(reused_character + 4);
		const ledger_account rewritten_bag = bag_of(reused_character + 5);
		const ledger_account own_bag = bag_of(reused_character + 6);
		const std::uint64_t before_sweep = sim.m_write_serial;
		const std::size_t prunes_before = rig.writer.self_test_outgoing_reads(job_write_prune).size();
		sweep_read(ledger_holder::bag, {},
		           ledger_orphan_read{.suspects = {orphan_row(burned_bag, gold_id, stale_gold, written_before),
		                                           orphan_row(rewritten_bag, gold_id, stale_gold, written_before),
		                                           orphan_row(own_bag, gold_id, stale_gold, written_since)},
		                              .created_at = {{burned_bag.id, reused_created},
		                                             {rewritten_bag.id, reused_created},
		                                             {own_bag.id, reused_created}}});
		const std::vector<read_job> prunes = rig.writer.self_test_outgoing_reads(job_write_prune);
		const bool only_burned = sim.written_since(burned_bag.id, before_sweep) &&
		                         sim.written_since(rewritten_bag.id, before_sweep) &&
		                         !sim.m_character_last_write.contains(own_bag.id) && prunes.size() == prunes_before + 1;
		sim.m_character_last_write[rewritten_bag.id] = ++sim.m_write_serial; // it entered and was written since
		const std::uint64_t rewritten_serial = sim.m_write_serial;
		// the queued prune barrier run as the worker runs a read, its completion applied as the tick applies it
		scripted_persistence_backend prune_backend(std::vector<scripted_persistence_backend::scripted_failure>{});
		if (!prunes.empty())
		{
			const persistence_completion pruned = prune_backend.run_read(prunes.back().work);
			if (pruned)
			{
				pruned();
			}
		}
		check(only_burned && !sim.m_character_last_write.contains(burned_bag.id) &&
		          sim.m_character_last_write.at(rewritten_bag.id) == rewritten_serial,
		      "ledger sweep: a suspect whose rows all prove its own is not written; a burned one is, and a barrier behind "
		      "the burn forgets that entry unless the character was written again since");

		// --- 22. HB-0890 R10 (c): a refused entry opening's put-back balances are never trusted by an enforcing settle ---
		constexpr std::int64_t row_id_floor = 98'900'000;
		constexpr std::int64_t flag_floor = 8896;
		check(sim.m_item_ids.self_test_seed(row_id_floor) && sim.m_flag_event_ids.seed(flag_floor),
		      "ledger refused opening: the item and flag id sequences seeded");
		sim.m_ledger_enforce = true;
		const std::int64_t own_gold = sim.ledger_bag_units(reused, static_cast<int>(gold_id));
		const ledger_key reused_gold{.account = reused_bag, .item_id = gold_id};
		const ledger_key reused_arrows{.account = reused_bag, .item_id = arrows_id}; // marked too, and found equal
		const auto marked = [&sim](const ledger_key& key) { return sim.m_ledger_untrusted.contains(key); };
		// the entry burns the reused id's balance, then the worker refuses the opening: hook, on_refused, this pass's settle
		const auto refuse_opening = [&](bool distrusted)
		{
			write_unit opening = atomic_unit(unit_ledger_open);
			sim.check_entry_ledger(reused, {orphan_row(reused_bag, gold_id, stale_gold, written_before)}, opening,
			                       reused_created);
			sim.distrust_on_refusal(opening);
			// burned, and what the bag holds opened or adopted
			const bool burned_at_entry =
				balance(reused_bag, gold_id) == sim.ledger_bag_units(reused, static_cast<int>(gold_id)) &&
				static_cast<bool>(opening.on_refused);
			sim.undo_ledger_postings(opening.ledger);
			const bool put_back = balance(reused_bag, gold_id) == stale_gold;
			if (distrusted)
			{
				opening.on_refused();
				sim.m_ledger_untrusted.insert(reused_arrows);
				sim.ledger_touch(reused_bag, arrows_id);
			}
			else
			{
				sim.m_ledger_kept_stamps.erase(reused_gold); // HB-0891: the control has neither guard, as before both
			}
			sim.m_ledger_settle_after = sim.m_now_seconds;
			sim.settle_ledger();
			return burned_at_entry && put_back;
		};
		const bool refused = refuse_opening(true);
		const bool adopted = sim.ledger_bag_units(reused, static_cast<int>(gold_id)) == own_gold &&
		                     balance(reused_bag, gold_id) == own_gold;
		const bool mark_cleared = !marked(reused_gold) && !marked(reused_arrows);
		// the worker refuses the newest settle unit: the ledger hook, then its on_refused
		const auto refuse_last_settle = [&]()
		{
			std::vector<write_unit> settles = units_with(unit_ledger_settle);
			if (settles.empty())
			{
				return;
			}
			sim.undo_ledger_postings(settles.back().ledger);
			if (settles.back().on_refused)
			{
				settles.back().on_refused();
			}
		};
		refuse_last_settle();
		const bool remarked = marked(reused_gold) && !marked(reused_arrows);
		// adopted again past the back-off; this time the bag reloads before that settle is refused
		sim.m_ledger_settle_after = sim.m_now_seconds;
		sim.settle_ledger();
		const bool readopted = !marked(reused_gold) && balance(reused_bag, gold_id) == own_gold;
		write_unit reload = atomic_unit(unit_ledger_open);
		sim.check_entry_ledger(reused, {}, reload, std::nullopt);
		refuse_last_settle();
		const bool reload_unmarked = !marked(reused_gold);
		// a real drift later in the session is enforced again: the ledger says more than the bag shows
		sim.m_ledger_settle_after = sim.m_now_seconds;
		const std::int64_t held_before = sim.ledger_bag_units(reused, static_cast<int>(gold_id));
		sim.m_ledger.set_balance(reused_gold, held_before + drift);
		sim.ledger_touch(reused_bag, static_cast<int>(gold_id));
		sim.settle_ledger();
		const bool drift_enforced = sim.ledger_bag_units(reused, static_cast<int>(gold_id)) == held_before + drift;
		// the control: the same refusal with nothing marked, which is how the settle read it before this fix
		const bool control_refused = refuse_opening(false);
		const bool control_trusted = sim.ledger_bag_units(reused, static_cast<int>(gold_id)) == stale_gold;
		sim.m_ledger_enforce = false;
		check(refused && adopted && mark_cleared && remarked && readopted && reload_unmarked && drift_enforced &&
		          control_refused && control_trusted,
		      "ledger refused opening: the burned reused-id balance it puts back is adopted away, never enforced into the "
		      "bag (unmarked, an enforcing settle would have granted it); that settle clears the marks, and its refusal "
		      "re-marks only the key it posted to, never after a reload; a later drift is enforced");

		// --- 22b. HB-0891: a refused reused-id burn is put back with the row's own time, so the next entry burns it ---
		{
			// The updated_at the newest settle-labelled unit (a settle or a re-write) writes for `key`; nullopt when
			// it writes none, a null cell as nullptr.
			const auto newest_written_at = [&](const ledger_key& key) -> std::optional<value>
			{
				const std::vector<write_unit> written = units_with(unit_ledger_settle);
				for (auto unit = written.rbegin(); unit != written.rend(); ++unit)
				{
					for (const write_op& op : unit->ops)
					{
						const write_op plain = unshaped(op);
						if (plain.table != stack_balances_table || plain.kind != write_kind::overwrite ||
						    plain.values.at("holder_id") != value{key.account.id} ||
						    plain.values.at("item_id") != value{key.item_id})
						{
							continue;
						}
						return plain.values.at("updated_at");
					}
				}
				return std::nullopt;
			};
			const value kept_time{written_before};
			sim.m_ledger_enforce = false;
			// the bag holds its own gold, not the gone holder's amount, so the settle has something to adopt
			for (hb::shared::net::inventory_item& held : reused.inventory)
			{
				if (static_cast<std::int64_t>(held.item_id) == gold_id)
				{
					held.quantity = static_cast<std::uint32_t>(stale_gold - drift);
				}
			}
			const bool own_stack = sim.ledger_bag_units(reused, static_cast<int>(gold_id)) == stale_gold - drift;
			write_unit fresh = atomic_unit(unit_ledger_open);
			sim.check_entry_ledger(reused, {}, fresh, std::nullopt); // a clean load: nothing kept
			write_unit burning = atomic_unit(unit_ledger_open);
			sim.check_entry_ledger(reused, {orphan_row(reused_bag, gold_id, stale_gold, written_before)}, burning,
			                       reused_created);
			sim.undo_ledger_postings(burning.ledger); // the worker refuses the opening
			const bool kept_on_refusal = sim.m_ledger_kept_stamps.contains(reused_gold) &&
			                             sim.m_ledger_kept_stamps.at(reused_gold) == std::optional<std::int64_t>(written_before) &&
			                             newest_written_at(reused_gold) == std::optional<value>(kept_time);
			// the settle adopts the stack (stamped now) and is refused: the re-write keeps the row's time again
			sim.m_ledger_settle_after = sim.m_now_seconds;
			sim.ledger_touch(reused_bag, static_cast<int>(gold_id));
			sim.settle_ledger();
			const std::optional<value> adopting = newest_written_at(reused_gold);
			const bool adopted_now = adopting.has_value() && *adopting != kept_time &&
			                         sim.m_ledger_stamp_settles.contains(reused_gold);
			refuse_last_settle();
			const std::optional<value> after_refusal = newest_written_at(reused_gold);
			const bool kept_after_settle = after_refusal == std::optional<value>(kept_time) &&
			                               !sim.m_ledger_stamp_settles.contains(reused_gold) &&
			                               sim.m_ledger_kept_stamps.contains(reused_gold);
			// every settle refused for the session: the next entry reads that row, still the gone holder's
			const stored_balance left_row = orphan_row(reused_bag, gold_id, balance(reused_bag, gold_id), written_before);
			const bool next_entry_burns = sim.ledger_balance_predates(left_row, reused_created);
			// the control, as before the fix: a row re-written now reads as the character's own
			const stored_balance stamped_now = orphan_row(reused_bag, gold_id, stale_gold, ledger_now_db());
			const bool now_stamp_trusted = !sim.ledger_balance_predates(stamped_now, reused_created);
			// a settle that lands: its barrier frees the key, and later writes are stamped now
			sim.m_ledger_settle_after = sim.m_now_seconds;
			sim.ledger_touch(reused_bag, static_cast<int>(gold_id));
			sim.settle_ledger();
			const std::vector<read_job> barriers = rig.writer.self_test_outgoing_reads(job_ledger_stamp);
			scripted_persistence_backend stamp_backend(std::vector<scripted_persistence_backend::scripted_failure>{});
			if (!barriers.empty())
			{
				const persistence_completion landed = stamp_backend.run_read(barriers.back().work);
				if (landed)
				{
					landed();
				}
			}
			constexpr std::int64_t later = 3'000'000;
			const bool freed = !barriers.empty() && !sim.m_ledger_kept_stamps.contains(reused_gold) &&
			                   !sim.m_ledger_stamp_settles.contains(reused_gold) &&
			                   sim.ledger_written_at(reused_gold, later) == std::optional<std::int64_t>(later);
			// a reload forgets a kept time: the table's own comes with it
			sim.m_ledger_kept_stamps[reused_gold] = written_before;
			write_unit reloaded = atomic_unit(unit_ledger_open);
			sim.check_entry_ledger(reused, {}, reloaded, std::nullopt);
			const bool reload_forgets = !sim.m_ledger_kept_stamps.contains(reused_gold);
			check(own_stack && kept_on_refusal && adopted_now && kept_after_settle && next_entry_burns && now_stamp_trusted && freed &&
			          reload_forgets,
			      "ledger refused burn (HB-0891): the put-back reused-id balance is re-written with its own time, not now; "
			      "an adopting settle is stamped now and its refusal keeps the time, so the next entry still burns the row; "
			      "a landed settle frees the key; a reload forgets it");
			// review item 4: the mark cleared (an equal settle) but the kept balance still there - enforce never raises
			// the stack to it
			sim.m_ledger_enforce = true;
			sim.m_ledger_kept_stamps[reused_gold] = written_before;
			sim.m_ledger_untrusted.erase(reused_gold);
			const std::int64_t own_units = sim.ledger_bag_units(reused, static_cast<int>(gold_id));
			sim.m_ledger.set_balance(reused_gold, own_units + stale_gold);
			sim.ledger_touch(reused_bag, static_cast<int>(gold_id));
			sim.m_ledger_settle_after = sim.m_now_seconds;
			sim.settle_ledger();
			const bool never_raised = sim.ledger_bag_units(reused, static_cast<int>(gold_id)) == own_units &&
			                          balance(reused_bag, gold_id) == own_units;
			sim.m_ledger_enforce = false;
			sim.m_ledger_kept_stamps.erase(reused_gold);
			check(never_raised, "ledger refused burn (HB-0891): with its mark gone but its kept balance still held, an "
			                    "enforcing settle adopts the stack and never grants the reused id's units");
		}

		// --- 23. HB-0890: a preload written behind its read reads again, up to preload_rereads_max, then is refused ---
		namespace net = hb::shared::net;
		constexpr std::uint64_t test_link = 9890;
		constexpr std::uint64_t closed_link = 9891;
		constexpr std::int64_t reread_character = 98950;
		constexpr std::int64_t reread_account = 98960;
		constexpr std::size_t roomy_world = 16;
		sim.m_max_players = roomy_world;
		sim.m_peers.push_back(peer_session{net::connection(net::tcp_socket{})});
		sim.m_peers.back().verified = true;
		sim.m_peers.back().link_id = test_link;
		const net::connection& link = sim.m_peers.back().conn;
		const auto request_for = [](std::string ticket, std::int64_t offset)
		{
			net::preload_request request;
			request.ticket = std::move(ticket);
			request.account_id = static_cast<std::uint64_t>(reread_account + offset);
			request.character_id = static_cast<std::uint64_t>(reread_character + offset);
			request.character_name = "rereadhero";
			return request;
		};
		const auto read_back = []()
		{
			stored_character read;
			read.status = stored_character_status::loaded;
			return read;
		};
		// the one preload_response queued on the link from byte `from` on
		const auto answered = [&link](std::size_t from) -> std::optional<net::preload_response>
		{
			const std::vector<std::uint8_t>& bytes = link.queued_bytes();
			if (bytes.size() <= from + net::frame_header_size)
			{
				return std::nullopt;
			}
			net::message one;
			one.payload.assign(bytes.begin() + static_cast<std::ptrdiff_t>(from + net::frame_header_size), bytes.end());
			return net::preload_response::deserialize(one);
		};
		const auto write_behind = [&sim](const net::preload_request& request)
		{ sim.m_character_last_write[static_cast<std::int64_t>(request.character_id)] = ++sim.m_write_serial; };
		const std::size_t reads_at_start = rig.writer.self_test_outgoing_reads(job_preload).size();

		const net::preload_request once = request_for("reread-once", 0);
		sim.defer_preload(test_link, once, 0);
		const std::uint64_t first_barrier = sim.m_write_serial;
		write_behind(once);
		const std::size_t mark_once = link.queued_bytes().size();
		sim.answer_preload(test_link, once, first_barrier, 0, read_back());
		const bool read_again = rig.writer.self_test_outgoing_reads(job_preload).size() == reads_at_start + 2 &&
		                        sim.m_deferred_preloads.contains(once.ticket) &&
		                        !sim.m_pending.has_character(reread_character) && link.queued_bytes().size() == mark_once;
		sim.answer_preload(test_link, once, sim.m_write_serial, 1, read_back());
		const std::optional<net::preload_response> once_answer = answered(mark_once);
		const bool reserved_after = once_answer.has_value() && once_answer->result == net::preload_result::ok &&
		                            once_answer->ticket == once.ticket && sim.m_pending.has_character(reread_character) &&
		                            !sim.m_deferred_preloads.contains(once.ticket);
		sim.m_pending.cancel(once.ticket);

		const net::preload_request capped = request_for("reread-capped", 1);
		sim.defer_preload(test_link, capped, preload_rereads_max);
		const std::uint64_t last_barrier = sim.m_write_serial;
		write_behind(capped);
		const std::size_t reads_capped = rig.writer.self_test_outgoing_reads(job_preload).size();
		const std::size_t mark_capped = link.queued_bytes().size();
		sim.answer_preload(test_link, capped, last_barrier, preload_rereads_max, read_back());
		const std::optional<net::preload_response> capped_answer = answered(mark_capped);
		const bool refused_at_cap = capped_answer.has_value() &&
		                            capped_answer->result == net::preload_result::server_error &&
		                            !sim.m_pending.has_character(reread_character + 1) &&
		                            !sim.m_deferred_preloads.contains(capped.ticket) &&
		                            rig.writer.self_test_outgoing_reads(job_preload).size() == reads_capped;

		// a cancel or a closed link while the second read is queued: nothing reserved, nothing read again
		const net::preload_request cancelled = request_for("reread-cancelled", 2);
		const net::preload_request orphaned = request_for("reread-orphaned", 3);
		sim.defer_preload(test_link, cancelled, 1);
		sim.defer_preload(closed_link, orphaned, 1);
		const std::uint64_t pair_barrier = sim.m_write_serial;
		write_behind(cancelled);
		write_behind(orphaned);
		sim.m_deferred_preloads.erase(cancelled.ticket); // route_preload_cancel
		const std::size_t reads_pair = rig.writer.self_test_outgoing_reads(job_preload).size();
		const std::size_t mark_pair = link.queued_bytes().size();
		sim.answer_preload(test_link, cancelled, pair_barrier, 1, read_back());
		sim.answer_preload(closed_link, orphaned, pair_barrier, 1, read_back());
		const bool dropped = rig.writer.self_test_outgoing_reads(job_preload).size() == reads_pair &&
		                     link.queued_bytes().size() == mark_pair && !sim.m_deferred_preloads.contains(orphaned.ticket) &&
		                     !sim.m_pending.has_character(reread_character + 2) &&
		                     !sim.m_pending.has_character(reread_character + 3);
		sim.m_peers.clear();
		check(read_again && reserved_after && refused_at_cap && dropped,
		      "preload: written behind its read, it is read again and answered from that read; past preload_rereads_max "
		      "it is refused as server_error; a cancel or a closed link while queued reserves nothing");
		return check.ok();
	}

	// HB-0892 / HB-0893: the boot settles every holder of a type whose coverage changed, read through a row source. Three
	// whole boots over a scripted store, each boot unit landed on it before the next.
	bool world_runtime::self_test_ledger_boot(hb::shared::db::database& world, map_service& maps)
	{
		using hb::shared::db::schema_kind;
		using hb::shared::db::value;
		namespace game = hb::shared::game;
		namespace net = hb::shared::net;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr int turn_id = self_test_ids::ledger_turn_id;      // stackable at the first boot, whole at the third
		constexpr int turn_stack = 20;
		constexpr std::int64_t opened_before = 1'000'000;
		constexpr std::int64_t row_id_floor = 887500;
		constexpr std::int64_t letter_floor = 88750;
		constexpr std::int64_t roomy_character = 9875; // holds the bag stack and the letter
		constexpr std::int64_t full_character = 9876;  // one row short of the bag bound
		constexpr std::int64_t account = 875;
		constexpr std::int64_t bag_row_id = 887401;
		constexpr std::int64_t storage_row_id = 887402;
		constexpr std::int64_t letter_row_id = 887403;
		constexpr std::int64_t full_row_id = 887404;
		constexpr std::int64_t filler_row_id = 8'875'000; // and up: clear of the row ids the boot mints from row_id_floor
		constexpr std::int64_t letter_id = 88741;
		constexpr std::int64_t pool_row = 88742;
		constexpr std::int64_t bag_units = 5;
		constexpr std::int64_t storage_units = 3;
		constexpr std::int64_t letter_units = 5;  // 1 row + 3 split in place (gold takes a slot) + 1 mailed
		constexpr std::int64_t letter_gold = 100;
		constexpr std::int64_t pool_units = 4;
		constexpr std::int64_t full_units = 5;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		check(rig.loaded && field.has_value(), "ledger boot: the catalogs load");
		if (!rig.loaded || !field.has_value())
		{
			return check.ok();
		}
		world_runtime& sim = *rig.sim;
		const auto gold_id = static_cast<std::int64_t>(rig.items.gold_item_id());
		item_definition turning;
		turning.id = turn_id;
		turning.item_name = "ledger_boot_test_item";
		turning.item_type = static_cast<int>(game::item_type::resource);
		turning.max_stack = turn_stack;
		rig.items.self_test_define(turning);
		check(sim.m_item_ids.self_test_seed(row_id_floor) && sim.m_mail_letter_ids.seed(letter_floor), "ledger boot: ids seeded");

		memory_row_store store;
		const auto put = [&store](schema_kind schema, std::string_view table, hb::shared::db::fields values,
		                          std::string_view key)
		{
			const value id = values.at(std::string(key));
			store.apply(write_op{write_kind::insert, schema, std::string(table), std::move(values), {{std::string(key), id}}});
		};
		// S6 as an earlier boot left it: every stackable type but the test's
		for (const auto& [item_id, def] : rig.items.definitions())
		{
			if (stack_cap(def) != 1 && item_id != turn_id)
			{
				put(schema_kind::player, stack_ledger_types_table,
				    {{"item_id", static_cast<std::int64_t>(item_id)}, {"opened_at", opened_before}}, "item_id");
			}
		}
		const auto item_row = [&put](std::int64_t row_id, std::optional<std::int64_t> character, std::int64_t item_id,
		                             std::int64_t quantity, game::item_location location, std::optional<std::int64_t> letter)
		{
			put(schema_kind::player, player_items_table,
			    {{"id", row_id}, {"account_id", account},
			     {"character_id", character.has_value() ? value{*character} : value{nullptr}},
			     {"item_id", item_id}, {"quantity", quantity}, {"location", static_cast<std::int64_t>(location)},
			     {"worn_slot", std::int64_t{0}}, {"mail_letter_id", letter.has_value() ? value{*letter} : value{nullptr}},
			     {"pos_x", std::int64_t{1}}, {"pos_y", std::int64_t{1}}, {"pos_z", std::int64_t{0}},
			     {"current_durability", nullptr}, {"usage_count", std::int64_t{0}}, {"is_soulbound", std::int64_t{0}},
			     {"color_id", std::int64_t{0}}, {"obtained_when", std::int64_t{1}}, {"affix_id", nullptr}},
			    "id");
		};
		const auto pool = [&put](std::int64_t id, std::int64_t item_id, std::int64_t quantity)
		{
			put(schema_kind::gamedata, buyback_history_table,
			    {{"id", id}, {"item_id", item_id}, {"quantity", quantity}, {"affix_id", nullptr}, {std::string(item_provenance_link), nullptr}},
			    "id");
		};
		item_row(bag_row_id, roomy_character, turn_id, bag_units, game::item_location::inventory, std::nullopt);
		item_row(storage_row_id, std::nullopt, turn_id, storage_units, game::item_location::storage, std::nullopt);
		item_row(letter_row_id, roomy_character, turn_id, letter_units, game::item_location::mail, letter_id);
		put(schema_kind::player, mail_letters_table,
		    {{"id", letter_id}, {"recipient_character_id", roomy_character}, {"gold", letter_gold}}, "id");
		pool(pool_row, turn_id, pool_units);
		item_row(full_row_id, full_character, turn_id, full_units, game::item_location::inventory, std::nullopt);
		const auto bound = static_cast<std::int64_t>(net::max_inventory_items);
		for (std::int64_t filler = 0; filler < bound - 2; ++filler)
		{
			item_row(filler_row_id + filler, full_character, gold_id, 1, game::item_location::inventory, std::nullopt);
		}

		// Each boot's unit landed whole; the count of units, to see whether a boot wrote anything.
		const auto boot_units = [&rig]()
		{
			std::vector<write_unit> found;
			for (write_unit& unit : rig.writer.self_test_outgoing_units())
			{
				if (unit.label == unit_ledger_open)
				{
					found.push_back(std::move(unit));
				}
			}
			return found;
		};
		const auto land_last = [&store, &boot_units]()
		{
			const std::vector<write_unit> units = boot_units();
			if (units.empty())
			{
				return false;
			}
			for (const write_op& op : units.back().ops)
			{
				store.apply(unshaped(op));
			}
			return true;
		};
		const auto stored_balance_of = [&store](ledger_holder kind, std::int64_t holder, std::int64_t item_id)
		{
			const auto rows = store.select(schema_kind::player, std::string(stack_balances_table), {"quantity"},
			                               {{"holder_kind", static_cast<std::int64_t>(kind)}, {"holder_id", holder},
			                                {"item_id", item_id}});
			return rows.has_value() && !rows->empty() ? (*rows)[0].int64(0) : std::int64_t{0};
		};
		const auto rows_of = [&store](hb::shared::db::where condition)
		{
			condition["item_id"] = std::int64_t{turn_id};
			const std::vector<std::string> columns{"id", "quantity", std::string(item_provenance_link)};
			return store.select(schema_kind::player, std::string(player_items_table), columns, condition)
			    .value_or(hb::shared::db::row_set(columns));
		};

		// --- 1. the type joins (max_stack 1 -> 20): every offline holder opens with what it holds ---
		const bool joined = sim.boot_stack_ledger(store) && sim.m_ledger_joined == std::set<std::int64_t>{turn_id} &&
		                    land_last();
		check(joined && stored_balance_of(ledger_holder::bag, roomy_character, turn_id) == bag_units &&
		          stored_balance_of(ledger_holder::bag, full_character, turn_id) == full_units &&
		          stored_balance_of(ledger_holder::storage, account, turn_id) == storage_units &&
		          stored_balance_of(ledger_holder::letter, letter_id, turn_id) == letter_units &&
		          stored_balance_of(ledger_holder::buyback, pool_row, turn_id) == pool_units &&
		          stored_balance_of(ledger_holder::world_source, static_cast<std::int64_t>(ledger_source::opening), turn_id) ==
		              bag_units + full_units + storage_units + letter_units + pool_units,
		      "ledger boot: a type joining opens the offline bag, storage, letter and buy-back holders from the opening "
		      "source, in the boot's own unit with its S6 row");

		// --- 2. the next boot changes nothing: every holder is opened, so nothing reopens ---
		const std::size_t units_before = boot_units().size();
		const bool rebooted = sim.boot_stack_ledger(store);
		const std::vector<write_unit> after = boot_units();
		const bool wrote_balances =
			after.size() > units_before && std::ranges::any_of(after.back().ops, [](const write_op& op)
			                                                   { return unshaped(op).table == stack_balances_table; });
		check(rebooted && sim.m_ledger_joined.empty() && !wrote_balances,
		      "ledger boot: the boot after opens nothing");

		// --- 3. the type is made whole again (20 -> 1): its rows are recorded and split within each holder's room ---
		turning.max_stack = 1;
		rig.items.self_test_define(turning);
		const bool made_whole = sim.boot_stack_ledger(store) &&
		                        sim.m_whole_since_boot == std::set<std::int64_t>{turn_id} && land_last();
		const auto all_single = [&rows_of]()
		{
			const hb::shared::db::row_set rows = rows_of({});
			bool single = !rows.empty();
			for (const hb::shared::db::row_set::row_view row : rows)
			{
				single = single && row.int64(1) == 1;
			}
			return single;
		};
		const auto all_recorded = [&store, &rows_of]()
		{
			for (const hb::shared::db::row_set::row_view row : rows_of({}))
			{
				// HB-0898: each row links its own provenance row
				constexpr hb::shared::db::column_index link_at = 2;
				if (row.is_null(link_at))
				{
					return false;
				}
				const auto found = store.select(schema_kind::player, std::string(item_provenance_table), {"id"},
				                                {{std::string(item_provenance_key), row.int64(link_at)}});
				if (!found.has_value() || found->empty())
				{
					return false;
				}
			}
			return true;
		};
		const auto overflow = store.select(schema_kind::player, std::string(mail_letters_table), {"id"},
		                                   {{"recipient_character_id", full_character}});
		const std::int64_t overflow_letter = overflow.has_value() && overflow->size() == 1 ? (*overflow)[0].int64(0) : 0;
		const auto in_location = [](game::item_location location) { return static_cast<std::int64_t>(location); };
		check(made_whole && all_single() && all_recorded() &&
		          store.select(schema_kind::player, std::string(stack_ledger_types_table), {"item_id"},
		                       {{"item_id", std::int64_t{turn_id}}})
		              .value_or(hb::shared::db::row_set({"item_id"}))
		              .empty() &&
		          rows_of({{"character_id", roomy_character}, {"location", in_location(game::item_location::inventory)}})
		                  .size() == static_cast<std::size_t>(bag_units) &&
		          rows_of({{"account_id", account}, {"location", in_location(game::item_location::storage)}}).size() ==
		              static_cast<std::size_t>(storage_units) &&
		          rows_of({{"mail_letter_id", letter_id}}).size() == net::max_mail_attachments - 1,
		      "ledger boot: a type made whole leaves S6; every row of it is one unit with its provenance, the bag stack, "
		      "the storage stack and the letter's stack split where they stood (the letter's gold takes one of its 5 slots)");
		const auto roomy_letters = store.select(schema_kind::player, std::string(mail_letters_table), {"id"},
		                                       {{"recipient_character_id", roomy_character}});
		const bool one_mailed = roomy_letters.has_value() && roomy_letters->size() == 2 &&
		                        rows_of({{"mail_letter_id", (*roomy_letters)[1].int64(0)}}).size() == 1;
		check(one_mailed, "ledger boot: the letter's unit with no slot left arrives in a system letter of its own");
		check(rows_of({{"character_id", full_character}, {"location", in_location(game::item_location::inventory)}})
		                  .size() == 2 &&
		          overflow_letter != 0 &&
		          rows_of({{"mail_letter_id", overflow_letter}}).size() == static_cast<std::size_t>(full_units - 2) &&
		          rows_of({{"mail_letter_id", overflow_letter}}).size() <= net::max_mail_attachments,
		      "ledger boot: a bag one row short of the snapshot's bound takes one unit; the rest arrive in a system letter "
		      "of at most 5 attachments, one unit each");
		return check.ok();
	}

} // namespace hb::server

#endif
