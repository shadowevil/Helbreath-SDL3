#include "world_runtime.h"
#include "world_runtime_self_test_ids.h"

#include "persistence_player.h"
#include "recipe_catalog.h"

#include "shared/game/item.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

// HB-0845: a refused grant, craft or removal leaves memory as the database kept it. A memory_row_store stands in for
// the database: a refused unit never lands, every later unit (the refusal's fix included) lands whole, and after each
// refusal the bag in memory is compared row by row with the store. Debug builds only.

#ifdef DEF_CLAUDE_TESTING

namespace hb::server
{

	bool world_runtime::self_test_refusals(hb::shared::db::database& world, map_service& maps)
	{
		namespace net = hb::shared::net;
		namespace game = hb::shared::game;
		using hb::shared::db::schema_kind;
		using hb::shared::db::value;
		hb::shared::util::self_test_checks check;
		constexpr int field_half = 4;
		constexpr std::int64_t character = 98451;
		constexpr std::int64_t account = 8451;
		constexpr std::int64_t row_id_floor = 845000;
		constexpr int ore_id = self_test_ids::refusals_ore_id;     // a stack
		constexpr int trinket_id = self_test_ids::refusals_trinket_id; // whole
		constexpr int ore_stack = 50;
		constexpr std::uint64_t ore_row = 845101;
		constexpr std::uint64_t gold_row = 845102;
		constexpr std::uint32_t ore_held = 10;
		constexpr std::uint32_t gold_held = 1000;
		constexpr int ore_granted = 5;
		constexpr int ore_later = 3;
		constexpr int trinkets_granted = 2;
		constexpr std::int64_t gold_granted = 100;
		constexpr std::int64_t level_gold = 50;
		constexpr int recipe_ore = 2;

		self_test_rig rig(world, maps);
		const std::optional<self_test_field> field = self_test_clear_field(maps, field_half);
		const item_definition* gold_def = rig.items.definition_of(rig.items.gold_item_id());
		check(rig.loaded && field.has_value() && gold_def != nullptr, "refusals: the catalogs load, a map is clear, gold exists");
		if (!rig.loaded || !field.has_value() || gold_def == nullptr)
		{
			return check.ok();
		}
		item_definition ore;
		ore.id = ore_id;
		ore.item_name = "refusal_test_ore";
		ore.item_type = static_cast<int>(game::item_type::resource);
		ore.max_stack = ore_stack;
		rig.items.self_test_define(ore);
		item_definition trinket;
		trinket.id = trinket_id;
		trinket.item_name = "refusal_test_trinket";
		trinket.item_type = static_cast<int>(game::item_type::resource);
		rig.items.self_test_define(trinket);
		world_runtime& sim = *rig.sim;
		check(sim.m_item_ids.self_test_seed(row_id_floor), "refusals: the item id sequences seeded");
		client_session& player = sim.self_test_enter_player(static_cast<std::uint32_t>(character), character,
		                                                    field->identity, field->centre.x, field->centre.y);
		player.account_id = account;
		player.name = "Refuser";

		// --- the database: the player's two rows, as memory holds them ---
		memory_row_store store;
		const auto hold = [&](std::uint64_t row_id, const item_definition& def, std::uint32_t quantity)
		{
			net::inventory_item row;
			row.id = row_id;
			row.item_id = static_cast<std::uint32_t>(def.id);
			row.quantity = quantity;
			row.location = location_inventory;
			player.inventory.push_back(row);
			store.apply(write_op{write_kind::insert, schema_kind::player, std::string(player_items_table),
			                     {{"id", static_cast<std::int64_t>(row_id)}, {"account_id", account},
			                      {"character_id", character}, {"item_id", static_cast<std::int64_t>(def.id)},
			                      {"quantity", static_cast<std::int64_t>(quantity)}, {"location", std::int64_t{0}},
			                      {"current_durability", std::int64_t{0}}},
			                     {{"id", static_cast<std::int64_t>(row_id)}}});
		};
		hold(ore_row, ore, ore_held);
		hold(gold_row, *gold_def, gold_held);
		const auto land = [&store](const write_unit& unit)
		{
			for (const write_op& op : unit.ops)
			{
				store.apply(unshaped(op));
			}
		};
		std::size_t seen = rig.writer.self_test_outgoing_units().size();
		// Every unit queued since the last call, in queue order.
		const auto queued = [&rig, &seen]()
		{
			std::vector<write_unit> all = rig.writer.self_test_outgoing_units();
			std::vector<write_unit> fresh(std::make_move_iterator(all.begin() + static_cast<std::ptrdiff_t>(seen)),
			                              std::make_move_iterator(all.end()));
			seen = all.size();
			return fresh;
		};
		// The worker refuses `unit`: its ledger hook, then its own handler; whatever that queues lands.
		const auto refuse = [&](const write_unit& unit)
		{
			sim.undo_ledger_postings(unit.ledger);
			if (unit.on_refused)
			{
				unit.on_refused();
			}
			for (const write_unit& fix : queued())
			{
				land(fix);
			}
			return static_cast<bool>(unit.on_refused);
		};
		// memory == the database: the same rows with the same quantities
		const auto matches_store = [&]()
		{
			const std::optional<hb::shared::db::row_set> rows =
				store.select(schema_kind::player, std::string(player_items_table), {"id", "quantity"},
				             {{"character_id", character}});
			if (!rows.has_value())
			{
				return false;
			}
			std::map<std::int64_t, std::int64_t> stored;
			for (std::size_t at = 0; at < rows->size(); ++at)
			{
				stored[std::get<std::int64_t>((*rows)[at].cell(0))] = std::get<std::int64_t>((*rows)[at].cell(1));
			}
			std::map<std::int64_t, std::int64_t> held;
			for (const net::inventory_item& row : player.inventory)
			{
				held[static_cast<std::int64_t>(row.id)] = row.quantity;
			}
			return stored == held;
		};
		const auto units_of = [&player](int item_id)
		{
			std::int64_t units = 0;
			for (const net::inventory_item& row : player.inventory)
			{
				units += static_cast<int>(row.item_id) == item_id ? row.quantity : 0;
			}
			return units;
		};
		const auto only = [](std::vector<write_unit> units, std::string_view label) -> std::optional<write_unit>
		{
			std::optional<write_unit> found;
			for (write_unit& unit : units)
			{
				if (unit.label == label)
				{
					found = std::move(unit);
				}
			}
			return found;
		};
		check(matches_store(), "refusals: memory and the database start equal");

		// --- 1. a GM grant topping up a stack, refused ---
		static_cast<void>(sim.give_item(character, ore_id, ore_granted));
		const std::optional<write_unit> topped = only(queued(), unit_world_control_grant);
		const bool topped_watched = topped.has_value() && refuse(*topped);
		check(topped_watched && units_of(ore_id) == ore_held && matches_store(),
		      "refusals: a refused GM grant into a held stack takes the units back out; memory matches the database");

		// --- 2. a GM grant minting whole rows (and their provenance), refused ---
		const std::size_t rows_before = player.inventory.size();
		static_cast<void>(sim.give_item(character, trinket_id, trinkets_granted));
		const std::optional<write_unit> minted = only(queued(), unit_world_control_grant);
		const bool minted_grew = player.inventory.size() == rows_before + trinkets_granted;
		const bool minted_watched = minted.has_value() && refuse(*minted);
		check(minted_grew && minted_watched && player.inventory.size() == rows_before && units_of(trinket_id) == 0 &&
		          matches_store(),
		      "refusals: a refused GM grant of whole items drops the rows it minted");

		// --- 3. a later unit lands on top of the refused one: only the refused delta leaves ---
		static_cast<void>(sim.give_item(character, ore_id, ore_granted));
		const std::optional<write_unit> first = only(queued(), unit_world_control_grant);
		static_cast<void>(sim.give_item(character, ore_id, ore_later));
		const std::optional<write_unit> second = only(queued(), unit_world_control_grant);
		if (second.has_value())
		{
			land(*second); // absolute: it wrote 10 + 5 + 3
		}
		const bool first_watched = first.has_value() && second.has_value() && refuse(*first);
		check(first_watched && units_of(ore_id) == ore_held + ore_later && matches_store(),
		      "refusals: a grant refused after a later one landed takes back only its own units, and the fix writes the "
		      "stack the later one should have");

		// --- 4. a GM gold grant, refused ---
		static_cast<void>(sim.give_gold(character, gold_granted));
		const std::optional<write_unit> gold_grant = only(queued(), unit_world_control_grant);
		const bool gold_watched = gold_grant.has_value() && refuse(*gold_grant);
		check(gold_watched && sim.player_gold(player) == gold_held && matches_store(),
		      "refusals: a refused GM gold grant leaves the purse as the database holds it");

		// --- 5. a GM removal of a whole stack, refused: the row comes back ---
		std::vector<item_row_change> taken_rows;
		const int taken = sim.take_item(character, ore_id, static_cast<int>(units_of(ore_id)), taken_rows);
		const std::optional<write_unit> removal = only(queued(), unit_item_remove);
		const bool removal_took = taken > 0 && units_of(ore_id) == 0;
		const bool removal_watched = removal.has_value() && refuse(*removal);
		check(removal_took && removal_watched && units_of(ore_id) == ore_held + ore_later && matches_store(),
		      "refusals: a refused GM removal puts the row it took back in the bag");

		// --- 6. level gold, refused ---
		sim.pay_level_gold(player, level_gold, false);
		const std::optional<write_unit> paid = only(queued(), unit_level_gold);
		const bool paid_watched = paid.has_value() && refuse(*paid);
		check(paid_watched && sim.player_gold(player) == gold_held && matches_store(),
		      "refusals: refused level gold leaves the purse");

		// --- 7. a craft (inputs and output in one unit, as cooking and alchemy build it), refused ---
		recipe_definition recipe;
		recipe.id = trinket_id;
		recipe.inputs = {recipe_item{.item_id = ore_id, .qty = recipe_ore}};
		recipe.outputs = {recipe_item{.item_id = trinket_id, .qty = 1}};
		const std::int64_t ore_before_craft = units_of(ore_id);
		write_unit craft = atomic_unit(unit_cook);
		const hb::shared::util::unix_seconds stamp = hb::shared::util::now_unix_seconds();
		const bag_mark before_craft = sim.mark_bag(player);
		sim.take_recipe_inputs(player, recipe, stamp, craft);
		sim.grant_recipe_outputs(player, recipe, stamp, craft, item_origin_kind::cooking);
		const bool crafted = units_of(ore_id) == ore_before_craft - recipe_ore && units_of(trinket_id) == 1;
		sim.undo_bag_on_refusal(craft, player, before_craft);
		const bool craft_watched = refuse(craft);
		check(crafted && craft_watched && units_of(ore_id) == ore_before_craft && units_of(trinket_id) == 0 &&
		          matches_store(),
		      "refusals: a refused craft gives its inputs back and takes its output");

		// --- 7b. a spell learn, refused: the gold comes back and the spell is forgotten ---
		const spell_definition* taught = nullptr;
		for (const auto& [spell_id, definition] : rig.spells.definitions())
		{
			if (taught == nullptr || spell_id < taught->id)
			{
				taught = &definition; // the lowest id: the same spell every run
			}
		}
		constexpr std::int64_t spell_cost = 300;
		const std::size_t learn_mark = player.conn.queued_bytes().size();
		const bool learned = taught != nullptr && sim.grant_spell(player, *taught, spell_cost);
		const std::optional<write_unit> learn_unit = only(queued(), unit_spell_learn);
		const bool charged =
			learned && sim.player_gold(player) == gold_held - spell_cost && sim.knows_spell(player, taught->id);
		const bool learn_watched = learn_unit.has_value() && refuse(*learn_unit);
		bool told = false;
		for (const net::message& sent : self_test_queued_messages(player, learn_mark))
		{
			told = told || net::spell_forgotten::deserialize(sent).has_value();
		}
		check(charged && learn_watched && sim.player_gold(player) == gold_held && !sim.knows_spell(player, taught->id) &&
		          told && matches_store(),
		      "refusals: a refused spell learn gives the gold back and forgets the spell (spell_forgotten sent)");

		// --- 7b2. the review's drop: Q held, a grant of N still to land, a drop of Q+N - refused until it settles ---
		{
			sim.m_self_test_units_settle_at_once = false; // the hold as the world runs it
			scripted_persistence_backend settle_backend(std::vector<scripted_persistence_backend::scripted_failure>{});
			// every settle barrier queued since the last run (a refusal's fix holds behind its own), run as the worker
			// runs a read and applied as the tick applies it
			std::size_t settles_run = rig.writer.self_test_outgoing_reads(job_starter_grant_settle).size();
			const auto run_settle = [&rig, &settle_backend, &settles_run]()
			{
				const std::vector<read_job> barriers = rig.writer.self_test_outgoing_reads(job_starter_grant_settle);
				if (barriers.size() == settles_run)
				{
					return false;
				}
				for (std::size_t at = settles_run; at < barriers.size(); ++at)
				{
					const persistence_completion settled = settle_backend.run_read(barriers[at].work);
					if (settled)
					{
						settled();
					}
				}
				settles_run = barriers.size();
				return true;
			};
			const std::int64_t ore_q = units_of(ore_id);
			static_cast<void>(queued());
			static_cast<void>(sim.give_item(character, ore_id, ore_granted));
			const std::optional<write_unit> unsettled = only(queued(), unit_world_control_grant);
			const bool held_behind = player.starter_grants_pending == 1;
			const std::size_t piles = sim.m_ground_items.size();
			sim.handle_drop(player, net::drop_item_request{.row_id = ore_row,
			                                               .quantity = static_cast<std::uint32_t>(ore_q + ore_granted)});
			const bool drop_refused = sim.m_ground_items.size() == piles && units_of(ore_id) == ore_q + ore_granted &&
			                          !only(queued(), unit_drop).has_value();
			// the grant is refused, then its settle barrier runs: memory is the database's, and the hold lifts
			const bool undone = unsettled.has_value() && refuse(*unsettled) && units_of(ore_id) == ore_q && matches_store();
			const bool settled = run_settle() && player.starter_grants_pending == 0;
			sim.handle_drop(player, net::drop_item_request{.row_id = ore_row, .quantity = static_cast<std::uint32_t>(ore_q)});
			const std::optional<write_unit> real_drop = only(queued(), unit_drop);
			const bool only_q_dropped = real_drop.has_value() && sim.m_ground_items.size() == piles + 1 &&
			                            sim.m_ground_items.back().quantity == ore_q && units_of(ore_id) == 0;
			if (real_drop.has_value())
			{
				land(*real_drop);
			}
			sim.m_self_test_units_settle_at_once = true;
			check(held_behind && drop_refused && undone && settled && only_q_dropped && matches_store(),
			      "refusals (HB-0845): with a grant of N still to land, a drop of Q+N is refused (nothing leaves the bag); "
			      "the grant refused and settled, only the Q the database holds can be dropped - never a pile of Q+N");
			// the dropped units back into the bag row for the tests below, as memory and the store
			hold(ore_row, ore, static_cast<std::uint32_t>(ore_q));
			std::erase_if(sim.m_ground_items, [](const ground_item& pile) { return pile.item_id == ore_id; });
		}

		// --- 7c. the database out of reach past persistence.economy_pause_seconds: trades answer "try again" ---
		{
			const auto notices_since = [&player](std::size_t mark)
			{
				std::vector<std::uint16_t> codes;
				for (const net::message& sent : self_test_queued_messages(player, mark))
				{
					if (const std::optional<net::action_notice> notice = net::action_notice::deserialize(sent))
					{
						codes.push_back(notice->code);
					}
				}
				return codes;
			};
			const auto told_try_again = [](const std::vector<std::uint16_t>& codes)
			{
				return std::ranges::find(codes, static_cast<std::uint16_t>(net::notice_code::try_again_later)) != codes.end();
			};
			constexpr double just_out = 1.0;
			const double long_out = sim.m_economy_pause_seconds + 1.0;
			sim.m_forced_offline_seconds = just_out;
			const bool brief_outage_trades = !sim.economy_paused(player, "test");
			sim.m_forced_offline_seconds = sim.m_economy_pause_seconds;
			const bool at_the_bound_pauses = sim.economy_paused(player, "test");
			sim.m_forced_offline_seconds = long_out;
			static_cast<void>(queued());
			std::size_t mark = player.conn.queued_bytes().size();
			const std::int64_t ore_before_drop = units_of(ore_id);
			sim.handle_drop(player, net::drop_item_request{.row_id = ore_row, .quantity = 1});
			const bool drop_paused = told_try_again(notices_since(mark)) && units_of(ore_id) == ore_before_drop &&
			                         !only(queued(), unit_drop).has_value();
			sim.m_forced_offline_seconds = just_out;
			sim.handle_drop(player, net::drop_item_request{.row_id = ore_row, .quantity = 1});
			const std::optional<write_unit> dropped = only(queued(), unit_drop);
			const bool drop_resumes = dropped.has_value() && units_of(ore_id) == ore_before_drop - 1;
			if (dropped.has_value())
			{
				land(*dropped);
			}
			sim.m_forced_offline_seconds = long_out;
			mark = player.conn.queued_bytes().size();
			const std::size_t piles = sim.m_ground_items.size();
			sim.handle_pickup(player, net::pickup_request{});
			const bool pickup_paused = told_try_again(notices_since(mark)) && sim.m_ground_items.size() == piles &&
			                           units_of(ore_id) == ore_before_drop - 1 && !only(queued(), unit_pickup).has_value();
			// Possession's remote pickup goes through the same take: it waits too
			std::string possessed;
			const bool possession_paused =
				!sim.take_top_ground_item(player, player.map_id, player.entity.tile_x(), player.entity.tile_y(), true,
				                          possessed) &&
				sim.m_ground_items.size() == piles && !only(queued(), unit_pickup).has_value();
			sim.m_forced_offline_seconds.reset();
			check(brief_outage_trades && at_the_bound_pauses && drop_paused && drop_resumes && pickup_paused &&
			          possession_paused,
			      "refusals (HB-0845): past persistence.economy_pause_seconds out of reach a drop and a pickup answer "
			      "try_again_later and change nothing (Possession's remote take too); a shorter outage trades as usual");
		}

		// --- 7d. a refusal whose fix is refused too: taken again in a retry, or out of play - never a copy ---
		{
			// a grant the database refuses, yet a later absolute write carried it there: the store holds Q+N
			const std::int64_t ore_q = units_of(ore_id);
			static_cast<void>(queued());
			static_cast<void>(sim.give_item(character, ore_id, ore_granted));
			const std::optional<write_unit> carried = only(queued(), unit_world_control_grant);
			if (carried.has_value())
			{
				land(*carried);
				sim.undo_ledger_postings(carried->ledger);
				carried->on_refused();
			}
			const std::optional<write_unit> lowering = only(queued(), unit_refusal_fix);
			const bool lowering_guarded = lowering.has_value() && lowering->holds_items && lowering->atomic &&
			                              static_cast<bool>(lowering->on_refused) && units_of(ore_id) == ore_q;
			std::optional<write_unit> lowering_retry;
			if (lowering_guarded)
			{
				sim.undo_ledger_postings(lowering->ledger);
				lowering->on_refused(); // the fix is refused: the store still holds Q+N
				lowering_retry = only(queued(), unit_refusal_fix);
			}
			const bool still_high = !matches_store();
			const bool retried = lowering_retry.has_value() && lowering_retry->holds_items && units_of(ore_id) == ore_q;
			if (lowering_retry.has_value())
			{
				land(*lowering_retry);
			}
			check(lowering_guarded && still_high && retried && matches_store(),
			      "refusals (HB-0845): a refused grant's fix holds the bag; refused too, its absolute write is queued again "
			      "(held) and lands the stack the database should hold");

			// the review's case: the fix lowers the stack to Q, the player spends some and logs out (the save writes
			// what is left), then the fix is refused - the retry must not write the fix's older Q back
			{
				constexpr std::uint32_t spent = 4;
				static_cast<void>(sim.give_item(character, ore_id, ore_granted));
				const std::optional<write_unit> carried_again = only(queued(), unit_world_control_grant);
				if (carried_again.has_value())
				{
					land(*carried_again);
					sim.undo_ledger_postings(carried_again->ledger);
					carried_again->on_refused();
				}
				const std::optional<write_unit> stale_fix = only(queued(), unit_refusal_fix);
				const auto ore_held_row = std::ranges::find(player.inventory, ore_row, &net::inventory_item::id);
				const bool lowered = stale_fix.has_value() && ore_held_row != player.inventory.end() &&
				                     ore_held_row->quantity == static_cast<std::uint32_t>(ore_q);
				const std::uint32_t left_at_logout = static_cast<std::uint32_t>(ore_q) - spent;
				if (lowered)
				{
					ore_held_row->quantity = left_at_logout; // shot or drunk: ungated, nothing persistent made
					store.apply(unshaped(
						item_row_update(ore_row, {{"quantity", static_cast<std::int64_t>(left_at_logout)}}))); // the logout save
				}
				const std::int64_t logged_in_as = player.character_id;
				constexpr std::int64_t nobody_online = character + 1; // logged out: no session holds the character
				player.character_id = nobody_online;
				if (stale_fix.has_value() && stale_fix->on_refused)
				{
					sim.undo_ledger_postings(stale_fix->ledger);
					stale_fix->on_refused();
				}
				const std::optional<write_unit> stale_retry = only(queued(), unit_refusal_fix);
				player.character_id = logged_in_as;
				check(lowered && !stale_retry.has_value() && matches_store() && units_of(ore_id) == left_at_logout,
				      "refusals (HB-0845): a correction refused after its character logged out writes nothing: the "
				      "logout save's stack stands, never the fix's older snapshot");
				if (ore_held_row != player.inventory.end())
				{
					ore_held_row->quantity = static_cast<std::uint32_t>(ore_q); // back to Q, memory and store
					store.apply(unshaped(item_row_update(ore_row, {{"quantity", ore_q}})));
				}
			}

			// a fix that gives units back (deposit_bag_units, as a refused buy-back, letter or warehouse refund builds
			// it), refused too: what it gave leaves play, and none of it can leave the bag
			const bag_mark refund_mark = sim.mark_bag(player);
			write_unit refund = atomic_unit(unit_refusal_fix);
			const std::int64_t unpaid = sim.deposit_bag_units(character, account, trinket, trinkets_granted, refund);
			sim.guard_correction(refund, refund_mark);
			const auto refunded_row = std::ranges::find(player.inventory, static_cast<std::uint32_t>(trinket_id),
			                                            &net::inventory_item::item_id);
			const std::uint64_t refunded_row_id = refunded_row != player.inventory.end() ? refunded_row->id : 0;
			const bool refunded = unpaid == 0 && units_of(trinket_id) == trinkets_granted && refunded_row_id != 0 &&
			                      refund.holds_items && refund.atomic && static_cast<bool>(refund.on_refused);
			if (refund.on_refused)
			{
				sim.undo_ledger_postings(refund.ledger);
				refund.on_refused(); // the database refuses the refund
			}
			static_cast<void>(queued());
			const std::size_t piles = sim.m_ground_items.size();
			sim.handle_drop(player, net::drop_item_request{.row_id = refunded_row_id, .quantity = 1});
			const bool out_of_play = units_of(trinket_id) == 0 && sim.m_ground_items.size() == piles &&
			                         !only(queued(), unit_drop).has_value();
			check(refunded && out_of_play && matches_store(),
			      "refusals (HB-0845): a refund fix holds the bag; refused too, the rows it gave leave play (a loss logged "
			      "at ERROR, never a copy), cannot be dropped, and memory matches the database");
		}

		// --- 8. a refusal after the holder left changes nothing in memory (the next load reads the database) ---
		static_cast<void>(sim.give_item(character, ore_id, ore_granted));
		const std::optional<write_unit> left_grant = only(queued(), unit_world_control_grant);
		std::vector<bag_row_change> changes = bag_changes_since(sim.mark_bag(player), player);
		sim.withdraw_bag_changes(character + 1, changes); // nobody of that id is online
		check(left_grant.has_value() && changes.empty() && queued().empty(),
		      "refusals: a withdrawal for a character not online writes nothing");
		return check.ok();
	}

} // namespace hb::server

#endif
