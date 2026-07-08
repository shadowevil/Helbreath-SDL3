#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "dialog.h"          // dialog_manager
#include "inventory_panel.h" // panel_item
#include "screen.h"
#include "shop_dialog.h" // shop_stock_entry / shop_sold_entry

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace hb::client
{

// DEV harness (--start-screen shop-test) for the buy/sell shop dialog. Owns a dialog manager hosting TWO shop
// windows side by side - one opened on the Buy tab, one on the Sell tab - plus an inventory window as a real
// drag source, so drag-to-sell + the confirms exercise end to end without a server. All state (gold, wares,
// the buy-back pool, the bag) is local placeholder data mutated by the same handlers the real feature will
// wire to the server, so the whole flow is clickable for design review. DEF_CLAUDE_TESTING only.
class shop_test_screen : public screen
{
public:
	explicit shop_test_screen(screen_context& context, std::string spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;
	[[nodiscard]] bool fills_ui() const override { return true; } // two windows side by side need the width
	[[nodiscard]] double fade_in_duration() const override { return 0.0; } // dev screen: no fade (crisp capture)

private:
	std::unique_ptr<dialog> make_shop(dialog_id id);
	void seed_placeholders();
	void sync_dialogs(); // feed the live placeholder state into the windows + hold their positions
	void on_sell(std::uint64_t guid);
	void on_buyback(int index);
	[[nodiscard]] bool resolve_bag_item(std::uint64_t guid, panel_item& out_item, int& out_sale_value) const;
	[[nodiscard]] bool resolve_repair_item(std::uint64_t guid, panel_item& out_item, int& cur, int& max) const;

	dialog_manager m_dialogs;
	int m_gold = 0;
	bool m_skip_sell = false;
	std::vector<shop_stock_entry> m_stock;
	std::vector<shop_sold_entry> m_pool; // the buy-back pool (front = newest)
	std::vector<panel_item> m_bag;       // the inventory drag source
	std::uint64_t m_next_guid = 1000;

	// capture hook (env HB_SHOP_CONFIRM = "sell" | "buyback"): auto-open a confirm on the first update so a
	// headless run can screenshot the modal. Empty = no preview.
	std::string m_confirm_preview;
	bool m_previewed = false;
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
