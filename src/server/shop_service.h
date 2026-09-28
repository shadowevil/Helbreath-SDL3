#pragma once

#include "shared/db/database.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// One shop's capability set (world.db shops): which of the Buy / Sell / Repair tabs it offers. An NPC
	// links to a shop through an npc_offerings row with kind = offering_kind::shop and shop_id = this id.
	struct shop_definition
	{
		int id = 0;
		std::string internal_name; // authoring/logs only - the window title is client chrome
		bool can_buy = true;
		bool can_sell = true;
		bool can_repair = false;
	};

	// One buyable listing of a shop (world.db shop_items); the unit price lives on the item definition
	// (items.buy_price) - a per-shop override is a future column.
	struct shop_item
	{
		int id = 0;
		int shop_id = 0;
		int item_id = 0;
		int sort_order = 0;
	};

	// Loads the shop authoring tables from world.db and answers the shop handlers' lookups (does this shop
	// exist? what does it stock?). The read-only definition layer, mirroring dialogue_service; per-player
	// shop STATE (which shop a session has open) lives on the world_runtime session.
	class shop_service
	{
	public:
		// Loads both tables whole and buckets the listings under their shop ids. Returns false only on a hard
		// failure; empty tables are fine (no shops authored yet).
		[[nodiscard]] bool load(hb::shared::db::database& world);

		[[nodiscard]] const shop_definition* shop_of(int shop_id) const;
		// the shop's buyable listing, ordered for display (empty for an unknown shop)
		[[nodiscard]] const std::vector<shop_item>& items_of(int shop_id) const;

	private:
		std::unordered_map<int, shop_definition> m_shops;          // by shop id
		std::unordered_map<int, std::vector<shop_item>> m_items;   // by shop_id, sorted by sort_order
	};

} // namespace hb::server
