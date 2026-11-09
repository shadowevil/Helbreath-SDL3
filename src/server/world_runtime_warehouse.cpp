#include "world_runtime.h"

#include "persistence_character.h"
#include "persistence_mail.h"
#include "persistence_player.h"
#include "persistence_provenance.h"

#include "shared/game/dialogue.h"
#include "shared/game/item.h"
#include "shared/util/log.h"
#include "shared/util/unix_time.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// HB-0896: the warehouse Howard keeps - its open inside the NPC interaction, store, take and expand, the account's
// storage load, the undo of a refused unit, and (HB-0897) a tab over capacity mailing its newest rows at an open.
// Members declared in world_runtime.h. Contracts:
// .claude/design/plans/warehouse_contracts.md.

namespace hb::server
{

	namespace unix_time = hb::shared::util;

	namespace
	{
		constexpr auto location_storage = static_cast<std::uint8_t>(hb::shared::game::item_location::storage);
		// A storage row has no panel spot (the dialog lists rows): its position columns are stored as 0.
		constexpr std::int64_t storage_position = 0;

		// The character_id a tab's rows carry: the character for its own tab, NULL for the Shared tab.
		[[nodiscard]] std::optional<std::int64_t> owner_of(std::int64_t character_id, hb::shared::net::warehouse_tab tab)
		{
			return tab == hb::shared::net::warehouse_tab::shared ? std::nullopt : std::optional<std::int64_t>(character_id);
		}

		[[nodiscard]] hb::shared::db::value cell_of(const std::optional<std::int64_t>& held)
		{
			return held.has_value() ? hb::shared::db::value{*held} : hb::shared::db::value{nullptr};
		}

		// An update of one storage row of the account, refused (and its unit with it) unless the row still stands there.
		[[nodiscard]] write_op storage_row_update(std::uint64_t row_id, std::int64_t account_id, hb::shared::db::fields values)
		{
			write_op op = item_row_update(row_id, std::move(values));
			op.condition["account_id"] = account_id;
			op.condition["location"] = static_cast<std::int64_t>(location_storage);
			op.must_match = true;
			return op;
		}

		[[nodiscard]] write_op storage_row_remove(std::uint64_t row_id, std::int64_t account_id)
		{
			write_op op = item_row_remove(row_id);
			op.condition["account_id"] = account_id;
			op.condition["location"] = static_cast<std::int64_t>(location_storage);
			op.must_match = true;
			return op;
		}

		[[nodiscard]] std::string_view tab_name(hb::shared::net::warehouse_tab tab)
		{
			return tab == hb::shared::net::warehouse_tab::shared ? "Shared" : "Character";
		}
	} // namespace

	// --- the tabs ---

	std::vector<world_runtime::warehouse_row>& world_runtime::warehouse_rows_of(account_warehouse& held,
	                                                                           const client_session& session,
	                                                                           hb::shared::net::warehouse_tab tab)
	{
		return tab == hb::shared::net::warehouse_tab::shared ? held.shared : held.characters[session.character_id];
	}

	const std::vector<world_runtime::warehouse_row>& world_runtime::warehouse_rows_of(const account_warehouse& held,
	                                                                                 const client_session& session,
	                                                                                 hb::shared::net::warehouse_tab tab)
	{
		static const std::vector<warehouse_row> unused_tab;
		if (tab == hb::shared::net::warehouse_tab::shared)
		{
			return held.shared;
		}
		const auto rows = held.characters.find(session.character_id);
		return rows != held.characters.end() ? rows->second : unused_tab;
	}

	int world_runtime::warehouse_stage_of(const account_warehouse& held, const client_session& session,
	                                      hb::shared::net::warehouse_tab tab)
	{
		return tab == hb::shared::net::warehouse_tab::shared ? held.shared_stage : session.warehouse_stage;
	}

	std::int64_t world_runtime::warehouse_capacity(hb::shared::net::warehouse_tab tab, int stage) const
	{
		std::int64_t rows = 0;
		for (const warehouse_stage& entry : m_shops.warehouse_stages_of(tab))
		{
			if (entry.stage <= stage)
			{
				rows += entry.slots;
			}
		}
		return rows;
	}

	hb::shared::net::warehouse_tab_state world_runtime::warehouse_tab_state_of(const account_warehouse& held,
	                                                                         const client_session& session,
	                                                                         hb::shared::net::warehouse_tab tab) const
	{
		hb::shared::net::warehouse_tab_state state;
		state.tab = tab;
		state.bought_stage = static_cast<std::uint8_t>(
			std::clamp<std::int64_t>(warehouse_stage_of(held, session, tab), 0, warehouse_stage_ceiling));
		for (const warehouse_stage& entry : m_shops.warehouse_stages_of(tab))
		{
			state.stages.push_back({.slots = static_cast<std::uint16_t>(entry.slots),
			                        .cost_item_id = static_cast<std::uint32_t>(entry.cost_item_id),
			                        .cost_quantity = static_cast<std::uint32_t>(entry.cost_quantity)});
		}
		// The rows as the load returned them, a new one last: the client orders its own view (user ruling, 2026-11-08).
		for (const warehouse_row& row : warehouse_rows_of(held, session, tab))
		{
			state.rows.push_back(warehouse_wire_of(row));
		}
		return state;
	}

	void world_runtime::send_warehouse_tab(client_session& session, account_warehouse& held,
	                                       hb::shared::net::warehouse_tab tab, std::uint8_t stage_bought)
	{
		hb::shared::net::warehouse_tab_update update;
		update.state = warehouse_tab_state_of(held, session, tab);
		update.stage_bought = stage_bought;
		if (!update.state.fits())
		{
			log::error("warehouse: '{}' (character {}) {} tab holds {} row(s), past the {} one snapshot carries - not sent",
			           session.name, session.character_id, tab_name(tab), update.state.rows.size(),
			           hb::shared::net::warehouse_rows_max);
			return;
		}
		session.conn.queue_message(update.serialize());
	}

	// --- the units in flight ---

	bool world_runtime::warehouse_row_id_in_flight(std::uint64_t row_id) const
	{
		return std::ranges::any_of(m_warehouse_in_flight, [row_id](const auto& entry)
		                           { return std::ranges::find(entry.second.row_ids, row_id) != entry.second.row_ids.end(); });
	}

	bool world_runtime::warehouse_item_in_flight(std::int64_t character_id, int item_id) const
	{
		return std::ranges::any_of(m_warehouse_in_flight, [character_id, item_id](const auto& entry)
		                           {
			                           return entry.second.character_id == character_id &&
			                                  std::ranges::find(entry.second.item_ids, item_id) != entry.second.item_ids.end();
		                           });
	}

	void world_runtime::hold_warehouse_unit(std::uint64_t token, warehouse_flight flight)
	{
		std::erase(flight.row_ids, std::uint64_t{0});
		m_warehouse_in_flight.emplace(token, std::move(flight));
		world_runtime* const runtime = this;
		// Queued behind the unit: its completion runs once the unit has landed or (after on_refused) been dropped.
		m_persistence.enqueue(read_job{std::string(job_warehouse_settle),
		                               [runtime, token](hb::shared::db::connection&) -> persistence_completion
		                               { return [runtime, token]() { runtime->settle_warehouse_unit(token); }; }});
	}

	void world_runtime::settle_warehouse_unit(std::uint64_t token)
	{
		const auto found = m_warehouse_in_flight.find(token);
		if (found == m_warehouse_in_flight.end())
		{
			return;
		}
		const warehouse_flight flight = std::move(found->second);
		m_warehouse_in_flight.erase(found);
		release_mail_parking(flight.character_id); // a stack parked at a leave for this unit is no longer needed
		if (!flight.arriving.has_value())
		{
			return;
		}
		// A whole item taken: its row is in the bag in the table now. Offline, the next entry reads it there.
		client_session* session = find_session_by_character(flight.character_id);
		hb::shared::net::inventory_item item = flight.arriving->item;
		if (session == nullptr || find_inventory_item(*session, item.id) != session->inventory.end())
		{
			return; // gone, or back already with the row read from the table
		}
		// Its place was picked at the take; a row that arrived since on the same spot sends it to the next one. The
		// spot is x and y only, as the bag places rows (pos_z only stacks them on top).
		const bool spot_taken = std::ranges::any_of(session->inventory, [&item](const hb::shared::net::inventory_item& owned)
		                                            {
			                                            return owned.location == location_inventory &&
			                                                   owned.pos_x == item.pos_x && owned.pos_y == item.pos_y;
		                                            });
		if (spot_taken)
		{
			const bag_slot slot = next_bag_slot(*session);
			item.pos_x = static_cast<std::int16_t>(slot.x);
			item.pos_y = static_cast<std::int16_t>(slot.y);
			item.pos_z = static_cast<std::uint16_t>(slot.z);
			write_unit moved = atomic_unit(unit_warehouse_arrival);
			moved.ops.push_back(item_row_update(item.id, {{"pos_x", static_cast<std::int64_t>(slot.x)},
			                                                {"pos_y", static_cast<std::int64_t>(slot.y)},
			                                                {"pos_z", static_cast<std::int64_t>(slot.z)},
			                                                {"last_updated", unix_time::to_db(unix_time::now_unix_seconds())}}));
			const std::int64_t character_id = flight.character_id;
			const std::uint64_t row_id = item.id;
			// only a position: refused, the row keeps the overlapping spot it was given, and nothing is lost
			moved.on_refused = [character_id, row_id]()
			{
				log::warning("warehouse: character {} item {} kept its overlapping bag spot (the move was refused)",
				             character_id, row_id);
			};
			enqueue_player_unit(flight.character_id, std::move(moved));
		}
		if (flight.arriving->usage_count != 0)
		{
			session->item_usage_counts[item.id] = flight.arriving->usage_count;
		}
		if (flight.arriving->affix.has_value())
		{
			session->item_affixes[item.id] = *flight.arriving->affix; // HB-0840: the affix travels with the row
		}
		enlist_inventory_item(*session, item, item_origin::withdrawn);
		if (flight.arriving->affix.has_value())
		{
			static_cast<void>(resolve_item_affix(*session, session->inventory.back()));
		}
		send_inventory_snapshot(*session);
	}

