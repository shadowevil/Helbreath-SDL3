#include "shop_service.h"

#include "named_columns.h"
#include "service_util.h"

#include "shared/util/log.h"

#include <algorithm>

namespace hb::server
{

	bool shop_service::load(hb::shared::db::database& world)
	{
		m_shops.clear();
		m_items.clear();
		m_report = load_report{};

		const hb::shared::db::row_set shops_rows =
			m_report.read(world, "shops", {"id", "internal_name", "can_buy", "can_sell", "can_repair"}, {});
		const named_columns shops_columns(shops_rows);
		for (const hb::shared::db::row_set::row_view row : shops_rows)
		{
			shop_definition shop;
			shop.id = static_cast<int>(shops_columns.integer(row, "id"));
			shop.internal_name = shops_columns.text(row, "internal_name");
			shop.can_buy = shops_columns.integer(row, "can_buy") != 0;
			shop.can_sell = shops_columns.integer(row, "can_sell") != 0;
			shop.can_repair = shops_columns.integer(row, "can_repair") != 0;
			m_shops.emplace(shop.id, std::move(shop));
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
		sort_buckets_by_order(m_items, &shop_item::sort_order);

		log::info("shops: loaded {} shop(s), {} listing(s)", m_shops.size(), listing_count);
		return true;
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

} // namespace hb::server
