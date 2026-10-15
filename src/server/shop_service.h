#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/util/claude_testing.h"

#include <limits>
#include <optional>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::server
{

	// One shop's capability set (hb_world shops): which of the Buy / Sell / Repair tabs it offers. An NPC
	// links to a shop through an npc_offerings row with kind = offering_kind::shop and shop_id = this id.
	struct shop_definition
	{
		int id = 0;
		std::string internal_name; // authoring/logs only - the window title is client chrome
		bool can_buy = true;
		bool can_sell = true;
		bool can_repair = false;
		// HB-0521: a sale pays floor(value x this / 1000) per unit, before the city tax
		std::int32_t buy_rate_per_mille = 1000;
		// HB-0527: the only faction that may open it (items.faction_restriction codes); 0 = anyone
		int faction_restriction = 0;
	};

	// One non-gold part of a listing's unit price (hb_world shop_item_costs, HB-0506): amount x a currency item.
	struct listing_cost
	{
		int currency_item_id = 0;
		int amount = 0;
	};

	// One buyable listing of a shop (hb_world shop_items). Its price is its shop_item_costs rows: the gold row
	// (currency 1) is gold_price, the rest are costs, each per unit bought. A listing with no cost row never loads.
	struct shop_item
	{
		int id = 0;
		int shop_id = 0;
		int item_id = 0;
		int sort_order = 0;
		int gold_price = 0;              // the gold row's amount; 0 = no gold
		std::vector<listing_cost> costs; // <= hb::shared::net::max_shop_costs, never gold, always currency items
	};

	// Loads the shop authoring tables from hb_world and answers lookups. Read-only, mirroring
	// dialogue_service; per-player shop state lives on the world_runtime session.
	class shop_service
	{
	public:
		// Loads both tables whole and buckets the listings under their shop ids. Returns false only on a hard
		// failure; empty tables are fine (no shops authored yet).
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const shop_definition* shop_of(int shop_id) const;
		// the shop's buyable listing, ordered for display (empty for an unknown shop)
		[[nodiscard]] const std::vector<shop_item>& items_of(int shop_id) const;
		// THIS shop's listing of an item, or nullptr (a forged id for another shop's stock finds nothing)
		[[nodiscard]] const shop_item* listing_of(int shop_id, int item_id) const;
#ifdef DEF_CLAUDE_TESTING
		// Self-tests author a listing in memory (HB-0506).
		void self_test_add_listing(shop_definition shop, std::vector<shop_item> listings)
		{
			m_items[shop.id] = std::move(listings);
			m_shops[shop.id] = std::move(shop);
		}
		// The load's pruning over ONE shop: its listings not in `priced` (no cost row) or in `repeated` (a currency
		// twice) drop, every other shop's stay. The count dropped.
		[[nodiscard]] std::size_t self_test_prune(int shop_id, std::unordered_set<int> priced,
		                                          const std::unordered_set<int>& repeated = {})
		{
			for (const auto& [other_shop, listings] : m_items)
			{
				for (const shop_item& listing : listings)
				{
					if (other_shop != shop_id)
					{
						priced.insert(listing.id);
					}
				}
			}
			return prune_listings(priced, {}, repeated);
		}
#endif

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

	private:
		// The largest price a cost row may hold: prices are int, and a wider amount would narrow into a wrong one.
		static constexpr std::int64_t cost_amount_min = std::numeric_limits<int>::min();
		static constexpr std::int64_t cost_amount_max = std::numeric_limits<int>::max();

		// shop_item_costs onto the loaded listings: currency items only, gold as gold_price; a listing with no row or
		// past max_shop_costs drops. False (boot refused) when an amount does not fit the int a price is held in
		// (HB-0533).
		[[nodiscard]] bool attach_costs(hb::shared::db::database& world);
		// Drops every listing with no cost row, past the cap, or naming one currency twice (HB-0531), each logged as a
		// fault; the count dropped.
		std::size_t prune_listings(const std::unordered_set<int>& priced, const std::unordered_set<int>& over_cap,
		                           const std::unordered_set<int>& repeated);

		std::unordered_map<int, shop_definition> m_shops;          // by shop id
		std::unordered_map<int, std::vector<shop_item>> m_items;   // by shop_id, sorted by sort_order
		load_report m_report;
	};

} // namespace hb::server