	void world_runtime::forget_warehouse_character(std::int64_t account_id, std::int64_t character_id)
	{
		if (m_warehouse_loads.contains(account_id))
		{
			// a read in flight may meet the rows before the delete's cascade: it drops them when it lands
			m_warehouse_forget_on_load[account_id].insert(character_id);
		}
		const auto held = m_warehouses.find(account_id);
		if (held == m_warehouses.end())
		{
			return;
		}
		// Read again on the character's next open: a delete that fails after "absent" leaves its rows in the table.
		held->second.unloaded_characters.insert(character_id);
		const auto tab = held->second.characters.find(character_id);
		if (tab == held->second.characters.end())
		{
			return;
		}
		// The delete's cascade takes these rows; their units leave the account's storage balance with them.
		const ledger_account storage = storage_of(account_id);
		write_unit unit = atomic_unit(unit_warehouse_forget);
		if (m_ledger.is_loaded(storage))
		{
			for (const auto& [item_id, quantity] : stack_units_of(tab->second))
			{
				ledger_burn(unit, storage, item_id, quantity, ledger_sink::holder_gone);
			}
		}
		log::info("warehouse: character {} of account {} may be deleted - its Character tab ({} row(s)) leaves memory",
		          character_id, account_id, tab->second.size());
		held->second.characters.erase(tab);
		if (!unit.ops.empty())
		{
			enqueue_characters_unit(std::move(unit), {});
		}
	}

	std::map<int, std::int64_t> world_runtime::stack_units_of(const std::vector<warehouse_row>& rows)
	{
		std::map<int, std::int64_t> units;
		for (const warehouse_row& row : rows)
		{
			if (!row.affix.has_value())
			{
				units[static_cast<int>(row.item.item_id)] += static_cast<std::int64_t>(row.item.quantity);
			}
		}
		return units;
	}

	// --- open and close ---

	void world_runtime::handle_warehouse_open(client_session& session,
	                                          const hb::shared::net::warehouse_open_request& request)
	{
		namespace game = hb::shared::game;
		// mirrors handle_shop_open: the warehouse opens INSIDE an already-open interaction with Howard
		if (session.dead || session.talk_npc_guid == 0)
		{
			return;
		}
		const npc* target = in_range_interaction_partner(session);
		if (target == nullptr)
		{
			return; // vanished, dead, another map or out of range: the interaction has been ended
		}
		// the offering must be one of THIS creature's rows, and must actually be a warehouse offering
		const npc_offering* found = find_offering(m_dialogue.offerings_of(target->creature_id), request.offering_id);
		if (found == nullptr || found->kind != static_cast<int>(game::offering_kind::warehouse))
		{
			return;
		}
		session.shop_id = 0; // one window at a time inside an interaction
		session.spell_shop_id = 0;
		session.talk_node_id = 0;
		session.warehouse_offering_id = request.offering_id;
		const auto held = m_warehouses.find(session.account_id);
		if (held == m_warehouses.end() || held->second.unloaded_characters.contains(session.character_id))
		{
			begin_warehouse_load(session); // its completion answers the open
			return;
		}
		finish_warehouse_open(session);
	}

	void world_runtime::finish_warehouse_open(client_session& session)
	{
		const auto held = m_warehouses.find(session.account_id);
		if (held == m_warehouses.end() || session.warehouse_offering_id == 0 ||
		    held->second.unloaded_characters.contains(session.character_id))
		{
			return; // not loaded, not asked, or its tab is still being read again
		}
		// HB-0897: a tab over its capacity sends its newest rows to the opener first, so the window shows what stays.
		// The Shared tab only while the opener holds it.
		std::size_t letters = mail_warehouse_overflow(session, held->second, hb::shared::net::warehouse_tab::character);
		if (claim_shared_tab(held->second, session))
		{
			letters += mail_warehouse_overflow(session, held->second, hb::shared::net::warehouse_tab::shared);
		}
		if (letters > 0)
		{
			// one unread count (and inbox) for every letter of this open, never one a letter
			send_mail_unread(session);
			if (mailbox_in_reach(session))
			{
				send_mail_inbox(session);
			}
		}
		hb::shared::net::warehouse_open open;
		open.offering_id = session.warehouse_offering_id;
		open.character = warehouse_tab_state_of(held->second, session, hb::shared::net::warehouse_tab::character);
		open.shared = warehouse_tab_state_of(held->second, session, hb::shared::net::warehouse_tab::shared);
		if (!open.fits())
		{
			// rows written outside the game: everything is kept, but the window cannot be shown
			log::error("warehouse: '{}' (character {}) holds {} + {} row(s), past the {} a tab sends - not opened",
			           session.name, session.character_id, open.character.rows.size(), open.shared.rows.size(),
			           hb::shared::net::warehouse_rows_max);
			session.warehouse_offering_id = 0;
			send_action_notice(session, hb::shared::net::notice_code::warehouse_not_open);
			return;
		}
		session.conn.queue_message(open.serialize());
		log::info("warehouse: '{}' (character {}) opened the warehouse ({} + {} row(s))", session.name,
		          session.character_id, open.character.rows.size(), open.shared.rows.size());
	}

	bool world_runtime::claim_shared_tab(account_warehouse& held, const client_session& session)
	{
		if (held.shared_holder != 0 && held.shared_holder != session.character_id)
		{
			const client_session* holder = find_session_by_character(held.shared_holder);
			if (holder != nullptr && holder->warehouse_offering_id != 0)
			{
				return false; // another character of the account has it open
			}
		}
		held.shared_holder = session.character_id;
		return true;
	}

	void world_runtime::close_warehouse(client_session& session, bool notify)
	{
		if (session.warehouse_offering_id == 0)
		{
			return;
		}
		session.warehouse_offering_id = 0;
		const auto held = m_warehouses.find(session.account_id);
		if (held != m_warehouses.end() && held->second.shared_holder == session.character_id)
		{
			held->second.shared_holder = 0;
		}
		if (notify)
		{
			session.conn.queue_message(hb::shared::net::warehouse_closed{}.serialize());
		}
	}

	bool world_runtime::account_has_other_session(const client_session& session) const
	{
		return std::ranges::any_of(m_clients, [&session](const client_session& other)
		                           {
			                           return other.entered && &other != &session && other.account_id == session.account_id;
		                           });
	}

	void world_runtime::leave_warehouse(const client_session& session)
	{
		const auto held = m_warehouses.find(session.account_id);
		if (held == m_warehouses.end())
		{
			return;
		}
		if (held->second.shared_holder == session.character_id)
		{
			held->second.shared_holder = 0;
		}
		if (!account_has_other_session(session))
		{
			// Every unit it queued is ahead of any later load's read in the queue, so the next open reads them all.
			m_warehouses.erase(held);
		}
	}

	world_runtime::account_warehouse* world_runtime::validate_warehouse_action(client_session& session)
	{
		using hb::shared::net::notice_code;
		if (session.dead)
		{
			log::info("warehouse refused: '{}' (character {}) is dead", session.name, session.character_id);
			return nullptr;
		}
		if (session.warehouse_offering_id == 0 || session.talk_npc_guid == 0)
		{
			log::info("warehouse refused: '{}' (character {}) has no warehouse open - a stale or forged request",
			          session.name, session.character_id);
			send_action_notice(session, notice_code::warehouse_not_open);
			return nullptr;
		}
		// Re-validated on every request; the move-driven auto-end is a race a request must not trust.
		if (in_range_interaction_partner(session) == nullptr)
		{
			log::info("warehouse refused: '{}' (character {}) is out of range of the keeper, or it is gone - closed",
			          session.name, session.character_id);
			send_action_notice(session, notice_code::warehouse_not_open);
			return nullptr;
		}
		const auto held = m_warehouses.find(session.account_id);
		if (held == m_warehouses.end() || held->second.unloaded_characters.contains(session.character_id))
		{
			send_action_notice(session, notice_code::warehouse_not_open); // the storage read has not answered yet
			return nullptr;
		}
		return &held->second;
	}

	// --- the account's storage load ---

	void world_runtime::begin_warehouse_load(const client_session& session)
	{
		const std::int64_t account_id = session.account_id;
		if (!m_warehouse_loads.insert(account_id).second)
		{
			return; // one read per account in flight; its completion answers every waiting open
		}
		world_runtime* const runtime = this;
		// On the writer in queue order: it sees every unit queued before it (no storage unit can be queued while the
		// account is not loaded, so it misses none).
		m_persistence.enqueue(read_job{
			std::string(job_warehouse_load),
			[runtime, account_id](hb::shared::db::connection& connection) -> persistence_completion
			{
				connection_row_source source(connection);
				stored_warehouse loaded = load_stored_warehouse(source, account_id);
				// `runtime` is only copied into the completion, which runs on the tick.
				return [runtime, account_id, loaded = std::move(loaded)]()
				{ runtime->finish_warehouse_load(account_id, loaded); };
			}});
	}

