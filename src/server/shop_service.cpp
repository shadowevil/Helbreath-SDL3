#include "shop_service.h"

#include "named_columns.h"
#include "service_util.h"

#include "shared/game/item.h"
#include "shared/game/shop.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <unordered_set>

namespace hb::server
{

	bool shop_service::load(hb::shared::db::database& world)
	{
		m_shops.clear();
		m_items.clear();
		m_report = load_report{};

		const hb::shared::db::row_set shops_rows =
			m_report.read(world, "shops", {"id", "internal_name", "can_buy", "can_sell", "can_repair", "buy_rate", "faction_restriction"}, {});
		const named_columns shops_columns(shops_rows);
		for (const hb::shared::db::row_set::row_view row : shops_rows)
		{
			shop_definition shop;
			shop.id = static_cast<int>(shops_columns.integer(row, "id"));
			shop.internal_name = shops_columns.text(row, "internal_name");
			shop.can_buy = shops_columns.integer(row, "can_buy") != 0;
			shop.can_sell = shops_columns.integer(row, "can_sell") != 0;
			shop.can_repair = shops_columns.integer(row, "can_repair") != 0;
			// held one past either end so the range check below still sees an out-of-range rate
			shop.buy_rate_per_mille = static_cast<std::int32_t>(std::clamp<std::int64_t>(
				shops_columns.integer(row, "buy_rate"), -1, hb::shared::game::shop_buy_rate_max + 1));
			shop.faction_restriction = static_cast<int>(shops_columns.integer(row, "faction_restriction"));
			m_shops.emplace(shop.id, std::move(shop));
		}
		// HB-0588: any rate from 0 to the full value; the client is shown each sale's exact offer (shop_sell_offers).
		bool rates_valid = true;
		for (const auto& [shop_id, shop] : m_shops)
		{
			if (shop.buy_rate_per_mille < 0 || shop.buy_rate_per_mille > hb::shared::game::shop_buy_rate_max)
			{
				log::error("shops: shop {} '{}' has buy_rate {} - outside 0..{}", shop_id, shop.internal_name,
				           shop.buy_rate_per_mille, hb::shared::game::shop_buy_rate_max);
				rates_valid = false;
			}
		}
		if (!rates_valid)
		{
			return false;
		}

		std::size_t listing_count = 0;
		const hb::shared::db::row_set shop_items_rows =
			m_report.read(world, "shop_items", {"id", "shop_id", "item_id", "sort_order"}, {});
		const named_columns shop_items_columns(shop_items_rows);
		for (const hb::shared::db::row_set::row_view row : shop_items_rows)
		{
			shop_item listing;
			listing.id = static_cast<int>(shop_items_columns.integer(row, "id"));
			listing.shop_id = static_cast<int>(shop_items_columns.integer(row, "shop_id"));
			listing.item_id = static_cast<int>(shop_items_columns.integer(row, "item_id"));
			listing.sort_order = static_cast<int>(shop_items_columns.integer(row, "sort_order"));
			if (!m_shops.contains(listing.shop_id))
			{
				// a listing whose shop is missing can never be shown NOR bought - drop it loudly so a bad
				// authoring edit is visible at boot instead of as silently absent stock
				m_report.fault("shops: listing {} references unknown shop {} (skipped)", listing.id, listing.shop_id);
				continue;
			}
			m_items[listing.shop_id].push_back(listing);
			++listing_count;
		}
		if (!attach_costs(world))
		{
			return false;
		}
		sort_buckets_by_order(m_items, &shop_item::sort_order);
		if (!load_warehouse_stages(world))
		{
			return false; // HB-0896: a stage table the warehouse cannot serve refuses the group, as at boot
		}

		log::info("shops: loaded {} shop(s), {} listing(s)", m_shops.size(), listing_count);
		return true;
	}

