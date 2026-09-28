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

		// --- THE GATE ASKS THE TABLE, NOT THE MIGRATION NUMBER (Schemata) ---
		//
		// This used to be `max(migration_history().version) < 118`: the highest .sql migration applied. Schema is
		// now code-first - ensure_schema builds these tables from C++ models compiled into THIS binary, and the
		// .sql files that remain carry data only - so the migration history no longer numbers the structure, and a
		// database created under the new path records none of the legacy 144. Left as it was, the gate would have
		// read 0 on a fresh world.db and refused to load the whole magic shop with the tables sitting right there.
		//
		// What the gate always meant is "can these tables be read", so that is what it asks. count() returns -1
		// when the statement will not prepare, at the cost of the one prepare failure the gate exists to keep out
		// of the log rather than the two the reads below would produce.
		//
		// THE MESSAGE REPORTS THE OBSERVATION, NOT A VERDICT, and that is deliberate: -1 conflates "no such table"
		// with any other reason the statement would not prepare, so claiming a specific schema state here would be
		// the same overreach as the migration number it replaced. The gate is KEPT even though the world server -
		// always world.db's authority today - should no longer be able to reach it: nothing structurally enforces
		// that invariant, and a guard is not dead just because today's call graph makes it unreachable.
		if (world.count("spell_shops", {}) < 0)
		{
			// No kind-5 offering can exist without the tables either, so nothing can reach an empty spell shop.
			log::error("spell shops: world.db spell_shops could not be read - the query would not prepare, so the "
			           "table is absent or the connection refused it. No spell shop is loaded "
			           "(.claude/design/plans/completed/magic-shop.md sect. 6)");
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