	std::optional<world_runtime::warehouse_row> world_runtime::warehouse_row_of(const stored_storage_row& stored) const
	{
		const item_definition* def = m_items.definition_of(static_cast<int>(stored.item.item_id));
		if (def == nullptr)
		{
			return std::nullopt; // kept in the database, not served (the cross-db reference contract)
		}
		warehouse_row row;
		row.item.id = static_cast<std::uint64_t>(stored.item.row_id);
		row.item.uiid = static_cast<std::uint32_t>(stored.item.uiid); // HB-0898: 0 for a stack
		row.item.item_id = static_cast<std::uint32_t>(def->id);
		row.item.quantity = static_cast<std::uint32_t>(std::max<std::int64_t>(0, stored.item.quantity));
		row.item.location = location_storage;
		row.item.max_durability = static_cast<std::uint16_t>(def->max_durability);
		row.item.current_durability = static_cast<std::uint16_t>(
			std::clamp<std::int64_t>(stored.item.current_durability.value_or(def->max_durability), 0, def->max_durability));
		row.item.is_soulbound = stored.item.is_soulbound ? 1 : 0;
		row.item.color_id = static_cast<std::uint16_t>(stored.item.color_id);
		row.affix = live_affix(stored.item.affix); // F.8: a deleted affix's copy is the base item
		row.usage_count = static_cast<int>(stored.item.usage_count);
		row.stored_at = stored.stored_at;
		return row;
	}

	hb::shared::net::inventory_item world_runtime::warehouse_wire_of(const warehouse_row& row) const
	{
		hb::shared::net::inventory_item wire = row.item;
		wire.affix = {};
		wire.unit_value = 0;
		const item_definition* def = m_items.definition_of(static_cast<int>(row.item.item_id));
		if (def != nullptr && row.affix.has_value())
		{
			// HB-0840: the roll read against the current catalog, as resolve_item_affix reads a bag row
			const item_affix_copy copy = affix_copy_of(*def, *row.affix);
			wire.affix = copy.block;
			wire.unit_value = copy.block.affix_id != 0 ? copy.unit_value : 0;
			wire.max_durability = static_cast<std::uint16_t>(copy.max_durability);
			wire.current_durability = std::min(wire.current_durability, wire.max_durability);
		}
		return wire;
	}

	void world_runtime::place_in_stored_order(std::vector<warehouse_row>& rows, warehouse_row row)
	{
		// std::optional orders NULL first, as the load does
		const auto after = std::ranges::find_if(rows, [&row](const warehouse_row& kept)
		                                        {
			                                        return std::tie(kept.stored_at, kept.item.id) >
			                                               std::tie(row.stored_at, row.item.id);
		                                        });
		rows.insert(after, std::move(row));
	}

	void world_runtime::finish_warehouse_load(std::int64_t account_id, const stored_warehouse& loaded)
	{
		m_warehouse_loads.erase(account_id);
		// Characters a delete's "absent" named while this read was in flight: the read may have met their rows.
		std::set<std::int64_t> forgotten;
		if (const auto pending = m_warehouse_forget_on_load.find(account_id); pending != m_warehouse_forget_on_load.end())
		{
			forgotten = std::move(pending->second);
			m_warehouse_forget_on_load.erase(pending);
		}
		std::vector<client_session*> holders;
		for (client_session& session : m_clients)
		{
			if (session.entered && session.account_id == account_id)
			{
				holders.push_back(&session);
			}
		}
		if (holders.empty())
		{
			return; // every character of the account left; the next open reads again
		}
		if (!loaded.loaded)
		{
			log::error("warehouse: account {} storage could not be read - the waiting open(s) refused", account_id);
			for (client_session* session : holders)
			{
				if (session->warehouse_offering_id != 0)
				{
					session->warehouse_offering_id = 0;
					send_action_notice(*session, hb::shared::net::notice_code::warehouse_not_open);
				}
			}
			return;
		}
		if (!m_warehouses.contains(account_id))
		{
			adopt_warehouse(account_id, loaded, *holders.front());
		}
		else
		{
			reload_unloaded_tabs(m_warehouses.at(account_id), account_id, loaded, holders);
		}
		for (const std::int64_t character_id : forgotten)
		{
			forget_warehouse_character(account_id, character_id);
		}
		for (client_session* session : holders)
		{
			finish_warehouse_open(*session);
		}
	}

	void world_runtime::adopt_warehouse(std::int64_t account_id, const stored_warehouse& loaded,
	                                    client_session& first_holder)
	{
		account_warehouse& held = m_warehouses[account_id];
		held.shared_stage = static_cast<int>(std::clamp<std::int64_t>(loaded.shared_stage, 0, warehouse_stage_ceiling));
		std::size_t unserved = 0;
		for (const stored_storage_row& stored : loaded.rows)
		{
			std::optional<warehouse_row> row = warehouse_row_of(stored);
			if (!row.has_value())
			{
				++unserved;
				continue;
			}
			std::vector<warehouse_row>& rows =
				stored.character_id.has_value() ? held.characters[*stored.character_id] : held.shared;
			rows.push_back(std::move(*row));
		}
		if (unserved > 0)
		{
			log::warning("warehouse: account {} stores {} row(s) of unknown item types (kept in db, not served)",
			             account_id, unserved);
		}
		write_unit fixups = atomic_unit(unit_warehouse_open);
		check_warehouse_items(account_id, held, loaded.presence, fixups);
		enqueue_characters_unit(std::move(fixups), {});
		// HB-0887: the storage holder against its balances; a mirror still loaded (a forget pending) is ahead of them
		const ledger_account storage = storage_of(account_id);
		if (m_ledger.is_loaded(storage))
		{
			return;
		}
		write_unit opening = atomic_unit(unit_ledger_open);
		std::erase_if(m_ledger_untrusted, [&storage](const ledger_key& key) { return key.account == storage; });
		std::erase_if(m_ledger_kept_stamps, [&storage](const auto& kept) { return kept.first.account == storage; });
		std::erase_if(m_ledger_stamp_settles, [&storage](const auto& settle) { return settle.first.account == storage; });
		m_ledger_load_generations[storage] = ++m_ledger_load_serial;
		for (const stored_balance& stored : loaded.ledger)
		{
			m_ledger.set_balance(stored.key, stored.quantity);
		}
		m_ledger.mark_loaded(storage);
		if (loaded.created_at.has_value())
		{
			// HB-0889: a balance from before the account existed was a deleted one's under its id
			static_cast<void>(burn_predating_balances(opening, loaded.ledger, storage, *loaded.created_at));
		}
		std::map<std::int64_t, std::int64_t> actual;
		held.for_each_list([&actual](const std::vector<warehouse_row>& rows, std::optional<std::int64_t>)
		{
			for (const auto& [item_id, quantity] : stack_units_of(rows))
			{
				actual[item_id] += quantity;
			}
		});
		open_ledger_holder(opening, storage, actual, &first_holder);
		distrust_on_refusal(opening); // HB-0890
		enqueue_characters_unit(std::move(opening), {});
	}

	void world_runtime::reload_unloaded_tabs(account_warehouse& held, std::int64_t account_id,
	                                         const stored_warehouse& loaded, const std::vector<client_session*>& holders)
	{
		// A character back in the world was not deleted: its rows are read again, and the units its forget burned
		// come back to the storage balance.
		const ledger_account storage = storage_of(account_id);
		write_unit unit = atomic_unit(unit_warehouse_forget);
		for (const client_session* session : holders)
		{
			const std::int64_t character_id = session->character_id;
			if (!held.unloaded_characters.erase(character_id))
			{
				continue;
			}
			std::vector<warehouse_row>& rows = held.characters[character_id];
			rows.clear();
			for (const stored_storage_row& stored : loaded.rows)
			{
				if (stored.character_id == character_id)
				{
					if (std::optional<warehouse_row> row = warehouse_row_of(stored))
					{
						rows.push_back(std::move(*row));
					}
				}
			}
			if (m_ledger.is_loaded(storage))
			{
				for (const auto& [item_id, quantity] : stack_units_of(rows))
				{
					ledger_mint(unit, storage, item_id, quantity, ledger_source::adjustment);
				}
			}
			log::info("warehouse: character {} of account {} is back - its Character tab ({} row(s)) read again",
			          character_id, account_id, rows.size());
		}
		if (!unit.ops.empty())
		{
			enqueue_characters_unit(std::move(unit), {});
		}
	}

