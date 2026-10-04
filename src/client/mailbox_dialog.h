#pragma once

#include "dialog.h"

#include "renderer.h"

#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// The Mailbox window a mailbox object opens (HB-0326): a placeholder line and a bold Close. The SERVER owns
	// it - Close, a right-click and Escape all ask the server (object_dialog_close_request), and the window
	// goes when object_dialog_end arrives. Normal tier, so the player can walk away (the server closes it on range).
	class mailbox_dialog : public dialog
	{
	public:
		explicit mailbox_dialog(std::function<void()> on_close_request);

		void on_open(screen_context& ctx) override; // measures the text + button and centres, once
		void dismiss() override;                    // ask the server; never closes locally

	protected:
		// no X: the bold Close is the button (Escape and a right-click still dismiss through dismiss())
		[[nodiscard]] bool can_close() const override { return false; }
		[[nodiscard]] bool shows_close_button() const override { return false; }
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// wide enough for the placeholder to sit on one or two lines
		static constexpr int content_width = 220;
		// space above the text, between the text and the button, and under the button to the inner edge
		static constexpr int top_gap = 6;
		static constexpr int button_gap = 10;
		static constexpr int bottom_gap = 4;
		static constexpr int line_gap = 2; // extra px between wrapped lines

		std::function<void()> m_on_close_request;
		std::vector<std::string> m_lines; // the placeholder, wrapped once in on_open
		int m_line_step = 0;
		int m_block_height = 0;
		int m_button_w = 0; // the kit frame's own size, measured once in on_open
		int m_button_h = 0;
		rect m_close_rect{};
		bool m_close_hover = false;
		bool m_close_requested = false; // one request per window: the server's object_dialog_end closes it
	};

} // namespace hb::client
