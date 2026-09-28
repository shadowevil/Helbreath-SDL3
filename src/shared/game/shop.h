#pragma once

#include <algorithm>
#include <cmath>

namespace hb::shared::game
{

	// Shop economy rules (.claude/design/plans/completed/shop-dialog.md) - the single source shared by the client's price
	// display and the server's authoritative charge, so the number the player sees is always the number
	// the server debits.

	// the Gold currency item's world.db items(id): the wallet every shop transaction debits/credits. The
	// client also resolves the coin icon for price readouts from this id through the items cache.
	inline constexpr int gold_item_id = 12;

	// the buy-back pool holds at most this many previously-sold items per character; a sale past the cap
	// still goes through but is NOT tracked for buy-back.
	inline constexpr int shop_buyback_pool_max = 12;

	// the largest quantity a single Buy transaction may request (matches the client's +/- stepper cap).
	inline constexpr int shop_max_buy_quantity = 99;

	// buying back costs 15% more than the item sold for, so sell/rebuy churn is not free.
	inline constexpr double shop_buyback_markup = 1.15;

	// the repair-cost slope: a fully broken item costs about half its sell value to restore.
	inline constexpr double shop_repair_rate = 0.5;

	[[nodiscard]] inline int shop_buyback_price(int sale_value)
	{
		return static_cast<int>(std::lround(static_cast<double>(sale_value) * shop_buyback_markup));
	}

	// Gold to fully restore an item: ceil(missing/max * sell_price * repair_rate). 0 when the item is
	// indestructible, already whole, or worthless (sell_price <= 0 repairs for nothing -> the server
	// refuses, so a valueless item simply cannot be repaired rather than being repaired for free).
	[[nodiscard]] inline int shop_repair_cost(int current_durability, int max_durability, int sell_price)
	{
		if (max_durability <= 0 || sell_price <= 0)
		{
			return 0;
		}
		const int current = std::clamp(current_durability, 0, max_durability);
		if (current >= max_durability)
		{
			return 0;
		}
		const double missing_fraction =
			static_cast<double>(max_durability - current) / static_cast<double>(max_durability);
		return static_cast<int>(std::ceil(missing_fraction * static_cast<double>(sell_price) * shop_repair_rate));
	}

} // namespace hb::shared::game