	void world_runtime::check_warehouse_items(std::int64_t account_id, account_warehouse& held,
	                                          const item_presence& presence, write_unit& fixups)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const auto count_of = [](const std::map<item_uiid, int>& counts, item_uiid uiid)
		{
			const auto found = counts.find(uiid);
			return found == counts.end() ? 0 : found->second;
		};
		std::vector<item_uiid> contested;
		held.for_each_list([&](std::vector<warehouse_row>& rows, std::optional<std::int64_t> character)
		{
			std::set<std::uint64_t> forged; // rows quarantined below, taken out of the tab after the walk
			for (warehouse_row& row : rows)
			{
				const item_definition* def = m_items.definition_of(static_cast<int>(row.item.item_id));
				if (def == nullptr || !is_whole(*def, row.affix.has_value()))
				{
					continue;
				}
				// the same reading check_entry_items gives a bag row
				const item_uiid uiid = uiid_of(row.item);
				if (uiid == item_uiid::none)
				{
					if (!whole_adoptable(def->id))
					{
						// HB-0892 / HB-0898: no path made it - quarantined whole, the holder flagged
						hb::shared::db::fields copy{
							{"source_kind", static_cast<std::int64_t>(item_holder::player_items)},
							{"source_row_id", static_cast<std::int64_t>(row.item.id)},
							{"color_id", static_cast<std::int64_t>(row.item.color_id)},
							{"quantity", static_cast<std::int64_t>(row.item.quantity)},
							{"current_durability", static_cast<std::int64_t>(row.item.current_durability)},
							{"is_soulbound", static_cast<std::int64_t>(row.item.is_soulbound)},
							{"location", static_cast<std::int64_t>(row.item.location)},
							{"worn_slot", std::int64_t{0}},
							{"obtained_when", now}};
						add_affix_fields(copy, row.affix);
						if (quarantine_extra_units(fixups, std::move(copy), def->id, account_id, character))
						{
							write_op removal = item_row_remove(row.item.id);
							removal.must_match = true;
							fixups.ops.push_back(std::move(removal));
							forged.insert(row.item.id);
							log::warning("item provenance: account {} warehouse row {} (item {}) has no provenance - no "
							             "path made it; quarantined, the holder flagged",
							             account_id, row.item.id, def->id);
						}
						continue;
					}
					// D5, only while a refused boot left the type unrecorded: origin unknown, linked now
					const std::optional<item_uiid> minted =
						mint_whole_identity(fixups, def->id, {}, item_holder::player_items, now);
					if (minted.has_value())
					{
						static_cast<void>(queue_item_row_link(fixups, *def, row.affix.has_value(), row.item.id, *minted));
						row.item.uiid = static_cast<std::uint32_t>(*minted);
					}
					continue;
				}
				const auto provenance = presence.provenance.find(uiid);
				const int live = count_of(presence.bag_rows, uiid) + count_of(presence.ground_rows, uiid) +
				                 count_of(presence.buyback_rows, uiid);
				if (live >= 2 || m_ground_item_uiids.contains(uiid) || provenance == presence.provenance.end() ||
				    provenance->second != item_holder::player_items)
				{
					contested.push_back(uiid);
				}
			}
			std::erase_if(rows, [&forged](const warehouse_row& row) { return forged.contains(row.item.id); });
		});
		for (const item_uiid uiid : contested)
		{
			begin_item_verdict(uiid, "a warehouse load");
		}
	}

	// --- store (C.4) ---

	void world_runtime::handle_warehouse_store(client_session& session,
	                                           const hb::shared::net::warehouse_store_request& request)
	{
		namespace net = hb::shared::net;
		using net::notice_code;
		account_warehouse* held = validate_warehouse_action(session);
		if (held == nullptr)
		{
			return;
		}
		if (!items_may_leave(session, "warehouse move") || economy_paused(session, "warehouse move")) // HB-0845
		{
			send_action_notice(session, notice_code::try_again_later);
			return;
		}
		const auto refuse = [this, &session, &request](notice_code code, std::string_view why)
		{
			send_action_notice(session, code);
			log::info("warehouse audit: '{}' (character {}) store of row {} into the {} tab REFUSED - {}", session.name,
			          session.character_id, request.row_id, tab_name(request.tab), why);
		};
		if (request.tab == net::warehouse_tab::shared && !claim_shared_tab(*held, session))
		{
			refuse(notice_code::warehouse_not_open, "the Shared tab is open on another character of the account");
			return;
		}
		if (!items_may_leave(session, "warehouse store"))
		{
			send_inventory_snapshot(session); // HB-0629: only while a starter grant is written; the item stays
			return;
		}
		const auto found = find_inventory_item(session, request.row_id);
		if (found == session.inventory.end() || found->location != location_inventory)
		{
			refuse(notice_code::item_gone, "not a bag item (worn items are taken off first)");
			return;
		}
		if (warehouse_row_id_in_flight(found->id))
		{
			// its last store or take has not landed: the undo of that one must not meet a newer move
			log::info("warehouse: '{}' (character {}) store of row {} waits - a move of it is still in flight",
			          session.name, session.character_id, found->id);
			send_inventory_snapshot(session);
			return;
		}
		const item_definition* def = m_items.definition_of(static_cast<int>(found->item_id));
		if (def == nullptr)
		{
			refuse(notice_code::item_gone, "the item has no definition in the catalog");
			return;
		}
		const bool to_shared = request.tab == net::warehouse_tab::shared;
		if (to_shared && !mail_item_may_travel(*def, *found, true))
		{
			refuse(notice_code::item_bound, "bound to its character, so never into the account's tab");
			return;
		}
		const bool whole = is_whole(*def, session.item_affixes.contains(found->id));
		const item_uiid uiid = uiid_of(*found);
		if (whole && (item_frozen(uiid) || uiid == item_uiid::none))
		{
			send_inventory_snapshot(session); // HB-0885: held for a verdict
			return;
		}
		const int stack = std::max(1, static_cast<int>(found->quantity));
		// 0 or more than the stack is the whole stack; a whole row moves whole, never split across two holders
		int quantity = request.quantity == 0 || request.quantity >= static_cast<std::uint32_t>(stack) || whole
		                   ? stack
		                   : static_cast<int>(request.quantity);
		if (def->id == m_items.gold_item_id())
		{
			// HB-0885: a sale's credit in escrow never leaves the bag
			quantity = static_cast<int>(std::min<std::int64_t>(quantity, spendable_currency(session, def->id)));
			if (quantity <= 0)
			{
				refuse(notice_code::item_gone, "the purse's gold is all held in escrow");
				return;
			}
		}
		std::vector<warehouse_row>& rows = warehouse_rows_of(*held, session, request.tab);
		// A stackable tops up a row of the same item, dye and bind first; affixed rows never stack.
		const int cap = stack_cap(*def);
		auto target = rows.end();
		if (!whole)
		{
			target = std::ranges::find_if(rows, [&](const warehouse_row& row)
			                              {
				                              return row.item.item_id == found->item_id && !row.affix.has_value() &&
				                                     row.item.color_id == found->color_id &&
				                                     row.item.is_soulbound == found->is_soulbound &&
				                                     static_cast<int>(row.item.quantity) < cap &&
				                                     !warehouse_row_id_in_flight(row.item.id); // never top up a moving row
			                              });
		}
		const int merged = target != rows.end() ? std::min(quantity, cap - static_cast<int>(target->item.quantity)) : 0;
		const int remainder = quantity - merged;
		// C.7: capacity counts rows after the merge; a tab over it (a stage removed) still takes merges
		const std::int64_t capacity = warehouse_capacity(request.tab, warehouse_stage_of(*held, session, request.tab));
		if (remainder > 0 && static_cast<std::int64_t>(rows.size()) >= capacity)
		{
			refuse(notice_code::warehouse_full, std::format("{} of {} row(s) used", rows.size(), capacity));
			return;
		}
		const ledger_account bag = bag_of(session.character_id);
		if (!whole && !ledger_covers(bag, def->id, quantity, cause_of(ledger_move_kind::store)))
		{
			refuse(notice_code::item_gone, "the ledger holds less than the store"); // HB-0887
			return;
		}

		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp);
		const std::optional<std::int64_t> owner = owner_of(session.character_id, request.tab);
		// The rows, the ledger and the hand-off are one atomic unit.
		write_unit unit = atomic_unit(unit_warehouse_store);
		warehouse_store_undo undo;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.tab = request.tab;
		undo.source = bag_copy_of(session, *found);
		undo.source_left_bag = (merged == 0 && remainder == stack) || stack - quantity <= 0;
		undo.stored_units = quantity;
		item_uiid watched_uiid = item_uiid::none;
		if (merged > 0)
		{
			undo.merged_row_id = target->item.id;
			undo.merged_units = static_cast<std::uint32_t>(merged);
			undo.merged_stored_at = target->stored_at;
			target->item.quantity += static_cast<std::uint32_t>(merged);
			unit.ops.push_back(storage_row_update(target->item.id, session.account_id,
			                                      {{"quantity", static_cast<std::int64_t>(target->item.quantity)},
			                                       {std::string(stored_at_column), now},
			                                       {"last_updated", now}}));
			// HB-0897: topped up is stored again: it moves to where the next load reads it
			warehouse_row topped = std::move(*target);
			topped.stored_at = now;
			rows.erase(target);
			place_in_stored_order(rows, std::move(topped));
		}
		if (merged == 0 && remainder == stack)
		{
			// The bag row itself moves: its row id, wear, dye, bind, affix and use count travel with it.
			warehouse_row moved;
			moved.item = *found;
			moved.item.location = location_storage;
			moved.item.worn_slot = 0;
			moved.item.pos_x = 0;
			moved.item.pos_y = 0;
			moved.item.pos_z = 0;
			moved.affix = item_affix_of(session, found->id);
			moved.usage_count = undo.source.usage_count;
			write_op move = item_row_update(found->id, {{"character_id", cell_of(owner)},
			                                              {"location", static_cast<std::int64_t>(location_storage)},
			                                              {"worn_slot", std::int64_t{0}},
			                                              {"pos_x", storage_position},
			                                              {"pos_y", storage_position},
			                                              {"pos_z", storage_position},
			                                              {"current_durability", static_cast<std::int64_t>(found->current_durability)},
			                                              {std::string(stored_at_column), now},
			                                              {"last_updated", now}});
			move.condition["character_id"] = session.character_id;
			move.condition["location"] = static_cast<std::int64_t>(location_inventory);
			move.must_match = true;
			unit.ops.push_back(std::move(move));
			if (whole)
			{
				// HB-0885: the same row, still held in player_items, last touched by the character storing it
				unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::player_items,
				                                      session.character_id, now));
				watched_uiid = uiid;
			}
			undo.added_row_id = found->id;
			session.item_usage_counts.erase(found->id);
			session.worn_item_row_ids.erase(found->id); // its wear is written absolutely above
			session.durability_unsent.erase(found->id);
			erase_inventory_item(session, found->id, item_departure::stored);
			moved.stored_at = now;
			place_in_stored_order(rows, std::move(moved));
		}
		else
		{
			if (remainder > 0)
			{
				// Part of a stack into a fresh row of the tab (a stackable only: no provenance)
				warehouse_row split;
				split.item = *found;
				split.item.id = static_cast<std::uint64_t>(m_item_ids.row_ids.take());
				split.item.quantity = static_cast<std::uint32_t>(remainder);
				split.item.location = location_storage;
				split.item.worn_slot = 0;
				split.item.pos_x = 0;
				split.item.pos_y = 0;
				split.item.pos_z = 0;
				static_cast<void>(queue_item_row_insert(
					unit, *def, false, static_cast<std::int64_t>(split.item.id), item_uiid::none,
					{{"account_id", session.account_id},
					 {"character_id", cell_of(owner)},
					 {"item_id", static_cast<std::int64_t>(def->id)},
					 {"quantity", static_cast<std::int64_t>(remainder)},
					 {"location", static_cast<std::int64_t>(location_storage)},
					 {"pos_x", storage_position},
					 {"pos_y", storage_position},
					 {"pos_z", storage_position},
					 {"current_durability", static_cast<std::int64_t>(found->current_durability)},
					 {"is_soulbound", static_cast<std::int64_t>(found->is_soulbound)},
					 {"color_id", static_cast<std::int64_t>(found->color_id)},
					 {"obtained_when", now},
					 {std::string(stored_at_column), now},
					 {"last_updated", now}}));
				undo.added_row_id = split.item.id;
				split.stored_at = now;
				place_in_stored_order(rows, std::move(split));
			}
			// the bag row keeps what was not stored, or goes
			keep_or_remove_owned_stack(session, found, stack - quantity, stamp, unit, item_departure::stored);
		}
		if (!whole)
		{
			ledger_move(unit, bag, storage_of(session.account_id), def->id, quantity, ledger_move_kind::store); // HB-0887
		}
		// The bag row, the topped-up row and the added row stay still until this unit lands or is put back.
		warehouse_flight flight{.character_id = session.character_id,
		                        .row_ids = {undo.source.item.id, undo.merged_row_id, undo.added_row_id},
		                        .item_ids = {def->id}};
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, undo = std::move(undo)]() { runtime->revert_warehouse_store(undo); };
		if (watched_uiid != item_uiid::none)
		{
			watch_handoff(unit, watched_uiid); // after the undo: it runs first, then the verdict reads
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		hold_warehouse_unit(++m_warehouse_unit_ids, std::move(flight));
		send_warehouse_tab(session, *held, request.tab, 0);
		send_inventory_snapshot(session);
		log::info("warehouse audit: '{}' (character {}) STORED {}x '{}' (row {}) into the {} tab ({} merged)",
		          session.name, session.character_id, quantity, def->item_name, request.row_id, tab_name(request.tab),
		          merged);
	}

	void world_runtime::revert_warehouse_store(const warehouse_store_undo& undo)
	{
		log::warning("warehouse: the database refused a store of character {} (row {}) - the bag and the tab are put "
		             "back",
		             undo.character_id, undo.source.item.id);
		const bag_mark corrected_from = mark_bag_of(undo.character_id);
		write_unit fix = atomic_unit(unit_warehouse_revert);
		client_session* session = find_session_by_character(undo.character_id);
		const auto held = m_warehouses.find(undo.account_id);
		if (held != m_warehouses.end())
		{
			std::vector<warehouse_row>& rows = undo.tab == hb::shared::net::warehouse_tab::shared
			                                       ? held->second.shared
			                                       : held->second.characters[undo.character_id];
			if (undo.merged_row_id != 0)
			{
				const auto merged = std::ranges::find_if(rows, [&undo](const warehouse_row& row)
				                                         { return row.item.id == undo.merged_row_id; });
				if (merged != rows.end())
				{
					// the top-up never landed: taken back as a delta (the row is held, so nothing else moved it), and
					// back where its unchanged stored_at reads (HB-0897)
					warehouse_row kept = std::move(*merged);
					kept.item.quantity -= std::min(kept.item.quantity, undo.merged_units);
					kept.stored_at = undo.merged_stored_at;
					rows.erase(merged);
					place_in_stored_order(rows, std::move(kept));
				}
			}
			if (undo.added_row_id != 0)
			{
				std::erase_if(rows, [&undo](const warehouse_row& row) { return row.item.id == undo.added_row_id; });
			}
			if (session != nullptr && session->warehouse_offering_id != 0)
			{
				send_warehouse_tab(*session, held->second, undo.tab, 0);
			}
		}
		if (undo.source_left_bag)
		{
			// the bag row left memory with the store, so nothing has touched it since: it comes back as it stood
			restore_bag_copy(undo.character_id, undo.source, fix);
		}
		else if (const item_definition* def = m_items.definition_of(static_cast<int>(undo.source.item.item_id)))
		{
			// what stayed in the bag may have been used or topped up since: the stored units go back as a delta
			const std::int64_t unpaid =
				deposit_bag_units(undo.character_id, undo.account_id, *def, undo.stored_units, fix, item_origin::withdrawn);
			if (unpaid > 0)
			{
				// No room back in the bag: the rest stays where the player sent it, a tab row of its own (C.7 keeps a tab
				// over its capacity), never lost.
				log::warning("warehouse: character {} gets {} of {} item {} back from a refused store; {} stay stored (stack full)",
				             undo.character_id, undo.stored_units - unpaid, undo.stored_units, def->id, unpaid);
				store_overflow(undo, *def, unpaid, fix);
			}
		}
		guard_correction(fix, corrected_from); // HB-0845
		enqueue_player_unit(undo.character_id, std::move(fix));
		if (session != nullptr)
		{
			send_inventory_snapshot(*session);
		}
	}

	void world_runtime::store_overflow(const warehouse_store_undo& undo, const item_definition& def, std::int64_t units,
	                                   write_unit& fix)
	{
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		warehouse_row overflow;
		overflow.item = undo.source.item;
		overflow.item.id = static_cast<std::uint64_t>(m_item_ids.row_ids.take());
		overflow.item.quantity = static_cast<std::uint32_t>(units);
		overflow.item.location = location_storage;
		overflow.item.worn_slot = 0;
		overflow.item.pos_x = 0;
		overflow.item.pos_y = 0;
		overflow.item.pos_z = 0;
		static_cast<void>(queue_item_row_insert(
			fix, def, false, static_cast<std::int64_t>(overflow.item.id), item_uiid::none,
			{{"account_id", undo.account_id},
			 {"character_id", cell_of(owner_of(undo.character_id, undo.tab))},
			 {"item_id", static_cast<std::int64_t>(def.id)},
			 {"quantity", units},
			 {"location", static_cast<std::int64_t>(location_storage)},
			 {"pos_x", storage_position},
			 {"pos_y", storage_position},
			 {"pos_z", storage_position},
			 {"current_durability", static_cast<std::int64_t>(overflow.item.current_durability)},
			 {"is_soulbound", static_cast<std::int64_t>(overflow.item.is_soulbound)},
			 {"color_id", static_cast<std::int64_t>(overflow.item.color_id)},
			 {"obtained_when", now},
			 {std::string(stored_at_column), now},
			 {"last_updated", now}}));
		// the refusal's undo gave the bag the units back in the ledger; these never reached it
		ledger_move(fix, bag_of(undo.character_id), storage_of(undo.account_id), def.id, units, ledger_move_kind::store);
		const auto held = m_warehouses.find(undo.account_id);
		if (held != m_warehouses.end())
		{
			std::vector<warehouse_row>& rows = undo.tab == hb::shared::net::warehouse_tab::shared
			                                       ? held->second.shared
			                                       : held->second.characters[undo.character_id];
			overflow.stored_at = now;
			place_in_stored_order(rows, std::move(overflow));
			client_session* session = find_session_by_character(undo.character_id);
			if (session != nullptr && session->warehouse_offering_id != 0)
			{
				send_warehouse_tab(*session, held->second, undo.tab, 0);
			}
		}
	}

	// --- take (C.5) ---

	void world_runtime::handle_warehouse_take(client_session& session,
	                                          const hb::shared::net::warehouse_take_request& request)
	{
		namespace net = hb::shared::net;
		using net::notice_code;
		account_warehouse* held = validate_warehouse_action(session);
		if (held == nullptr)
		{
			return;
		}
		if (!items_may_leave(session, "warehouse move") || economy_paused(session, "warehouse move")) // HB-0845
		{
			send_action_notice(session, notice_code::try_again_later);
			return;
		}
		const auto refuse = [this, &session, &request](notice_code code, std::string_view why)
		{
			send_action_notice(session, code);
			log::info("warehouse audit: '{}' (character {}) take of row {} from the {} tab REFUSED - {}", session.name,
			          session.character_id, request.row_id, tab_name(request.tab), why);
		};
		if (request.tab == net::warehouse_tab::shared && !claim_shared_tab(*held, session))
		{
			refuse(notice_code::warehouse_not_open, "the Shared tab is open on another character of the account");
			return;
		}
		std::vector<warehouse_row>& rows = warehouse_rows_of(*held, session, request.tab);
		const auto found = std::ranges::find_if(rows, [&request](const warehouse_row& row) { return row.item.id == request.row_id; });
		const item_definition* def =
			found != rows.end() ? m_items.definition_of(static_cast<int>(found->item.item_id)) : nullptr;
		if (def == nullptr)
		{
			refuse(notice_code::item_gone, "no such row in that tab");
			send_warehouse_tab(session, *held, request.tab, 0);
			return;
		}
		const bool affixed = found->affix.has_value();
		const bool whole = is_whole(*def, affixed);
		const item_uiid uiid = uiid_of(found->item);
		if (whole && (item_frozen(uiid) || uiid == item_uiid::none))
		{
			send_warehouse_tab(session, *held, request.tab, 0); // HB-0885: held for a verdict
			return;
		}
		const hb::shared::net::inventory_item* bag_stack = whole ? nullptr : bag_stack_of(session, def->id);
		// one whole item on its way to this bag at a time: the bag-room check below cannot see one not yet arrived
		const bool one_arriving = whole && std::ranges::any_of(m_warehouse_in_flight, [&session](const auto& entry)
		                                                    {
			                                                    return entry.second.character_id == session.character_id &&
			                                                           entry.second.arriving.has_value();
		                                                    });
		if (one_arriving || warehouse_row_id_in_flight(found->item.id) ||
		    (bag_stack != nullptr && warehouse_row_id_in_flight(bag_stack->id)))
		{
			// the row (or the bag stack it would top up) has a move still in flight: its undo must not meet this one
			log::info("warehouse: '{}' (character {}) take of row {} waits - a move of it is still in flight", session.name,
			          session.character_id, request.row_id);
			send_warehouse_tab(session, *held, request.tab, 0);
			return;
		}
		// HB-0843: a withdraw past an owned uniqueness group is refused (a deposit never is)
		if (const std::optional<int> group =
		        owned_limit_breach(session, *def, found->affix.has_value() ? found->affix->affix_id : 0, 1))
		{
			log::info("warehouse: '{}' (character {}) take of row {} refused - past unique group {}", session.name,
			          session.character_id, request.row_id, *group);
			send_unique_refusal(session, notice_code::item_unique_held, def->id, *group);
			send_warehouse_tab(session, *held, request.tab, 0);
			return;
		}
		const int row_quantity = std::max(1, static_cast<int>(found->item.quantity));
		int quantity = request.quantity == 0 || request.quantity >= static_cast<std::uint32_t>(row_quantity) || whole
		                   ? row_quantity
		                   : static_cast<int>(request.quantity);
		// The bag's one stack of the type takes what it has room for (HB-0376); with none, one new row.
		const hb::shared::net::inventory_item* held_stack = bag_stack;
		const int accepted = bag_intake_of(session, *def, quantity, affixed).accepted;
		if (accepted <= 0 || (whole && accepted < quantity))
		{
			refuse(notice_code::warehouse_bag_full, "the bag has no room"); // a whole row is never split into the bag
			return;
		}
		quantity = std::min(quantity, accepted);
		const ledger_account storage = storage_of(session.account_id);
		if (!whole && !ledger_covers(storage, def->id, quantity, cause_of(ledger_move_kind::take)))
		{
			refuse(notice_code::item_gone, "the ledger holds less than the take"); // HB-0887
			return;
		}

		const unix_time::unix_seconds stamp = unix_time::now_unix_seconds();
		const std::int64_t now = unix_time::to_db(stamp);
		write_unit unit = atomic_unit(unit_warehouse_take);
		const std::uint64_t token = ++m_warehouse_unit_ids;
		warehouse_take_undo undo;
		undo.token = token;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.tab = request.tab;
		undo.row = *found;
		undo.whole = whole;
		warehouse_flight flight{.character_id = session.character_id, .row_ids = {found->item.id}, .item_ids = {def->id}};
		item_uiid watched_uiid = item_uiid::none;
		int taken = 0;
		if (whole)
		{
			// The row itself comes to the bag - its row id, wear, dye, bind, affix and use count with it - once the unit
			// has landed: until then nothing in the bag can act on a row the table may still hold in the warehouse.
			warehouse_row arriving = *found;
			const bag_slot slot = next_bag_slot(session);
			arriving.item.location = location_inventory;
			arriving.item.worn_slot = 0;
			arriving.item.pos_x = static_cast<std::int16_t>(slot.x);
			arriving.item.pos_y = static_cast<std::int16_t>(slot.y);
			arriving.item.pos_z = static_cast<std::uint16_t>(slot.z);
			unit.ops.push_back(storage_row_update(arriving.item.id, session.account_id,
			                                      {{"character_id", session.character_id},
			                                       {"location", static_cast<std::int64_t>(location_inventory)},
			                                       {std::string(stored_at_column), nullptr}, // out of location 2
			                                       {"worn_slot", std::int64_t{0}},
			                                       {"pos_x", static_cast<std::int64_t>(slot.x)},
			                                       {"pos_y", static_cast<std::int64_t>(slot.y)},
			                                       {"pos_z", static_cast<std::int64_t>(slot.z)},
			                                       {"last_updated", now}}));
			unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::player_items,
			                                      session.character_id, now));
			watched_uiid = uiid;
			rows.erase(found);
			flight.arriving = std::move(arriving);
			taken = row_quantity;
		}
		else
		{
			// Stack units into the bag's stack, or a freshly minted row - never the tab row's row id, so a bag row and a
			// storage row never share one and a later move of either composes with this one's undo.
			const std::uint64_t topped_row_id = held_stack != nullptr ? held_stack->id : 0;
			taken = grant_item(session, *def, quantity, found->item.current_durability, m_item_ids, stamp, unit,
			                   item_origin::withdrawn, found->item.is_soulbound != 0, found->item.color_id);
			undo.taken_units = taken;
			undo.minted_row_id = topped_row_id == 0 && taken > 0 ? session.inventory.back().id : 0;
			const int left = row_quantity - taken;
			if (left > 0)
			{
				found->item.quantity = static_cast<std::uint32_t>(left);
				unit.ops.push_back(storage_row_update(found->item.id, session.account_id,
				                                      {{"quantity", static_cast<std::int64_t>(left)}, {"last_updated", now}}));
			}
			else
			{
				unit.ops.push_back(storage_row_remove(found->item.id, session.account_id));
				rows.erase(found);
			}
			ledger_move(unit, storage, bag_of(session.character_id), def->id, taken, ledger_move_kind::take); // HB-0887
			flight.row_ids.push_back(topped_row_id != 0 ? topped_row_id : undo.minted_row_id);
		}
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, undo = std::move(undo)]() { runtime->revert_warehouse_take(undo); };
		unit.holds_items = true; // HB-0845: what is taken leaves the bag only once the take has landed
		if (watched_uiid != item_uiid::none)
		{
			watch_handoff(unit, watched_uiid); // after the undo: it runs first, then the verdict reads
		}
		enqueue_player_unit(session.character_id, std::move(unit));
		hold_warehouse_unit(token, std::move(flight));
		send_warehouse_tab(session, *held, request.tab, 0);
		send_inventory_snapshot(session);
		log::info("warehouse audit: '{}' (character {}) TOOK {}x '{}' (row {}) from the {} tab", session.name,
		          session.character_id, taken, def->item_name, request.row_id, tab_name(request.tab));
	}

	void world_runtime::revert_warehouse_take(const warehouse_take_undo& undo)
	{
		log::warning("warehouse: the database refused a take of character {} (row {}) - the tab and the bag are put "
		             "back",
		             undo.character_id, undo.row.item.id);
		const bag_mark corrected_from = mark_bag_of(undo.character_id);
		write_unit fix = atomic_unit(unit_warehouse_revert);
		warehouse_row restored = undo.row;
		if (undo.whole)
		{
			// it never reached the bag: its arrival is called off
			if (const auto flight = m_warehouse_in_flight.find(undo.token); flight != m_warehouse_in_flight.end())
			{
				flight->second.arriving.reset();
			}
		}
		else if (const item_definition* def = m_items.definition_of(static_cast<int>(undo.row.item.item_id)))
		{
			// The bag gives back exactly what the take added, as a delta over whatever it did with the stack since.
			const std::int64_t missing = withdraw_bag_units(undo.character_id, undo.account_id, *def, undo.taken_units,
			                                                undo.minted_row_id, fix, item_departure::stored);
			if (missing > 0)
			{
				// Spent before the refusal came back: the warehouse row keeps that much less, so nothing is minted.
				log::error("warehouse: character {} spent {} of item {} taken from the warehouse before the take was "
				           "refused - the row keeps that much less",
				           undo.character_id, missing, def->id);
				const std::int64_t left = std::max<std::int64_t>(0, static_cast<std::int64_t>(undo.row.item.quantity) - missing);
				restored.item.quantity = static_cast<std::uint32_t>(left);
				write_op shortened = left > 0 ? storage_row_update(undo.row.item.id, undo.account_id,
				                                                   {{"quantity", left},
				                                                    {"last_updated",
				                                                     unix_time::to_db(unix_time::now_unix_seconds())}})
				                              : storage_row_remove(undo.row.item.id, undo.account_id);
				shortened.must_match = false; // a correction never refuses itself
				fix.ops.push_back(std::move(shortened));
				// The bag balance is right already: the refusal's undo clamped it at what the bag holds. The storage
				// balance still counts the spent units its row no longer has, so they leave the ledger there.
				ledger_burn(fix, storage_of(undo.account_id), def->id, missing, ledger_sink::adjustment);
			}
		}
		const auto held = m_warehouses.find(undo.account_id);
		if (held != m_warehouses.end())
		{
			std::vector<warehouse_row>& rows = undo.tab == hb::shared::net::warehouse_tab::shared
			                                       ? held->second.shared
			                                       : held->second.characters[undo.character_id];
			// in its place when a remainder stayed, else back in stored order (the row is held, so nothing else changed it meanwhile)
			const auto standing = std::ranges::find_if(rows, [&undo](const warehouse_row& row)
			                                           { return row.item.id == undo.row.item.id; });
			if (standing != rows.end() && restored.item.quantity > 0)
			{
				*standing = std::move(restored);
			}
			else if (standing != rows.end())
			{
				rows.erase(standing);
			}
			else if (restored.item.quantity > 0)
			{
				place_in_stored_order(rows, std::move(restored)); // its stored_at never changed
			}
			client_session* session = find_session_by_character(undo.character_id);
			if (session != nullptr && session->warehouse_offering_id != 0)
			{
				send_warehouse_tab(*session, held->second, undo.tab, 0);
			}
		}
		guard_correction(fix, corrected_from); // HB-0845
		enqueue_player_unit(undo.character_id, std::move(fix));
		if (client_session* session = find_session_by_character(undo.character_id))
		{
			send_inventory_snapshot(*session);
		}
	}

	// --- expand (C.6) ---

	void world_runtime::handle_warehouse_expand(client_session& session,
	                                            const hb::shared::net::warehouse_expand_request& request)
	{
		namespace net = hb::shared::net;
		using net::notice_code;
		account_warehouse* held = validate_warehouse_action(session);
		if (held == nullptr)
		{
			return;
		}
		if (!items_may_leave(session, "warehouse move") || economy_paused(session, "warehouse move")) // HB-0845
		{
			send_action_notice(session, notice_code::try_again_later);
			return;
		}
		const auto refuse = [this, &session, &request](notice_code code, std::uint32_t subject, std::string_view why)
		{
			send_action_notice(session, code, subject);
			log::info("warehouse audit: '{}' (character {}) expand of the {} tab to stage {} REFUSED - {}", session.name,
			          session.character_id, tab_name(request.tab), request.next_stage, why);
		};
		if (request.tab == net::warehouse_tab::shared && !claim_shared_tab(*held, session))
		{
			refuse(notice_code::warehouse_not_open, 0, "the Shared tab is open on another character of the account");
			return;
		}
		const int bought = warehouse_stage_of(*held, session, request.tab);
		const std::vector<warehouse_stage>& stages = m_shops.warehouse_stages_of(request.tab);
		const int next = static_cast<int>(request.next_stage);
		if (next != bought + 1 || next >= static_cast<int>(stages.size()) || next > warehouse_stage_ceiling)
		{
			// a stale click (already bought) or no further stage: refused, never charged twice
			refuse(notice_code::warehouse_no_stage, 0, std::format("stage {} bought, {} stage(s) authored", bought, stages.size()));
			send_warehouse_tab(session, *held, request.tab, 0);
			return;
		}
		const warehouse_stage& stage = stages[static_cast<std::size_t>(next)];
		const item_definition* cost_def = m_items.definition_of(stage.cost_item_id);
		if (cost_def == nullptr)
		{
			refuse(notice_code::warehouse_no_stage, 0, std::format("its cost item {} is not in the catalog", stage.cost_item_id));
			return;
		}
		const auto cost_id = static_cast<std::uint32_t>(cost_def->id);
		if (warehouse_item_in_flight(session.character_id, cost_def->id))
		{
			// a store or take of the cost type is still in flight: a charge never pays from units that may not exist
			log::info("warehouse: '{}' (character {}) stage {} waits - a move of item {} is still in flight", session.name,
			          session.character_id, next, cost_id);
			send_warehouse_tab(session, *held, request.tab, 0);
			send_inventory_snapshot(session);
			return;
		}
		const std::int64_t cost = stage.cost_quantity;
		const bool whole_cost = is_whole(*cost_def, false);
		// What may pay: bag rows of the type, never an affixed or verdict-held copy (a whole cost takes one row a unit).
		std::vector<std::uint64_t> whole_payers;
		if (whole_cost)
		{
			for (const hb::shared::net::inventory_item& row : session.inventory)
			{
				if (row.location == location_inventory && row.item_id == cost_id && !session.item_affixes.contains(row.id) &&
				    !item_frozen(uiid_of(row)) &&
				    static_cast<std::int64_t>(whole_payers.size()) < cost)
				{
					whole_payers.push_back(row.id);
				}
			}
		}
		const std::int64_t payable =
			whole_cost ? static_cast<std::int64_t>(whole_payers.size()) : spendable_currency(session, cost_def->id);
		const ledger_account bag = bag_of(session.character_id);
		if (payable < cost ||
		    (!whole_cost && !ledger_covers(bag, cost_def->id, cost, cause_of(ledger_sink::shop_charge))))
		{
			refuse(notice_code::warehouse_cannot_afford, cost_id, std::format("{} of {} item {} held", payable, cost, cost_id));
			return;
		}

		write_unit unit = atomic_unit(unit_warehouse_expand);
		warehouse_expand_undo undo;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.tab = request.tab;
		undo.stage_before = bought;
		undo.stage_after = next;
		undo.cost_item_id = cost_def->id;
		undo.cost_quantity = cost;
		if (whole_cost)
		{
			for (const std::uint64_t row_id : whole_payers)
			{
				const auto row = find_inventory_item(session, row_id);
				undo.whole_rows.push_back(bag_copy_of(session, *row));
				write_op removal = item_row_remove(row_id);
				removal.must_match = true;
				unit.ops.push_back(std::move(removal));
				// HB-0885: consumed for good; equipment keeps its provenance as destroyed, anything else loses it
				queue_whole_item_destroyed(unit, uiid_of(*row), *cost_def, false, item_holder::player_items);
				session.item_usage_counts.erase(row_id);
				erase_inventory_item(session, row_id, item_departure::spent);
			}
		}
		else
		{
			const std::optional<std::vector<gold_debit_step>> plan = plan_currency_debit(session, cost_def->id, cost);
			if (!plan.has_value())
			{
				return; // cannot happen after the check above; nothing is touched yet
			}
			for (const gold_debit_step& step : *plan)
			{
				if (step.left <= 0)
				{
					undo.spent_row_ids.push_back(step.row_id);
				}
			}
			queue_gold_debit(*plan, unix_time::now_unix_seconds(), unit);
			apply_gold_debit(session, *plan);
			statistics_note_gold_spent(session, cost_def->id, cost); // HB-0794
			ledger_burn(unit, bag, cost_def->id, cost, ledger_sink::shop_charge); // HB-0887: Howard's charge
		}
		// The stage, only while it still reads the one bought: a stale row refuses the unit, charge and all.
		write_op raise = request.tab == net::warehouse_tab::shared
		                     ? account_row_update(session.account_id, {{std::string(warehouse_stage_column), std::int64_t{next}}})
		                     : character_row_update(session.character_id,
		                                            {{std::string(warehouse_stage_column), std::int64_t{next}}});
		raise.condition[std::string(warehouse_stage_column)] = std::int64_t{bought};
		raise.must_match = true;
		unit.ops.push_back(std::move(raise));
		if (request.tab == net::warehouse_tab::shared)
		{
			held->shared_stage = next;
		}
		else
		{
			session.warehouse_stage = next;
		}
		world_runtime* const runtime = this;
		// the undo first, then the verdict each whole payment's destruction asked for (queue_whole_item_destroyed)
		persistence_completion verdicts = std::move(unit.on_refused);
		unit.on_refused = [runtime, undo = std::move(undo), verdicts]()
		{
			runtime->revert_warehouse_expand(undo);
			if (verdicts)
			{
				verdicts();
			}
		};
		enqueue_player_unit(session.character_id, std::move(unit));
		send_warehouse_tab(session, *held, request.tab, static_cast<std::uint8_t>(next));
		send_inventory_snapshot(session);
		log::info("warehouse audit: '{}' (character {}) BOUGHT {} tab stage {} (+{} rows) for {}x '{}'", session.name,
		          session.character_id, tab_name(request.tab), next, stage.slots, cost, cost_def->item_name);
	}

	void world_runtime::revert_warehouse_expand(const warehouse_expand_undo& undo)
	{
		log::warning("warehouse: the database refused character {}'s {} tab stage {} - the stage and the cost are put back",
		             undo.character_id, tab_name(undo.tab), undo.stage_after);
		const bag_mark corrected_from = mark_bag_of(undo.character_id);
		write_unit fix = atomic_unit(unit_warehouse_revert);
		client_session* session = find_session_by_character(undo.character_id);
		const auto held = m_warehouses.find(undo.account_id);
		// The stage back where it was, unless something moved it since.
		if (undo.tab == hb::shared::net::warehouse_tab::shared)
		{
			if (held != m_warehouses.end() && held->second.shared_stage == undo.stage_after)
			{
				held->second.shared_stage = undo.stage_before;
			}
		}
		else if (session != nullptr && session->warehouse_stage == undo.stage_after)
		{
			session->warehouse_stage = undo.stage_before;
		}
		// The cost: whole copies come back as they stood; a stackable charge lands on today's stack, and a stack the
		// charge emptied (still in the table) goes.
		for (const bag_copy& copy : undo.whole_rows)
		{
			restore_bag_copy(undo.character_id, copy, fix);
		}
		const item_definition* def = m_items.definition_of(undo.cost_item_id);
		if (undo.whole_rows.empty() && def != nullptr)
		{
			for (const std::uint64_t row_id : undo.spent_row_ids)
			{
				if (session == nullptr || find_inventory_item(*session, row_id) == session->inventory.end())
				{
					fix.ops.push_back(item_row_remove(row_id));
				}
			}
			const std::int64_t unpaid = deposit_bag_units(undo.character_id, undo.account_id, *def, undo.cost_quantity, fix);
			if (unpaid > 0)
			{
				log::error("warehouse: character {} was refunded {} of {} for a refused stage", undo.character_id,
				           undo.cost_quantity - unpaid, undo.cost_quantity);
			}
		}
		guard_correction(fix, corrected_from); // HB-0845
		enqueue_player_unit(undo.character_id, std::move(fix));
		if (session != nullptr)
		{
			if (held != m_warehouses.end() && session->warehouse_offering_id != 0)
			{
				send_warehouse_tab(*session, held->second, undo.tab, 0);
			}
			send_inventory_snapshot(*session);
		}
	}

	// --- over capacity (HB-0897) ---

	std::size_t world_runtime::mail_warehouse_overflow(client_session& session, account_warehouse& held,
	                                                   hb::shared::net::warehouse_tab tab)
	{
		if (m_shops.warehouse_stages_of(tab).empty())
		{
			return 0; // no stage table to measure against: nothing is over it
		}
		std::vector<warehouse_row>& rows = warehouse_rows_of(held, session, tab);
		const std::int64_t capacity = warehouse_capacity(tab, warehouse_stage_of(held, session, tab));
		const auto stored = static_cast<std::int64_t>(rows.size());
		if (stored <= capacity)
		{
			return 0;
		}
		// The newest rows are the tail of the stored order (SQL load order, a new row last).
		const ledger_account storage = storage_of(session.account_id);
		std::map<int, std::int64_t> covered; // stack units already picked, by type: the ledger must hold them all
		std::vector<warehouse_row> leaving;
		std::set<std::uint64_t> leaving_row_ids;
		for (auto row = rows.begin() + std::max<std::int64_t>(0, capacity); row != rows.end(); ++row)
		{
			const item_definition* def = m_items.definition_of(static_cast<int>(row->item.item_id));
			const bool whole = def != nullptr && is_whole(*def, row->affix.has_value());
			if (def == nullptr || warehouse_row_id_in_flight(row->item.id) ||
			    (whole && item_frozen(uiid_of(row->item))))
			{
				continue; // moving, or held for a verdict: it stays for a later open
			}
			if (!whole && !row->affix.has_value())
			{
				// HB-0887: never posted short; a row the storage balance does not cover stays (the check corrects it)
				const std::int64_t wanted = covered[def->id] + static_cast<std::int64_t>(row->item.quantity);
				if (!ledger_covers(storage, def->id, wanted, cause_of(ledger_move_kind::mail_send)))
				{
					log::warning("warehouse: account {} row {} ({}x item {}) is past capacity but the storage "
					             "ledger holds less - kept in the tab",
					             session.account_id, row->item.id, row->item.quantity, def->id);
					continue;
				}
				covered[def->id] = wanted;
			}
			leaving.push_back(*row);
			leaving_row_ids.insert(row->item.id);
		}
		if (leaving.empty())
		{
			return 0;
		}
		std::erase_if(rows, [&leaving_row_ids](const warehouse_row& row) { return leaving_row_ids.contains(row.item.id); });
		log::warning("warehouse: '{}' (character {}) {} tab held {} row(s) of {} - the newest {} mailed back", session.name,
		             session.character_id, tab_name(tab), stored, capacity, leaving.size());
		// Letters as the system split fills them (HB-0893): a gold row is one of the attachments, one purse a letter.
		const int gold_id = m_items.gold_item_id();
		std::vector<warehouse_row> letter_rows;
		bool letter_has_gold = false;
		std::size_t letters = 0;
		for (warehouse_row& row : leaving)
		{
			const bool gold = static_cast<int>(row.item.item_id) == gold_id && !row.affix.has_value();
			if (letter_rows.size() >= hb::shared::net::max_mail_attachments || (gold && letter_has_gold))
			{
				mail_warehouse_letter(session, tab, std::move(letter_rows));
				++letters;
				letter_rows = {};
				letter_has_gold = false;
			}
			letter_has_gold = letter_has_gold || gold;
			letter_rows.push_back(std::move(row));
		}
		mail_warehouse_letter(session, tab, std::move(letter_rows));
		return letters + 1;
	}

	void world_runtime::mail_warehouse_letter(client_session& session, hb::shared::net::warehouse_tab tab,
	                                          std::vector<warehouse_row> rows)
	{
		namespace net = hb::shared::net;
		const auto mail = static_cast<std::int64_t>(hb::shared::game::item_location::mail);
		const std::int64_t now = unix_time::to_db(unix_time::now_unix_seconds());
		const int gold_id = m_items.gold_item_id();
		const ledger_account storage = storage_of(session.account_id);
		const auto is_gold = [gold_id](const warehouse_row& row)
		{ return static_cast<int>(row.item.item_id) == gold_id && !row.affix.has_value(); };
		mail_letter_record letter;
		letter.id = m_mail_letter_ids.take();
		letter.holder_character_id = session.character_id;
		letter.sender_kind = net::mail_sender_kind::system;
		letter.subject = std::string(items_returned_subject);
		letter.body = std::string(warehouse_overflow_body);
		letter.sent_at = now;
		letter.pending = true;
		fit_system_text(letter.subject, letter.body, session.character_id);
		for (const warehouse_row& row : rows)
		{
			if (is_gold(row))
			{
				letter.gold += static_cast<std::int64_t>(row.item.quantity);
			}
		}
		// ONE unit: the letter first (the rows' key names it), then each row moved, the ledger and the hand-offs.
		write_unit unit = atomic_unit(unit_warehouse_overflow);
		unit.ops.push_back(mail_letter_insert(letter));
		const ledger_account to = letter_of(letter.id);
		m_ledger.mark_loaded(to); // HB-0887: a new holder
		std::vector<item_uiid> watched_uiids;
		warehouse_flight flight{.character_id = session.character_id};
		for (const warehouse_row& row : rows)
		{
			flight.row_ids.push_back(row.item.id);
			const int item_id = static_cast<int>(row.item.item_id);
			const auto quantity = static_cast<std::int64_t>(row.item.quantity);
			if (is_gold(row))
			{
				// the letter's purse holds it: the storage row goes
				unit.ops.push_back(storage_row_remove(row.item.id, session.account_id));
				ledger_move(unit, storage, to, gold_id, quantity, ledger_move_kind::mail_send);
				continue;
			}
			// The row itself travels: its row id, wear, dye, bind, affix and use count with it.
			unit.ops.push_back(storage_row_update(row.item.id, session.account_id,
			                                      {{"character_id", session.character_id},
			                                       {"location", mail},
			                                       {std::string(stored_at_column), nullptr}, // out of location 2
			                                       {std::string(mail_letter_id_column), letter.id},
			                                       {"last_updated", now}}));
			const item_definition* def = m_items.definition_of(item_id);
			const bool whole = def != nullptr && is_whole(*def, row.affix.has_value());
			if (whole)
			{
				// HB-0885: the same row, still held in player_items, last touched by the character it is mailed to
				const item_uiid uiid = uiid_of(row.item);
				unit.ops.push_back(provenance_handoff(uiid, item_holder::player_items, item_holder::player_items,
				                                      session.character_id, now));
				watched_uiids.push_back(uiid);
			}
			else if (!row.affix.has_value())
			{
				ledger_move(unit, storage, to, item_id, quantity, ledger_move_kind::mail_send); // HB-0887
			}
			mail_attachment attached;
			attached.item = row.item;
			attached.item.location = static_cast<std::uint8_t>(mail);
			attached.usage_count = row.usage_count;
			attached.affix = row.affix;
			if (def != nullptr && row.affix.has_value())
			{
				// HB-0840: the roll read against the current catalog, as a stored attachment is
				const item_affix_copy copy = affix_copy_of(*def, *row.affix);
				attached.item.affix = copy.block;
				attached.item.unit_value = copy.block.affix_id != 0 ? copy.unit_value : 0;
			}
			letter.attachments.push_back(std::move(attached));
		}
		warehouse_overflow_undo undo;
		undo.character_id = session.character_id;
		undo.account_id = session.account_id;
		undo.tab = tab;
		undo.letter_id = letter.id;
		undo.rows = std::move(rows);
		world_runtime* const runtime = this;
		unit.on_refused = [runtime, undo = std::move(undo)]() { runtime->revert_warehouse_overflow(undo); };
		for (const item_uiid uiid : watched_uiids)
		{
			watch_handoff(unit, uiid); // after the undo: it runs first, then the verdict reads
		}
		const std::int64_t letter_id = letter.id;
		static_cast<void>(enqueue_mail_unit(std::move(unit), {session.character_id}, {session.character_id}, letter_id));
		hold_warehouse_unit(++m_warehouse_unit_ids, std::move(flight));
		log::info("warehouse audit: '{}' (character {}) {} tab over capacity - letter {} MAILED {} gold, {} item row(s)",
		          session.name, session.character_id, tab_name(tab), letter_id, letter.gold, letter.attachments.size());
		place_arrived_letter(std::move(letter), false); // the open sends one unread count for all its letters
	}

	void world_runtime::revert_warehouse_overflow(const warehouse_overflow_undo& undo)
	{
		log::warning("warehouse: the database refused letter {} of character {}'s {} tab overflow - its {} row(s) stay "
		             "stored",
		             undo.letter_id, undo.character_id, tab_name(undo.tab), undo.rows.size());
		client_session* session = find_session_by_character(undo.character_id);
		if (session != nullptr && take_held_letter(*session, undo.letter_id).has_value())
		{
			send_mail_unread(*session);
			if (mailbox_in_reach(*session))
			{
				send_mail_inbox(*session);
			}
		}
		const auto held = m_warehouses.find(undo.account_id);
		const bool shared = undo.tab == hb::shared::net::warehouse_tab::shared;
		if (held == m_warehouses.end() || (!shared && held->second.unloaded_characters.contains(undo.character_id)))
		{
			return; // out of memory: the next load reads the rows where the table kept them
		}
		// Back where the load reads them (their stored_at never changed), rows stored meanwhile after them; the next
		// open tries again.
		std::vector<warehouse_row>& rows = shared ? held->second.shared : held->second.characters[undo.character_id];
		for (const warehouse_row& row : undo.rows)
		{
			const bool standing = std::ranges::any_of(rows, [&row](const warehouse_row& kept)
			                                          { return kept.item.id == row.item.id; });
			if (!standing)
			{
				place_in_stored_order(rows, row);
			}
		}
		// The window showing the tab now: the Shared tab's holder (maybe another character), the owner's own tab.
		client_session* viewer = shared ? find_session_by_character(held->second.shared_holder) : session;
		if (viewer != nullptr && viewer->warehouse_offering_id != 0)
		{
			send_warehouse_tab(*viewer, held->second, undo.tab, 0);
		}
	}

} // namespace hb::server
