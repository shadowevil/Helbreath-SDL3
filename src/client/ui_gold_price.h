#pragma once

#include "renderer.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace hb::client
{

	struct screen_context;
	class font;

	// The kit price read-out (lifted from the shop, HB-0772): the shop cards, the shop confirm, the studying spell book
	// and the mailbox share it. price < 0 draws nothing (not for sale), 0 draws "Free", > 0 the gold coin + the grouped
	// value, red when not `affordable`. Everything draws in the dialog label face, shadowed.
	class gold_price
	{
	public:
		static void draw(renderer& target, screen_context& ctx, int x, int y, int price, bool affordable = true);
		[[nodiscard]] static int width(screen_context& ctx, int price); // the same width, 0 when nothing draws
		// Any currency item the same way gold draws: its icon (centred on the label line) + the amount, so every
		// currency of a listing reads "<icon> <amount>" on one shared line (HB-0528).
		static void draw_currency(renderer& target, screen_context& ctx, int x, int y, std::uint32_t currency_item_id,
		                          std::string_view amount_text, const color& ink);
		[[nodiscard]] static int currency_width(screen_context& ctx, std::uint32_t currency_item_id,
		                                        std::string_view amount_text);
		// the width of an amount (or a fixed label beside a price) in `face`, measured once per bake (text_memo)
		[[nodiscard]] static int amount_width(font& face, std::string_view amount_text);

	private:
		static constexpr int no_coin_display_id = -1; // coin_display_id when the currency has no items row
		static constexpr int coin_gap = 3; // between the coin and the amount

		[[nodiscard]] static int coin_display_id(screen_context& ctx, std::uint32_t currency_item_id);
		// the icon scaled to the label line height; {0, 0} while its display cannot resolve
		[[nodiscard]] static std::pair<int, int> coin_dims(screen_context& ctx, std::uint32_t currency_item_id);
		static constexpr std::size_t amount_width_cache_cap = 512; // past this many the memo starts over
	};

} // namespace hb::client
