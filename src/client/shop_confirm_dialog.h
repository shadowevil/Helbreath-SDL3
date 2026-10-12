#pragma once

#include "dialog.h"
#include "inventory_panel.h" // panel_item (the item shown in the confirm)
#include "ui_controls.h"     // checkbox_label_gap

#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// What a shop confirm shows: a title, a prompt, the item (or a subject_name for an item-less subject, a spell -
	// magic-shop.md sect. 9), a gold price, and the sell path's optional "skip this dialog" checkbox.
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

	// The shop's modal Yes/No confirm (modeled on drop_confirm_dialog): prompt, item box + name, boxed price, the
	// optional skip checkbox; the outcome goes to the callback the spawning dialog wires in.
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
		// one answer, by button or Escape (= No): the callback, then close
		void answer(bool confirmed, screen_context& ctx);

		// Whether the subject is an item with art (the item box draws) or an item-less subject (a spell).
		[[nodiscard]] bool has_item_box() const;

		static constexpr int pad = 6;
		static constexpr int gap = 6;
		static constexpr int price_pad = 4;
		static constexpr int checkbox_h = 18;
		static constexpr int btn_w = 74; // kit_btn_l baked width
		static constexpr int btn_h = 17;
		static constexpr int btn_gap = 12;
		static constexpr int content_w = 210;
		static constexpr int item_box = 34;             // the square the item sprite is fitted into
		static constexpr int placeholder_content_h = 150; // the height minted with, before on_open fits it

		static constexpr color price_box_fill{24, 22, 20, 235};
		static constexpr color price_box_border{116, 106, 88, 255};
		static constexpr color name_color{224, 214, 190, 255};

		shop_confirm_spec m_spec;
		rich_text::paragraph m_prompt_text;
		std::function<void(bool, bool)> m_on_result;
		int m_content_h = placeholder_content_h; // fitted in on_open; drives page_content_height + the panel size

		rect m_item_box{};
		rect m_checkbox_rect{};
		rect m_yes_rect{};
		rect m_no_rect{};
		bool m_yes_hover = false;
		bool m_no_hover = false;
		bool m_checkbox_hover = false; // the cursor is on the skip row: the box brightens
		bool m_skip = false; // the "skip this dialog" checkbox (applied only on a confirmed Yes)
	};

} // namespace hb::client
