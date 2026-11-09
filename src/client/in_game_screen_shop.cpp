#include "in_game_screen.h"

#include "content_cache.h"
#include "dialogs.h"
#include "lang.h"

#include "shared/game/dialogue.h"
#include "shared/game/shop.h" // the shared economy rules (the gold item id + the repair-cost formula)
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// The in-game screen's shop: the shop window, its lists and wallet, sell quantities and shop requests.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace game = hb::shared::game;

	std::unique_ptr<dialog> in_game_screen::make_shop_dialog()
	{
		auto shop = std::make_unique<shop_dialog>(dialog_id::shop);
		shop->set_wearer_sex(m_player.look().sex);
		shop->set_skip_sell_confirm(m_context.game.shop_skip_sell_confirm);
		shop->set_rates(m_shop_rates);
		// every action routes to a wire sender; the SERVER moves the money/items and answers with
		// inventory_update (+ shop_state for the buy-back pool), so nothing here mutates the bag optimistically
		shop->set_buy_handler([this](int stock_index, int quantity)
		                      {
			                      if (stock_index >= 0 && stock_index < static_cast<int>(m_shop_stock.size()))
			                      {
				                      send_shop_buy_request(m_shop_stock[static_cast<std::size_t>(stock_index)].item_id,
				                                            quantity);
			                      }
		                      });
		// selling a STACK opens the amount picker first (how many?); a single item sells at once. The shop's
		// own sell-confirm (when not skipped) has already run by the time this terminal handler fires.
		shop->set_sell_handler([this](std::uint64_t row_id)
		                       {
			                       if (refuse_held_item(row_id))
			                       {
				                       return; // another window holds it (HB-0834)
			                       }
			                       if (item_free_quantity(row_id) > 1)
			                       {
				                       open_sell_quantity(row_id);
				                       return;
			                       }
			                       send_shop_sell_request(row_id, 1);
		                       });
		shop->set_held_refusal_handler([this](std::uint64_t row_id) { static_cast<void>(refuse_held_item(row_id, true)); });
		shop->set_sell_refused_handler([this]() { show_local_notice("world.notice.not_sellable", status_kind::warning); });
		shop->set_repair_not_needed_handler([this]() { show_local_notice("feed.repair_not_needed", status_kind::warning); });
		shop->set_buyback_handler([this](int sold_index)
		                          {
			                          if (sold_index >= 0 && sold_index < static_cast<int>(m_shop_sold.size()))
			                          {
				                          send_shop_buyback_request(
					                          m_shop_sold[static_cast<std::size_t>(sold_index)].buyback_id);
			                          }
		                          });
		shop->set_repair_handler([this](std::uint64_t row_id) { send_shop_repair_request(row_id, false); });
		shop->set_repair_all_handler([this]() { send_shop_repair_request(0, true); });
		// the sell confirm shows the real dropped item + the open shop's exact offer for the units a sale sends (the
		// whole stack less the units windows hold, HB-0834; the server credits unit_offer x quantity); no offer row
		// reads as a refusal
		shop->set_sell_item_resolver(
			[this](std::uint64_t row_id, panel_item& out, int& sale)
			{
				const panel_item* owned = find_owned_item_by_row_id(row_id);
				if (owned == nullptr)
				{
					return false;
				}
				out = *owned;
				const int unit_offer = owned->shop_offer.value_or(0);
				out.sellable = unit_offer > 0;
				out.quantity = std::max(1, item_free_quantity(row_id)); // the price below matches what is sold
				sale = unit_offer * out.quantity;
				return true;
			});
		// the repair slot reads the live instance wear; sell_price rides on the panel_item so the dialog's
		// shared-formula cost read-out is exactly what the server debits
		shop->set_repair_resolver(
			[this](std::uint64_t row_id, panel_item& out, int& cur, int& max)
			{
				const panel_item* owned = find_owned_item_by_row_id(row_id);
				if (owned == nullptr)
				{
					return false;
				}
				out = *owned;
				cur = owned->current_durability;
				max = owned->max_durability;
				return true;
			});
		// the sell confirm's "skip this dialog" tick persists like the drop warning (client.json)
		shop->set_skip_change_handler([this](bool skip)
		                              {
			                              m_context.game.shop_skip_sell_confirm = skip;
			                              if (m_context.persist_game_settings)
			                              {
				                              m_context.persist_game_settings();
			                              }
		                              });
		return shop;
	}

	const hb::shared::net::npc_offering_row* in_game_screen::offering_of(std::uint32_t npc_guid,
	                                                                     std::uint32_t offering_id) const
	{
		const auto remote = m_remote_entities.find(npc_guid);
		if (remote == m_remote_entities.end())
		{
			return nullptr;
		}
		for (const hb::shared::net::npc_offering_row& offering :
		     m_context.content.offerings_of(remote->second.creature_id))
		{
			if (offering.id == offering_id)
			{
				return &offering;
			}
		}
		return nullptr;
	}

	hb::shared::game::offering_kind in_game_screen::offering_kind_of(std::uint32_t npc_guid,
	                                                                 std::uint32_t offering_id) const
	{
		const hb::shared::net::npc_offering_row* offering = offering_of(npc_guid, offering_id);
		// unresolvable: fall through to the talk path (server re-validates)
		return offering != nullptr ? static_cast<game::offering_kind>(offering->kind) : game::offering_kind::talk;
	}

	panel_item in_game_screen::make_catalog_item(std::uint32_t item_id, int quantity) const
	{
		panel_item entry;
		entry.item_id = static_cast<int>(item_id);
		entry.quantity = std::max(1, quantity);
		const hb::shared::net::item_cache_row* def = m_context.content.item_of(static_cast<std::uint16_t>(item_id));
		if (def == nullptr)
		{
			// a cache miss (an item authored after the last sync): a placeholder icon rather than a crash -
			// the same recovery the inventory stream uses
			hb::log::warning("item_id {} not in the items cache (placeholder icon)", item_id);
			return entry;
		}
		apply_item_definition(entry, *def);
		// a catalogue item displays whole: full durability of the definition's max (0/0 = indestructible)
		entry.max_durability = static_cast<int>(def->max_durability);
		entry.current_durability = static_cast<int>(def->max_durability);
		return entry;
	}

	int in_game_screen::bag_quantity_of(std::uint32_t item_id) const
	{
		int held = 0;
		for (const panel_item& owned : m_owned_items)
		{
			if (owned.item_id == static_cast<int>(item_id))
			{
				held += owned.quantity;
			}
		}
		return held;
	}

	void in_game_screen::refresh_shop_lists()
	{
		auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop);
		if (shop == nullptr)
		{
			return;
		}
		std::vector<shop_stock_entry> stock;
		stock.reserve(m_shop_stock.size());
		for (const hb::shared::net::shop_stock_row& row : m_shop_stock)
		{
			shop_stock_entry entry;
			entry.item = make_catalog_item(row.item_id, 1);
			// HB-0506: the gold part shows only when it is more than 0 - or the ware has no item cost at all (Free)
			entry.buy_price = (row.buy_price == 0 && !row.costs.empty()) ? -1 : row.buy_price;
			entry.item.shop_buy_price = static_cast<int>(row.buy_price);
			for (const hb::shared::net::shop_cost_row& cost : row.costs)
			{
				shop_cost_entry cost_entry;
				cost_entry.currency = make_catalog_item(cost.currency_item_id, 1);
				cost_entry.amount = static_cast<int>(cost.amount);
				cost_entry.held = bag_quantity_of(cost.currency_item_id);
				entry.costs.push_back(std::move(cost_entry));
			}
			const hb::shared::net::item_cache_row* definition =
				m_context.content.item_of(static_cast<std::uint16_t>(row.item_id));
			const int max_stack = definition != nullptr ? definition->max_stack : 1;
			entry.stackable = max_stack > 1;
			entry.purchase_max = hb::shared::game::shop_purchase_max(max_stack);
			if (entry.stackable)
			{
				// ONE bag stack per item_id (user, 2026-10-06): a purchase only tops up what the stack has room for.
				// A mirror of the server's rule, which refuses anything past it.
				entry.purchase_max = std::max(0, std::min(entry.purchase_max, max_stack - bag_quantity_of(row.item_id)));
			}
			stock.push_back(std::move(entry));
		}
		shop->set_stock(stock);
		std::vector<shop_sold_entry> sold;
		sold.reserve(m_shop_sold.size());
		for (const hb::shared::net::shop_sold_row& row : m_shop_sold)
		{
			shop_sold_entry entry;
			entry.item = make_catalog_item(row.item_id, static_cast<int>(row.quantity));
			// HB-0840: the sold copy's affix names and tips the row; the buy-back price stays what was paid
			entry.item.apply_affix_block(row.affix, 0);
			entry.item.uiid = row.uiid;
			entry.sale_value = row.sale_value;
			entry.item.shop_buy_price = hb::shared::game::shop_buyback_price(row.sale_value, m_shop_rates);
			sold.push_back(std::move(entry));
		}
		shop->set_sold(sold);
	}

	void in_game_screen::refresh_shop_wallet()
	{
		std::int64_t gold = 0;
		std::int64_t repair_total = 0;
		const std::uint32_t gold_item_id = m_context.content.gold_item_id();
		const auto tally = [&](const panel_item& item)
		{
			if (gold_item_id != 0 && item.item_id == gold_item_id)
			{
				gold += item.quantity;
			}
			repair_total +=
				game::shop_repair_cost(item.current_durability, item.max_durability, item.repair_value(), m_shop_rates);
		};
		for (const panel_item& owned : m_owned_items)
		{
			tally(owned);
		}
		for (const panel_item& worn : m_equipped_items)
		{
			tally(worn);
		}
		constexpr std::int64_t display_cap = std::numeric_limits<int>::max();
		m_player_gold = static_cast<int>(std::min(gold, display_cap));
		m_repair_all_cost = static_cast<int>(std::min(repair_total, display_cap));
	}

	void in_game_screen::open_sell_quantity(std::uint64_t row_id)
	{
		m_pending_sell_row_id = row_id;
		m_dialogs.open(dialog_id::quantity);
		if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
		{
			picker->set_on_result([this](bool confirmed, int quantity) { on_sell_quantity(confirmed, quantity); });
			picker->configure(std::string(lang::get("shop.sell_quantity_prompt")), item_free_quantity(row_id),
			                  std::string(lang::get("shop.sell_quantity_confirm")));
		}
	}

	void in_game_screen::on_sell_quantity(bool confirmed, int quantity)
	{
		if (confirmed && m_pending_sell_row_id != 0 && quantity > 0)
		{
			send_shop_sell_request(m_pending_sell_row_id, quantity);
		}
		m_pending_sell_row_id = 0;
	}

	void in_game_screen::send_shop_open_request(std::uint32_t npc_guid, std::uint32_t offering_id)
	{
		if (!m_networked)
		{
			return; // shops are server-run; a local test has no server to answer
		}
		hb::shared::net::shop_open_request request;
		request.npc_guid = npc_guid;
		request.offering_id = offering_id;
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_buy_request(std::uint32_t item_id, int quantity)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_buy_request request;
		request.npc_guid = m_shop_npc_guid;
		request.item_id = item_id;
		// one purchase fills at most one stack (shared shop_purchase_max; the server clamps alike)
		const hb::shared::net::item_cache_row* definition =
			m_context.content.item_of(static_cast<std::uint16_t>(item_id));
		const int max_quantity = hb::shared::game::shop_purchase_max(definition != nullptr ? definition->max_stack : 1);
		request.quantity = static_cast<std::uint32_t>(std::clamp(quantity, 1, max_quantity));
		m_connection.queue(request.serialize());
		queue_pending_purchase(static_cast<std::uint32_t>(item_id), request.quantity);
	}

	void in_game_screen::send_shop_sell_request(std::uint64_t row_id, int quantity)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_sell_request request;
		request.npc_guid = m_shop_npc_guid;
		request.row_id = row_id;
		const int free_units = item_free_quantity(row_id);
		if (free_units <= 0)
		{
			return; // every unit is held by a window (HB-0834): nothing to sell
		}
		// 0 = the whole stack on the wire, so it becomes the free units; a count never reaches held units
		request.quantity = static_cast<std::uint32_t>(quantity <= 0 ? free_units : std::min(quantity, free_units));
		m_connection.queue(request.serialize());
	}

	void in_game_screen::send_shop_buyback_request(std::uint64_t buyback_id)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_buyback_request request;
		request.npc_guid = m_shop_npc_guid;
		request.buyback_id = buyback_id;
		m_connection.queue(request.serialize());
		const auto row = std::find_if(m_shop_sold.begin(), m_shop_sold.end(),
		                              [buyback_id](const auto& sold) { return sold.buyback_id == buyback_id; });
		if (row != m_shop_sold.end())
		{
			queue_pending_purchase(row->item_id, row->quantity);
		}
	}

	void in_game_screen::send_shop_repair_request(std::uint64_t row_id, bool repair_all)
	{
		if (!m_networked || m_shop_npc_guid == 0)
		{
			return;
		}
		hb::shared::net::shop_repair_request request;
		request.npc_guid = m_shop_npc_guid;
		request.row_id = row_id;
		request.repair_all = repair_all ? 1 : 0;
		m_connection.queue(request.serialize());
	}
	void in_game_screen::handle_shop_sell_offers(const hb::shared::net::message& incoming)
	{
		const auto list = hb::shared::net::shop_sell_offers::deserialize(incoming);
		if (!list)
		{
			hb::log::warning("dropped a malformed shop_sell_offers ({} bytes); keeping current offers",
			                 incoming.payload.size());
			return;
		}
		if (list->npc_guid != m_shop_npc_guid || m_shop_npc_guid == 0)
		{
			return; // a stale list from a shop already left
		}
		m_shop_sell_offers.clear();
		for (const hb::shared::net::shop_sell_offer_row& row : list->offers)
		{
			if (row.sellable != 0 && row.unit_offer < 0)
			{
				hb::log::warning("shop_sell_offers: negative offer {} for row_id {}; shown as refused", row.unit_offer,
				                 row.row_id);
			}
			m_shop_sell_offers[row.row_id] = row.sellable != 0 ? std::max(0, static_cast<int>(row.unit_offer)) : 0;
		}
		apply_shop_sell_offers();
	}

	void in_game_screen::apply_shop_sell_offers()
	{
		for (panel_item& owned : m_owned_items)
		{
			const auto offer = m_shop_sell_offers.find(owned.row_id);
			if (m_shop_npc_guid != 0 && offer != m_shop_sell_offers.end())
			{
				owned.shop_offer = offer->second;
			}
			else
			{
				owned.shop_offer.reset();
			}
		}
	}

	void in_game_screen::clear_shop_state()
	{
		m_shop_npc_guid = 0;
		m_shop_stock.clear();
		m_shop_sold.clear();
		m_shop_sell_offers.clear();
		apply_shop_sell_offers();
	}
} // namespace hb::client
