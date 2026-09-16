#include "spell_shop_service.h"

#include "service_util.h"
#include "spell_service.h"

#include "shared/db/cell_readers.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>

namespace hb::server
{

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_text;

} // namespace

bool spell_shop_service::load(hb::shared::db::database& world, const spell_service& spells)
{
	m_shops.clear();
	m_listings.clear();

	int schema = 0;
	for (const hb::shared::db::applied_migration& step : world.migration_history())
	{
		schema = std::max(schema, step.version);
	}
	if (schema < spell_shop_world_schema)
	{
		// the tables do not exist yet: reading them would only add prepare failures to the log. No kind-5
		// offering exists below this schema either, so nothing can reach an empty spell shop.
		log::error("spell shops: world.db is at schema {} and this server's spell shops need world.db {} "
		           "(design/plans/completed/magic-shop.md sect. 6) - no spell shop is loaded until it is migrated",
		           schema, spell_shop_world_schema);
		return true;
	}

	for (const hb::shared::db::row& row : world.select("spell_shops", {"id", "internal_name"}, {}))
	{
		spell_shop_definition shop;
		shop.id = static_cast<int>(cell_int(row, "id"));
		shop.internal_name = cell_text(row, "internal_name");
		m_shops.emplace(shop.id, std::move(shop));
	}

	std::size_t listing_count = 0;
	for (const hb::shared::db::row& row :
	     world.select("spell_shop_spells", {"id", "spell_shop_id", "spell_id", "sort_order"}, {}))
	{
		spell_shop_listing listing;
		listing.id = static_cast<int>(cell_int(row, "id"));
		listing.spell_shop_id = static_cast<int>(cell_int(row, "spell_shop_id"));
		listing.spell_id = static_cast<int>(cell_int(row, "spell_id"));
		listing.sort_order = static_cast<int>(cell_int(row, "sort_order"));
		if (!m_shops.contains(listing.spell_shop_id))
		{
			log::warning("spell shops: listing {} references unknown spell shop {} (skipped)", listing.id,
			             listing.spell_shop_id);
			continue;
		}
		if (spells.definition_of(listing.spell_id) == nullptr)
		{
			// a listing naming a spell the catalog does not hold could be shown by nobody and learned by
			// nobody - drop it loudly so the authoring hole is visible at boot, not as a silently short list
			log::warning("spell shops: listing {} of spell shop {} references unknown spell {} (skipped)",
			             listing.id, listing.spell_shop_id, listing.spell_id);
			continue;
		}
		m_listings[listing.spell_shop_id].push_back(listing);
		++listing_count;
	}
	sort_buckets_by_order(m_listings, &spell_shop_listing::sort_order);

	for (const auto& [shop_id, listings] : m_listings)
	{
		if (listings.size() > hb::shared::net::max_spell_shop_rows)
		{
			// spell_shop_open carries at most this many rows, so the tail would be listed here and never
			// shown - say so at boot rather than let the list end short without a word
			log::warning("spell shops: spell shop {} lists {} spell(s) but spell_shop_open carries at most {} - "
			             "the rows past it are never sent", shop_id, listings.size(),
			             hb::shared::net::max_spell_shop_rows);
		}
	}

	log::info("spell shops: loaded {} spell shop(s), {} listing(s)", m_shops.size(), listing_count);
	return true;
}

const spell_shop_definition* spell_shop_service::shop_of(int spell_shop_id) const
{
	const auto found = m_shops.find(spell_shop_id);
	return found != m_shops.end() ? &found->second : nullptr;
}

const std::vector<spell_shop_listing>& spell_shop_service::spells_of(int spell_shop_id) const
{
	static const std::vector<spell_shop_listing> none;
	const auto found = m_listings.find(spell_shop_id);
	return found != m_listings.end() ? found->second : none;
}

bool spell_shop_service::sells(int spell_shop_id, int spell_id) const
{
	const std::vector<spell_shop_listing>& listings = spells_of(spell_shop_id);
	return std::any_of(listings.begin(), listings.end(),
	                   [spell_id](const spell_shop_listing& listing) { return listing.spell_id == spell_id; });
}

} // namespace hb::server
