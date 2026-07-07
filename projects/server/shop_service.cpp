#include "shop_service.h"

#include "shared/db/cell_readers.h"
#include "shared/util/log.h"

#include <algorithm>

namespace hb::server
{

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_text;

} // namespace

bool shop_service::load(hb::shared::db::database& world)
{
	m_shops.clear();
	m_items.clear();

	for (const hb::shared::db::row& row :
	     world.select("shops", {"id", "internal_name", "can_buy", "can_sell", "can_repair"}, {}))
	{
		shop_definition shop;
		shop.id = static_cast<int>(cell_int(row, "id"));
		shop.internal_name = cell_text(row, "internal_name");
		shop.can_buy = cell_int(row, "can_buy") != 0;
		shop.can_sell = cell_int(row, "can_sell") != 0;
		shop.can_repair = cell_int(row, "can_repair") != 0;
		m_shops.emplace(shop.id, std::move(shop));
	}

	std::size_t listing_count = 0;
	for (const hb::shared::db::row& row :
	     world.select("shop_items", {"id", "shop_id", "item_id", "sort_order"}, {}))
	{
		shop_item listing;
		listing.id = static_cast<int>(cell_int(row, "id"));
		listing.shop_id = static_cast<int>(cell_int(row, "shop_id"));
		listing.item_id = static_cast<int>(cell_int(row, "item_id"));
		listing.sort_order = static_cast<int>(cell_int(row, "sort_order"));
		if (!m_shops.contains(listing.shop_id))
		{
			// a listing whose shop is missing can never be shown NOR bought - drop it loudly so a bad
			// authoring edit is visible at boot instead of as silently absent stock
			log::warning("shops: listing {} references unknown shop {} (skipped)", listing.id, listing.shop_id);
			continue;
		}
		m_items[listing.shop_id].push_back(listing);
		++listing_count;
	}
	for (auto& [shop_id, items] : m_items)
	{
		std::sort(items.begin(), items.end(),
		          [](const shop_item& a, const shop_item& b) { return a.sort_order < b.sort_order; });
	}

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