	bool shop_service::attach_costs(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		// Only a currency item may be a price (HB-0506); the gold row is the listing's gold part (HB-0521).
		std::unordered_set<int> currencies;
		game::gold_item_finder gold_finder;
		const hb::shared::db::row_set item_rows = m_report.read(world, "items", {"id", "item_type", "item_sub_type"}, {});
		const named_columns item_columns(item_rows);
		for (const hb::shared::db::row_set::row_view row : item_rows)
		{
			gold_finder.add(static_cast<int>(item_columns.integer(row, "id")),
			                static_cast<int>(item_columns.integer(row, "item_type")),
			                static_cast<int>(item_columns.integer(row, "item_sub_type")));
			if (item_columns.integer(row, "item_type") == static_cast<int>(game::item_type::currency))
			{
				currencies.insert(static_cast<int>(item_columns.integer(row, "id")));
			}
		}
		const int gold_item_id = gold_finder.unique().value_or(0); // item_service refuses boot without exactly one
		std::unordered_map<int, shop_item*> by_listing;
		for (auto& [shop_id, listings] : m_items)
		{
			for (shop_item& listing : listings)
			{
				by_listing.emplace(listing.id, &listing);
			}
		}
		std::unordered_set<int> over_cap;
		std::unordered_set<int> priced;
		// The table's key forbids a currency twice on one listing; a repeat means the rows cannot be trusted, so the
		// listing goes whole rather than charging a guess (HB-0531).
		std::unordered_set<int> repeated;
		std::set<std::pair<int, int>> seen_costs;
		const hb::shared::db::row_set cost_rows =
			m_report.read(world, "shop_item_costs", {"shop_item_id", "currency_item_id", "amount"}, {});
		const named_columns cost_columns(cost_rows);
		bool amounts_fit = true;
		for (const hb::shared::db::row_set::row_view row : cost_rows)
		{
			const std::int64_t raw_amount = cost_columns.integer(row, "amount");
			if (raw_amount < cost_amount_min || raw_amount > cost_amount_max)
			{
				log::error("shops: listing {} costs {} of item {} - outside the price range {} to {} (boot refused)",
				           cost_columns.integer(row, "shop_item_id"), raw_amount,
				           cost_columns.integer(row, "currency_item_id"), cost_amount_min, cost_amount_max);
				amounts_fit = false;
				continue;
			}
			const int listing_id = static_cast<int>(cost_columns.integer(row, "shop_item_id"));
			listing_cost cost;
			cost.currency_item_id = static_cast<int>(cost_columns.integer(row, "currency_item_id"));
			cost.amount = static_cast<int>(raw_amount);
			const auto found = by_listing.find(listing_id);
			if (found == by_listing.end())
			{
				m_report.fault("shops: cost of listing {} - no such listing (skipped)", listing_id);
				continue;
			}
			if (!currencies.contains(cost.currency_item_id) || cost.amount <= 0)
			{
				m_report.fault("shops: listing {} costs {} x item {}, not a currency (skipped)", listing_id,
				               cost.amount, cost.currency_item_id);
				continue;
			}
			if (!seen_costs.emplace(listing_id, cost.currency_item_id).second)
			{
				repeated.insert(listing_id);
				continue;
			}
			priced.insert(listing_id);
			if (cost.currency_item_id == gold_item_id)
			{
				found->second->gold_price = cost.amount;
				continue;
			}
			found->second->costs.push_back(cost);
			if (found->second->costs.size() > hb::shared::net::max_shop_costs)
			{
				over_cap.insert(listing_id);
			}
		}
		prune_listings(priced, over_cap, repeated);
		return amounts_fit;
	}

	std::size_t shop_service::prune_listings(const std::unordered_set<int>& priced, const std::unordered_set<int>& over_cap,
	                                         const std::unordered_set<int>& repeated)
	{
		// Past the cap the listing goes whole: a price shown or charged in part would be a wrong price. A listing with
		// no cost row has no price, and is never free (HB-0521).
		std::size_t dropped = 0;
		for (auto& [shop_id, listings] : m_items)
		{
			std::erase_if(listings, [&](const shop_item& listing)
			{
				if (!priced.contains(listing.id))
				{
					m_report.fault("shops: listing {} (item {}) has no cost row (dropped)", listing.id, listing.item_id);
					++dropped;
					return true;
				}
				if (repeated.contains(listing.id))
				{
					m_report.fault("shops: listing {} names one currency in two cost rows (dropped)", listing.id);
					++dropped;
					return true;
				}
				if (over_cap.contains(listing.id))
				{
					m_report.fault("shops: listing {} has {} costs, over the {} cap (dropped)", listing.id,
					               listing.costs.size(), hb::shared::net::max_shop_costs);
					++dropped;
					return true;
				}
				return false;
			});
		}
		return dropped;
	}

	const shop_item* shop_service::listing_of(int shop_id, int item_id) const
	{
		for (const shop_item& listing : items_of(shop_id))
		{
			if (listing.item_id == item_id)
			{
				return &listing;
			}
		}
		return nullptr;
	}

	const shop_definition* shop_service::shop_of(int shop_id) const
	{
		const auto found = m_shops.find(shop_id);
		return found != m_shops.end() ? &found->second : nullptr;
	}

