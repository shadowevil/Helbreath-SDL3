#pragma once

#include "dialog.h"
#include "inventory_panel.h" // panel_item (the item shown in the confirm)

#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// What a shop confirm shows: a title (header plate), a one-line prompt, the item (its box + name), the gold
	// price to charge, and whether to show the "skip this dialog" checkbox (the sell path only). The buy-back
	// path reuses the same modal with show_skip = false.
	//
	// A SUBJECT WITH NO ITEM ART - a spell at the magic shop (.claude/design/plans/completed/magic-shop.md sect. 9) - sets
	// subject_name instead: the confirm then draws that name where the item's name sits, draws no item box, and
	// ignores `item`. One modal for both, so the chrome, the price box and the Yes / No row stay one draw.
	struct shop_confirm_spec
	{
		std::string title;
		std::string prompt;
		panel_item item;
		std::string subject_name; // non-empty = an item-less subject (a spell): drawn in place of item + box
		int wearer_sex = 0;
		int price = 0;          // the gold amount (a sale value, the buy-back price, or a spell's learn cost)
		bool show_skip = false; // draw the "skip this dialog" checkbox
	};

	// A modal Yes/No confirm for the shop, modeled on drop_confirm_dialog: the prompt, the item box + name, the
	// gold price wrapped in a box, an optional "skip this dialog" checkbox, and Yes / No buttons. The outcome
	// (confirmed + the checkbox state) is delivered through the callback the spawning shop dialog wires in.
	class shop_confirm_dialog : public notification_dialog
	{
	public:
		shop_confirm_dialog(shop_confirm_spec spec, std::function<void(bool confirmed, bool skip)> on_result);

		void on_open(screen_context& ctx) override; // fit the panel to its content, then centre on the window
		[[nodiscard]] bool shows_close_button() const override { return false; } // Yes / No are the only way out

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// Whether the subject is an item with art (the item box draws) or an item-less subject (a spell).
		[[nodiscard]] bool has_item_box() const;

		shop_confirm_spec m_spec;
		std::function<void(bool, bool)> m_on_result;
		int m_content_h = 150; // fitted in on_open; drives page_content_height + the panel size

		rect m_item_box{};
		rect m_checkbox_rect{};
		rect m_yes_rect{};
		rect m_no_rect{};
		bool m_yes_hover = false;
		bool m_no_hover = false;
		bool m_skip = false; // the "skip this dialog" checkbox (applied only on a confirmed Yes)
	};

} // namespace hb::client
