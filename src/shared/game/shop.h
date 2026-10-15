#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace hb::shared::game
{

	// Shop economy rules (.claude/design/plans/completed/shop-dialog.md), shared so the price the player sees is the
	// price the server debits.

	// A rate in thousandths: 1000 is 1.0.
	inline constexpr std::int64_t shop_per_mille_unit = 1000;

	// The tunable shop rates (worldserver.json "shop", HB-0311). The server rounds its config to these per-mille
	// values and sends them in world_rules, so both sides price with the same integers.
	struct shop_rates
	{
		// HB-0564: a buy-back costs exactly the sale value; kept only for the world_rules slot, sent as a neutral 1000
		static constexpr std::int32_t default_buyback_markup_per_mille = 1000;
		static constexpr std::int32_t default_repair_rate_per_mille = 500;     // a broken item costs half its sell value

		std::int32_t buyback_markup_per_mille = default_buyback_markup_per_mille;
		std::int32_t repair_rate_per_mille = default_repair_rate_per_mille;

		[[nodiscard]] bool operator==(const shop_rates&) const = default;
	};

	// The most one Buy may ask for (user, 2026-10-06): a stacking item's max_stack, so one purchase fills at most one
	// stack; anything else one at a time, and pressing Buy again buys another. An unlimited stack (-1) counts as one
	// per purchase until a cap is ruled. The server clamps a request to it; the client's stepper stops at it.
	[[nodiscard]] constexpr int shop_purchase_max(int max_stack)
	{
		return max_stack > 1 ? max_stack : 1;
	}

	// A non-negative int64 cost as an int, saturated rather than wrapped.
	[[nodiscard]] inline int shop_saturate(std::int64_t cost)
	{
		return static_cast<int>(std::clamp<std::int64_t>(cost, 0, std::numeric_limits<int>::max()));
	}

	// Gold to buy a sold item back (HB-0564): exactly what the seller received - no markup, no second city tax; 0
	// for a worthless sale.
	[[nodiscard]] constexpr int shop_buyback_price(int sale_value, const shop_rates&)
	{
		return std::max(0, sale_value);
	}

	// Gold to fully restore an item: ceil(missing/max x value x repair_rate); 0 when indestructible, whole or
	// worthless (the server refuses a worthless one rather than repairing it free).
	[[nodiscard]] inline int shop_repair_cost(int current_durability, int max_durability, int value,
	                                          const shop_rates& rates)
	{
		if (max_durability <= 0 || value <= 0)
		{
			return 0;
		}
		const int current = std::clamp(current_durability, 0, max_durability);
		if (current >= max_durability)
		{
			return 0;
		}
		// exact integer ceiling: missing x price x rate / (max x 1000)
		const std::int64_t numerator = static_cast<std::int64_t>(max_durability - current) * value *
		                               std::max(0, rates.repair_rate_per_mille);
		const std::int64_t denominator = static_cast<std::int64_t>(max_durability) * shop_per_mille_unit;
		return shop_saturate((numerator + denominator - 1) / denominator);
	}

	// THE CITY TAX (HB-0516): a server-only percentage of a shop sale, rounded down, credited to the shop's town. The
	// rate never travels; the client sees only the after-tax sell value in its item cache and the gold that moves.
	inline constexpr std::int64_t city_tax_percent_whole = 100;

	// The tax a player is charged on a trade total at a percent, rounded down; 0 for a worthless amount. The town's
	// treasury also keeps the fraction this drops and carries it to the next trade (world_runtime::credit_city_tax).
	[[nodiscard]] constexpr std::int64_t city_tax_of(std::int64_t amount, int percent)
	{
		if (amount <= 0 || percent <= 0)
		{
			return 0;
		}
		return amount * percent / city_tax_percent_whole;
	}

	// One unit's sell value after the tax: what a shop pays per unit, and what the item cache shows.
	[[nodiscard]] constexpr int after_city_tax(int value, int percent)
	{
		return value - static_cast<int>(city_tax_of(value, percent));
	}

	// The buy rate a shop may carry: 0 (pays nothing) up to the full value; 500 is 1999's half (HB-0588).
	inline constexpr std::int32_t shop_buy_rate_max = static_cast<std::int32_t>(shop_per_mille_unit);
	// 1999 halved a neutral (traveler) player's goods sale once more (Game.cpp:31089); gear is not halved.
	inline constexpr std::int64_t shop_traveler_goods_divisor = 2;

	// One unit's sale at a shop (HB-0588): pre_tax is the trade total the town taxes; unit is what the player is paid.
	struct shop_sale_offer
	{
		bool sellable = false;
		std::int64_t pre_tax = 0;
		int unit = 0;
	};

	// THE sell price, shared by the quote and the sale (1999 Game.cpp:31084-31089, 31262-31283): value x buy rate,
	// then gear (max_durability > 0) x remaining/max and refused at 0, goods halved again for a traveler, then the
	// city tax. Integer floors in that order.
	[[nodiscard]] constexpr shop_sale_offer shop_sale_unit_offer(int value, std::int32_t buy_rate_per_mille,
	                                                             int current_durability, int max_durability,
	                                                             bool traveler, int tax_percent)
	{
		std::int64_t scaled = static_cast<std::int64_t>(std::max(0, value)) *
		                      std::clamp<std::int32_t>(buy_rate_per_mille, 0, shop_buy_rate_max) / shop_per_mille_unit;
		if (max_durability > 0)
		{
			const int current = std::clamp(current_durability, 0, max_durability);
			scaled = scaled * current / max_durability;
		}
		else if (traveler)
		{
			scaled /= shop_traveler_goods_divisor;
		}
		shop_sale_offer offer;
		if (scaled <= 0)
		{
			return offer;
		}
		offer.pre_tax = std::min<std::int64_t>(scaled, std::numeric_limits<int>::max());
		offer.unit = after_city_tax(static_cast<int>(offer.pre_tax), tax_percent);
		offer.sellable = offer.unit > 0;
		return offer;
	}
} // namespace hb::shared::game
