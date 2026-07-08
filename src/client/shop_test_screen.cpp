#include "shop_test_screen.h"

#ifdef DEF_CLAUDE_TESTING

#include "inventory_dialog.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace hb::client
{
namespace
{

constexpr color backdrop{20, 22, 28, 255}; // a plain dim backdrop behind the windows
constexpr int shop_panel_w = 420;          // the shop window width (shop_dialog::set_size)
constexpr int window_top = 44;
constexpr int window_gap = 4;
constexpr int bag_cols = 4;
constexpr int bag_cell = 34;
constexpr int bag_origin_x = 14;
constexpr int bag_origin_y = 34;

} // namespace

shop_test_screen::shop_test_screen(screen_context& context, std::string /*spec*/) : screen(context)
{
#pragma warning(suppress : 4996) // std::getenv is portable; MSVC's C4996 is a false alarm here
	if (const char* preview = std::getenv("HB_SHOP_CONFIRM"); preview != nullptr)
	{
		m_confirm_preview = preview;
	}
#pragma warning(suppress : 4996)
	const bool force_cue = std::getenv("HB_SHOP_DRAGCUE") != nullptr;
#pragma warning(suppress : 4996)
	const bool force_repair = std::getenv("HB_SHOP_REPAIR") != nullptr;
	seed_placeholders();
	m_dialogs.register_dialog(dialog_id::shop_buy, [this] { return make_shop(dialog_id::shop_buy); });
	m_dialogs.register_dialog(dialog_id::shop_sell, [this] { return make_shop(dialog_id::shop_sell); });
	m_dialogs.register_dialog(dialog_id::inventory, [] { return std::make_unique<inventory_dialog>(); });
	m_dialogs.open(dialog_id::shop_buy);
	m_dialogs.open(dialog_id::shop_sell);
	m_dialogs.open(dialog_id::inventory);
	if (auto* buy = m_dialogs.find_as<shop_dialog>(dialog_id::shop_buy))
	{
		buy->select_tab(shop_dialog::page_buy);
	}
	if (auto* sell = m_dialogs.find_as<shop_dialog>(dialog_id::shop_sell))
	{
		if (force_repair)
		{
			sell->select_tab(shop_dialog::page_repair);
			sell->preview_repair_item();
		}
		else
		{
			sell->select_tab(shop_dialog::page_sell);
		}
		if (force_cue)
		{
			sell->set_force_sell_cue(true);
		}
	}
}

std::unique_ptr<dialog> shop_test_screen::make_shop(dialog_id id)
{
	auto d = std::make_unique<shop_dialog>(id);
	d->set_wearer_sex(0);
	d->set_capabilities(true, true, true); // the harness shows all three tabs (Buy / Sell / Repair)
	// both instances carry every handler, so either one can sell / buy back / repair (the test focuses one per tab)
	d->set_sell_handler([this](std::uint64_t guid) { on_sell(guid); });
	d->set_buyback_handler([this](int index) { on_buyback(index); });
	d->set_skip_change_handler([this](bool skip) { m_skip_sell = skip; });
	d->set_sell_item_resolver([this](std::uint64_t guid, panel_item& out, int& sale)
	                          { return resolve_bag_item(guid, out, sale); });
	d->set_repair_resolver([this](std::uint64_t guid, panel_item& out, int& cur, int& max)
	                       { return resolve_repair_item(guid, out, cur, max); });
	d->set_repair_handler([](std::uint64_t) {});   // placeholder: the real repair lands in phase 2
	d->set_repair_all_handler([]() {});            // placeholder
	return d;
}

void shop_test_screen::seed_placeholders()
{
	m_gold = 1000; // deliberately modest so the pricier wares / buy-backs show their red "can't afford" price
	// item(display_id, name, type, sub_type, desc); sub_type = item_sub_type code (dagger=1, shield=2, feet=4,
	// shirt=5, ...), 0 = none. A mix drives the "type - sub-type" subtitle + the Sub-type filter dropdown.
	const auto item = [this](int display_id, std::string name, int type, int sub_type, std::string desc)
	{
		panel_item it;
		it.guid = m_next_guid++;
		it.display_id = display_id;
		it.item_type = type;
		it.item_sub_type = sub_type;
		it.name = std::move(name);
		it.description = std::move(desc);
		return it;
	};

	// Buy tab wares (placeholder): a Free item + priced items to exercise the price-display + filter rules
	m_stock.push_back({item(3, "Long Sword", 1, 0, "A well-balanced blade."), 500});
	m_stock.push_back({item(147, "Chain Mail", 2, 0, "Interlocking steel rings."), 1200});
	m_stock.push_back({item(22, "Wooden Shield", 2, 2, "A simple round shield."), 0}); // draws as "Free"
	m_stock.push_back({item(19, "Short Bow", 1, 0, "A hunter's bow."), 800});
	m_stock.push_back({item(146, "Leather Armor", 2, 0, "Boiled leather."), 250});
	m_stock.push_back({item(149, "Plate Mail", 2, 0, "Heavy field plate."), 3000});
	m_stock.push_back({item(1, "Dirk", 1, 1, "A short stabbing dagger."), 120});

	// Buy-back pool: previously-sold items (front = newest). Varied sale values to show the readout + grouping.
	m_pool.push_back({item(9, "Broad Sword", 1, 0, "A heavy cutting sword."), 100});
	m_pool.push_back({item(192, "Robe", 5, 5, "A plain cloth robe."), 150});
	m_pool.push_back({item(27, "Iron Shield", 2, 2, "A banded iron shield."), 300});
	m_pool.push_back({item(11, "Claymore", 1, 0, "A great two-handed sword."), 1500});
	m_pool.push_back({item(142, "Shoes", 5, 4, "Soft leather shoes."), 100});

	// Inventory (drag source): bag items laid out in a small grid on the chest panel
	const auto bag_item = [&](int idx, int display_id, std::string name, int type, int sub_type, std::string desc)
	{
		panel_item it = item(display_id, std::move(name), type, sub_type, std::move(desc));
		it.location = 0; // bag
		it.pos_x = bag_origin_x + (idx % bag_cols) * bag_cell;
		it.pos_y = bag_origin_y + (idx / bag_cols) * bag_cell;
		return it;
	};
	m_bag.push_back(bag_item(0, 5, "Sabre", 1, 0, "A curved cavalry sword."));
	m_bag.push_back(bag_item(1, 145, "Hauberk", 2, 0, "A mail hauberk."));
	m_bag.push_back(bag_item(2, 186, "Battle Axe", 1, 0, "A broad-headed axe."));
	m_bag.push_back(bag_item(3, 143, "Long Boots", 5, 4, "Sturdy leather boots."));
	m_bag.push_back(bag_item(4, 148, "Scale Mail", 2, 0, "Overlapping scales."));
}

bool shop_test_screen::resolve_bag_item(std::uint64_t guid, panel_item& out_item, int& out_sale_value) const
{
	for (const panel_item& p : m_bag)
	{
		if (p.guid == guid)
		{
			out_item = p;
			out_sale_value = shop_default_sell_price;
			return true;
		}
	}
	return false;
}

bool shop_test_screen::resolve_repair_item(std::uint64_t guid, panel_item& out_item, int& cur, int& max) const
{
	for (const panel_item& p : m_bag)
	{
		if (p.guid == guid)
		{
			out_item = p;
			out_item.sell_price = shop_default_sell_price; // the shared cost formula prices from the sell value
			cur = 450; // a damaged placeholder; the in-game path reads the live instance durability
			max = 1000;
			return true;
		}
	}
	return false;
}

void shop_test_screen::on_sell(std::uint64_t guid)
{
	const auto it =
		std::find_if(m_bag.begin(), m_bag.end(), [guid](const panel_item& p) { return p.guid == guid; });
	if (it == m_bag.end())
	{
		return;
	}
	const panel_item sold = *it;
	m_bag.erase(it);
	const int sale = shop_default_sell_price; // flat 100 for now
	m_gold += sale;
	// add to the front of the buy-back pool (newest first), capped; a sale past the cap sells but isn't tracked
	if (static_cast<int>(m_pool.size()) < hb::shared::game::shop_buyback_pool_max)
	{
		m_pool.insert(m_pool.begin(), shop_sold_entry{sold, sale});
	}
}

void shop_test_screen::on_buyback(int index)
{
	if (index < 0 || index >= static_cast<int>(m_pool.size()))
	{
		return;
	}
	const shop_sold_entry entry = m_pool[static_cast<std::size_t>(index)];
	const int price = hb::shared::game::shop_buyback_price(entry.sale_value);
	if (m_gold < price)
	{
		return; // can't afford (the placeholder wallet is deliberately large)
	}
	m_gold -= price;
	m_pool.erase(m_pool.begin() + index);
	// return the item to the bag at the next free grid cell
	panel_item back = entry.item;
	back.location = 0;
	const int idx = static_cast<int>(m_bag.size());
	back.pos_x = bag_origin_x + (idx % bag_cols) * bag_cell;
	back.pos_y = bag_origin_y + (idx / bag_cols) * bag_cell;
	m_bag.push_back(back);
}

void shop_test_screen::sync_dialogs()
{
	constexpr int sex = 0;
	if (auto* buy = m_dialogs.find_as<shop_dialog>(dialog_id::shop_buy))
	{
		buy->set_wearer_sex(sex);
		buy->set_gold(m_gold);
		buy->set_stock(m_stock);
		buy->set_sold(m_pool);
		buy->set_repair_all_cost(2500); // placeholder total (> the 1000 wallet, so it shows red)
		buy->set_position(window_gap, window_top);
	}
	if (auto* sell = m_dialogs.find_as<shop_dialog>(dialog_id::shop_sell))
	{
		sell->set_wearer_sex(sex);
		sell->set_gold(m_gold);
		sell->set_stock(m_stock);
		sell->set_sold(m_pool);
		sell->set_skip_sell_confirm(m_skip_sell);
		sell->set_repair_all_cost(2500);
		sell->set_position(window_gap + shop_panel_w + window_gap, window_top);
	}
	if (auto* inv = m_dialogs.find_as<inventory_dialog>(dialog_id::inventory))
	{
		inv->set_items(m_bag);
		inv->set_wearer_sex(sex);
		// place the bag just to the RIGHT of the two shops (its far edge may run off a 1920-wide window; the bag
		// items sit on its left, so they stay reachable as a drag source without covering either shop)
		inv->set_position(3 * window_gap + 2 * shop_panel_w, window_top);
	}
}

void shop_test_screen::handle_event(const event& incoming)
{
	m_dialogs.handle_event(incoming, m_context);
}

void shop_test_screen::update(double step_seconds)
{
	sync_dialogs();
	if (!m_previewed && !m_confirm_preview.empty())
	{
		m_previewed = true;
		const bool sell = m_confirm_preview == "sell";
		const dialog_id host = sell ? dialog_id::shop_sell : dialog_id::shop_buy;
		if (auto* shop = m_dialogs.find_as<shop_dialog>(host))
		{
			shop->preview_confirm(sell);
		}
	}
	m_dialogs.update(step_seconds, m_context);
}

void shop_test_screen::render(renderer& target)
{
	target.fill_output(backdrop);
	m_dialogs.render_under_hud(target, m_context);
	m_dialogs.render_drag_overlay(target, m_context);
	m_dialogs.render_over_hud(target, m_context);
	m_dialogs.render_tooltip_overlay(target, m_context);
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