	const std::vector<shop_item>& shop_service::items_of(int shop_id) const
	{
		static const std::vector<shop_item> none;
		const auto found = m_items.find(shop_id);
		return found != m_items.end() ? found->second : none;
	}

	// --- HB-0896: the warehouse capacity stages ---

	const std::vector<warehouse_stage>& shop_service::warehouse_stages_of(hb::shared::net::warehouse_tab tab) const
	{
		return m_warehouse_stages[warehouse_tab_index(tab)];
	}

	std::string shop_service::warehouse_stages_fault(const std::vector<warehouse_stage>& stages)
	{
		namespace net = hb::shared::net;
		if (stages.size() > net::warehouse_stages_max + 1)
		{
			return std::format("{} stages, past the base and {} more", stages.size(), net::warehouse_stages_max);
		}
		std::int64_t total = 0;
		for (std::size_t index = 0; index < stages.size(); ++index)
		{
			const warehouse_stage& stage = stages[index];
			if (stage.stage != static_cast<int>(index))
			{
				return std::format("stage {} stands where stage {} belongs (stages run from 0 with no gap)", stage.stage,
				                   index);
			}
			if (stage.slots <= 0 || stage.slots > std::numeric_limits<std::uint16_t>::max())
			{
				return std::format("stage {} adds {} slots", stage.stage, stage.slots);
			}
			const bool costed = stage.cost_item_id > 0 && stage.cost_quantity > 0;
			const bool free = stage.cost_item_id == 0 && stage.cost_quantity == 0;
			if (index == 0 ? !free : !costed)
			{
				return std::format("stage {} costs {} of item {} (the base costs nothing, every other stage something)",
				                   stage.stage, stage.cost_quantity, stage.cost_item_id);
			}
			total += stage.slots;
		}
		// HB-0896: a full tab may still grow past its stages (a refused store's overflow row, a merge into an over-
		// capacity tab under C.7); this many rows of the frame stay free for that, so a full tab always opens.
		constexpr std::int64_t overflow_headroom_rows = 20;
		const std::int64_t authored_max = static_cast<std::int64_t>(net::warehouse_rows_max) - overflow_headroom_rows;
		if (total > authored_max)
		{
			return std::format("every stage together holds {} rows, past the {} one tab may send less {} kept for "
			                   "overflow",
			                   total, net::warehouse_rows_max, overflow_headroom_rows);
		}
		return {};
	}

	bool shop_service::load_warehouse_stages(hb::shared::db::database& world)
	{
		namespace net = hb::shared::net;
		for (std::vector<warehouse_stage>& tab_stages : m_warehouse_stages)
		{
			tab_stages.clear();
		}
		const hb::shared::db::row_set rows =
			m_report.read(world, "warehouse_stages", {"id", "tab", "stage", "slots", "cost_item_id", "cost_quantity"}, {});
		const named_columns columns(rows);
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t tab = columns.integer(row, "tab");
			if (tab < 0 || tab > std::numeric_limits<std::uint8_t>::max() || !net::is_warehouse_tab(static_cast<std::uint8_t>(tab)))
			{
				log::error("warehouse: stage row {} names tab {} (1 character, 2 shared)", columns.integer(row, "id"), tab);
				return false;
			}
			warehouse_stage stage;
			stage.stage = static_cast<int>(columns.integer(row, "stage"));
			stage.slots = static_cast<int>(columns.integer(row, "slots"));
			stage.cost_item_id = static_cast<int>(columns.integer(row, "cost_item_id")); // NULL reads 0
			stage.cost_quantity = static_cast<int>(columns.integer(row, "cost_quantity"));
			m_warehouse_stages[warehouse_tab_index(static_cast<net::warehouse_tab>(tab))].push_back(stage);
		}
		bool valid = true;
		for (std::size_t index = 0; index < m_warehouse_stages.size(); ++index)
		{
			std::vector<warehouse_stage>& tab_stages = m_warehouse_stages[index];
			std::ranges::sort(tab_stages, {}, &warehouse_stage::stage);
			const std::string fault = warehouse_stages_fault(tab_stages);
			if (!fault.empty())
			{
				log::error("warehouse: tab {} stages refused - {}",
				           index + static_cast<std::size_t>(net::warehouse_tab::character), fault);
				valid = false;
			}
		}
		if (valid)
		{
			log::info("warehouse: loaded {} character and {} shared stage(s)",
			          warehouse_stages_of(net::warehouse_tab::character).size(),
			          warehouse_stages_of(net::warehouse_tab::shared).size());
		}
		return valid;
	}

} // namespace hb::server
