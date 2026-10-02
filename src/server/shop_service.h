#pragma once

#include "service_util.h"

#include "shared/db/database.h"

#include <string>
#include <unordered_map>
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
	};

	// One buyable listing of a shop (hb_world shop_items); the unit price lives on the item definition
	// (items.buy_price) - a per-shop override is a future column.
	struct shop_item
	{
		int id = 0;
		int shop_id = 0;
		int item_id = 0;
		int sort_order = 0;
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

		// What the last load dropped or repaired, and whether a read failed (HB-0253: a live reload is judged by it).
		[[nodiscard]] const load_report& report() const { return m_report; }

	private:
		std::unordered_map<int, shop_definition> m_shops;          // by shop id
		std::unordered_map<int, std::vector<shop_item>> m_items;   // by shop_id, sorted by sort_order
		load_report m_report;
	};

} // namespace hb::server
