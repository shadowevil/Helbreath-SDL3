#include "in_game_screen.h"

#include "dialogs.h"
#include "item_text.h"
#include "lang.h"
#include "sound_bindings.h"

#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The in-game screen's warehouse (HB-0896): Howard's storage window, its requests and the routing of the bag's
// gestures into it. Members declared in in_game_screen.h. The server owns every move; nothing here edits the bag.

namespace hb::client
{
	namespace net = hb::shared::net;

	namespace
	{
		// the wire tabs are 1 / 2 (warehouse_tab); the dialog's pages are 0 / 1
		constexpr int wire_tab_first = static_cast<int>(net::warehouse_tab::character);

		[[nodiscard]] int page_of_tab(net::warehouse_tab tab)
		{
			return static_cast<int>(tab) - wire_tab_first;
		}

		[[nodiscard]] net::warehouse_tab tab_of_page(int page)
		{
			return static_cast<net::warehouse_tab>(page + wire_tab_first);
		}

		// the expand sound (F.5): the permanent-gain chime; the alternatives are named in the HB-0896 report
		constexpr std::string_view expand_sound_event = "stat_gain";
		constexpr std::uint32_t whole_row = 0; // the wire's "everything in the row"
	}

	std::unique_ptr<dialog> in_game_screen::make_warehouse_dialog()
	{
		auto warehouse = std::make_unique<warehouse_dialog>(dialog_id::warehouse);
		warehouse->set_wearer_sex(m_player.look().sex);
		warehouse->set_store_handler([this](std::uint64_t row_id, bool whole) { request_warehouse_store(row_id, whole); });
		warehouse->set_take_handler([this](int page, std::uint64_t row_id, bool whole)
		                            { request_warehouse_take(page, row_id, whole); });
		warehouse->set_expand_handler([this](int page) { ask_warehouse_expand(page); });
		warehouse->set_held_resolver([this](std::uint32_t item_id) { return bag_quantity_of(item_id); });
		return warehouse;
	}

	void in_game_screen::send_warehouse_open_request(std::uint32_t npc_ucid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // the warehouse is server-run; a local test has no server to answer
		}
		m_warehouse_pending_npc_ucid = npc_ucid; // the open answer names only the offering; the leave needs the keeper
		net::warehouse_open_request request;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::apply_warehouse_tab(warehouse_dialog& dialog, const net::warehouse_tab_state& state,
	                                         int stage_bought) const
	{
		warehouse_tab_view view;
		view.bought_stage = state.bought_stage;
		view.stages.reserve(state.stages.size());
		for (const net::warehouse_stage_entry& stage : state.stages)
		{
			warehouse_stage_view entry;
			entry.slots = stage.slots;
			if (stage.cost_item_id != 0)
			{
				entry.cost = make_catalog_item(stage.cost_item_id, static_cast<int>(stage.cost_quantity));
			}
			view.stages.push_back(std::move(entry));
		}
		view.rows.reserve(state.rows.size());
		for (const net::inventory_item& stored : state.rows)
		{
			view.rows.push_back(mail_item_from_wire(stored)); // the same per-instance state a bag row carries
		}
		dialog.set_tab(page_of_tab(state.tab), std::move(view), stage_bought);
	}

