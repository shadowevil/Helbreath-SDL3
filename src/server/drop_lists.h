#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/affix.h"
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// One granted stack out of a roll.
	struct drop_grant
	{
		std::int64_t item_id = 0; // hb_world items(id)
		int qty = 1;
	};

	// An inclusive integer draw in [low, high]: the world's rng.range, or a scripted one in a self-test.
	using drop_draw = std::function<int(int, int)>;

	// A drop chance in ten-thousandths: DECIMAL(5,4) exactly, the scale the affix stores roll on too.
	inline constexpr int drop_chance_scale = hb::shared::game::affix_roll_chance_scale;
	// A chance's draw is r in [1, scale], a success when r <= the chance.
	inline constexpr int drop_first_chance_tick = 1;

	// A chance times a multiplier, rounded and kept inside [0, scale].
	[[nodiscard]] inline int scaled_drop_chance(int chance, double multiplier)
	{
		const long long ticks = std::llround(static_cast<double>(chance) * multiplier);
		return static_cast<int>(std::clamp<long long>(ticks, 0, drop_chance_scale));
	}

	// One draw against a chance (already scaled): true on a success.
	[[nodiscard]] inline bool drop_chance_hits(int chance, const drop_draw& draw)
	{
		return draw(drop_first_chance_tick, drop_chance_scale) <= chance;
	}

	// One hb_world drop_list_entries row (HB-0875), its chance in ten-thousandths (DECIMAL(5,4) 0.2500 -> 2500).
	struct drop_list_entry
	{
		std::int64_t item_id = 0;
		int chance = 0;
		int item_value = 0; // items.value: the tie break among equal chances, higher first
		int qty_min = 1;    // the stack is uniform in [qty_min, qty_max]
		int qty_max = 1;
	};

	// One hb_world drop_lists row, its entries split for the rarest-first roll.
	struct drop_list
	{
		std::vector<drop_list_entry> ordered; // below 1.0: chance ascending, then value descending, then item id
		std::vector<drop_list_entry> certain; // at 1.0: the one pool rolled last, by item id
	};

	// THE CREATURE DROP LISTS (HB-0875): hb_world drop_lists and drop_list_entries, loaded whole and immutable. A list
	// rolls ONE item by the binding rarest-first rule; the drop_tables (gathering yields) use the same roll.
	class drop_list_catalog
	{
	public:
		// Reads the lists, their entries and every item's value; a row outside the table's CHECKs or keys is a fault,
		// logged and left out.
		void load(hb::shared::db::database& world, load_report& report);

		// The list's one roll: each ordered entry against its own chance (times `chance_multiplier`), the first
		// success wins; all failing, one of the 1.0 pool evenly; nothing else = nullopt.
		[[nodiscard]] static std::optional<drop_grant> roll(const drop_list& list, double chance_multiplier,
		                                                    const drop_draw& draw);

		[[nodiscard]] const drop_list* list_of(std::int64_t drop_list_id) const;
		// A list by its drop_lists.name, or nullptr.
		[[nodiscard]] const drop_list* list_named(std::string_view name) const;
		[[nodiscard]] std::size_t size() const
		{
			return m_lists.size();
		}

		// Sorts entries into a list's two parts (load uses it; so does the self-test seam).
		[[nodiscard]] static drop_list make_list(std::vector<drop_list_entry> entries);

#ifdef DEF_CLAUDE_TESTING
		void self_test_define(std::int64_t drop_list_id, std::vector<drop_list_entry> entries);
		// The order, the first-success stop, all-fail empty, the 1.0 pool and the multiplier, on scripted draws.
		[[nodiscard]] static bool self_test_roll();
#endif

	private:
		std::unordered_map<std::int64_t, drop_list> m_lists;
		std::unordered_map<std::string, std::int64_t> m_ids_by_name; // drop_lists.name -> id
	};

} // namespace hb::server