	void in_game_screen::handle_warehouse_open(const net::warehouse_open& open)
	{
		// one interaction at a time: the server closed a running study when it opened this
		end_spell_study(false);
		m_warehouse_npc_ucid = m_warehouse_pending_npc_ucid;
		m_warehouse_pending_npc_ucid = 0;
		// the window replaces the conversation bar (its plate would cover the window's bottom tab strip); closing the
		// window leaves the keeper, like the bar's Leave
		if (m_npc_bar.active() && m_npc_bar.npc_ucid() == m_warehouse_npc_ucid)
		{
			m_npc_bar.close();
		}
		if (!m_dialogs.is_open(dialog_id::warehouse))
		{
			m_dialogs.open(dialog_id::warehouse);
		}
		// a bag already open keeps its place and the warehouse goes beside it (update() handles a bag opened later)
		const dialog* bag = m_dialogs.find(dialog_id::inventory);
		m_bag_was_open_for_warehouse = bag != nullptr;
		if (auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse))
		{
			if (bag != nullptr)
			{
				warehouse->place_clear_of(bag->drawn_bounds(m_context), m_context);
			}
			apply_warehouse_tab(*warehouse, open.character, 0);
			apply_warehouse_tab(*warehouse, open.shared, 0);
		}
		hb::log::info("warehouse: opened at npc {} (offering {}; {} + {} stored row(s))", m_warehouse_npc_ucid,
		              open.offering_id, open.character.rows.size(), open.shared.rows.size());
	}

	void in_game_screen::handle_warehouse_tab_update(const net::warehouse_tab_update& update)
	{
		auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse);
		if (warehouse == nullptr)
		{
			return; // a late snapshot for a window already closed
		}
		apply_warehouse_tab(*warehouse, update.state, update.stage_bought);
		if (update.stage_bought != 0)
		{
			m_context.audio.play(sound_bindings::event(expand_sound_event));
		}
	}

	void in_game_screen::close_warehouse()
	{
		m_warehouse_npc_ucid = 0;
		m_warehouse_pending_npc_ucid = 0;
		if (m_warehouse_prompt_open)
		{
			m_warehouse_prompt_open = false;
			m_dialogs.close_by_id(dialog_id::quantity); // an amount prompt for a window that is gone
		}
		m_dialogs.close_by_id(dialog_id::warehouse_expand_confirm);
		m_dialogs.close_by_id(dialog_id::warehouse);
	}

	void in_game_screen::request_warehouse_store(std::uint64_t row_id, bool whole)
	{
		auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse);
		if (warehouse == nullptr || !m_networked || m_player_dead || refuse_held_item(row_id))
		{
			return; // another window holds the item (HB-0834), or nothing to ask
		}
		const int free_units = item_free_quantity(row_id);
		if (free_units <= 0)
		{
			return;
		}
		const int page = warehouse->active_tab_page();
		if (whole || free_units <= 1)
		{
			send_warehouse_store(row_id, static_cast<std::uint32_t>(free_units), page); // a whole item never prompts
			return;
		}
		// a stack asks how many first; the bag item is held (faded, no input) while the prompt is open
		warehouse->set_prompt_hold(row_id, 0);
		m_dialogs.open(dialog_id::quantity);
		auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity);
		if (picker == nullptr)
		{
			warehouse->set_prompt_hold(0, 0);
			return;
		}
		m_warehouse_prompt_open = true;
		picker->set_on_result(
			[this, row_id, page](bool confirmed, int quantity)
			{
				m_warehouse_prompt_open = false;
				if (auto* open = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse))
				{
					open->set_prompt_hold(0, 0);
				}
				if (confirmed && quantity > 0)
				{
					send_warehouse_store(row_id, static_cast<std::uint32_t>(quantity), page);
				}
			});
		picker->configure(std::string(lang::get("warehouse.store_prompt")), free_units,
		                  std::string(lang::get("warehouse.store_confirm")));
	}

	void in_game_screen::request_warehouse_take(int page, std::uint64_t row_id, bool whole)
	{
		auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse);
		if (warehouse == nullptr || !m_networked || m_player_dead)
		{
			return;
		}
		const int stored = warehouse->row_quantity(page, row_id);
		if (stored <= 0)
		{
			return;
		}
		if (whole || stored <= 1)
		{
			if (warehouse->take_pending(row_id))
			{
				return; // a fast double-click: this row's take is already on the wire
			}
			send_warehouse_take(row_id, whole_row, page);
			warehouse->note_take_sent(row_id);
			return;
		}
		warehouse->set_prompt_hold(0, row_id); // the row fades and takes no input while its prompt is open
		m_dialogs.open(dialog_id::quantity);
		auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity);
		if (picker == nullptr)
		{
			warehouse->set_prompt_hold(0, 0);
			return;
		}
		m_warehouse_prompt_open = true;
		picker->set_on_result(
			[this, row_id, page](bool confirmed, int quantity)
			{
				m_warehouse_prompt_open = false;
				if (auto* open = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse))
				{
					open->set_prompt_hold(0, 0);
				}
				if (confirmed && quantity > 0)
				{
					send_warehouse_take(row_id, static_cast<std::uint32_t>(quantity), page);
				}
			});
		picker->configure(std::string(lang::get("warehouse.take_prompt")), stored,
		                  std::string(lang::get("warehouse.take_confirm")));
	}

	void in_game_screen::send_warehouse_store(std::uint64_t row_id, std::uint32_t quantity, int page)
	{
		if (!m_networked)
		{
			return;
		}
		net::warehouse_store_request request;
		request.row_id = row_id;
		request.quantity = quantity;
		request.tab = tab_of_page(page);
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_warehouse_take(std::uint64_t row_id, std::uint32_t quantity, int page)
	{
		if (!m_networked)
		{
			return;
		}
		net::warehouse_take_request request;
		request.row_id = row_id;
		request.quantity = quantity;
		request.tab = tab_of_page(page);
		m_connection.queue(request.serialize());
	}

	void in_game_screen::ask_warehouse_expand(int page)
	{
		auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse);
		const warehouse_stage_view* next = warehouse != nullptr ? warehouse->next_stage(page) : nullptr;
		if (next == nullptr)
		{
			return;
		}
		m_warehouse_expand_page = page;
		m_warehouse_expand_stage = static_cast<std::uint8_t>(warehouse->bought_stage(page) + 1);
		m_dialogs.open(dialog_id::warehouse_expand_confirm);
		if (auto* confirm = m_dialogs.find_as<yes_no_dialog>(dialog_id::warehouse_expand_confirm))
		{
			// the slots the stage adds and its price, as the server will charge them
			confirm->set_message(lang::localized("warehouse.expand_confirm"),
			                     {item_text::grouped_number(next->slots), item_text::grouped_number(next->cost.quantity),
			                      item_text::instance_name(m_context.content, next->cost.name, next->cost.affix_id)});
		}
	}

	void in_game_screen::on_warehouse_expand_confirm(bool confirmed)
	{
		if (confirmed && m_networked && m_dialogs.is_open(dialog_id::warehouse))
		{
			net::warehouse_expand_request request;
			request.tab = tab_of_page(m_warehouse_expand_page);
			request.next_stage = m_warehouse_expand_stage; // a stale click is refused by the server, never double-charged
			m_connection.queue(request.serialize());
		}
	}

} // namespace hb::client
