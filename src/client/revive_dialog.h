#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"

#include <functional>

namespace hb::client
{

	struct screen_context;

	// The "You have died" window: NORMAL-tier, and only its bold Revive or leaving the world clears it; a forced
	// choice, so Escape does nothing here (see .claude/design/decisions/dialog-base-and-routing.md)
	class revive_dialog : public dialog
	{
	public:
		explicit revive_dialog(std::function<void()> on_revive);

		[[nodiscard]] bool dismissable() const override { return false; } // a forced choice: Escape never closes this
		[[nodiscard]] bool is_popup() const override { return true; } // a normal-tier alert the manager keeps centred

	protected:
		[[nodiscard]] bool can_close() const override { return false; }        // cannot be closed - revive (or leave)
		[[nodiscard]] bool shows_close_button() const override { return false; } // ...and no dead X socket in the header
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr int panel_width = 240;
		static constexpr int panel_height = 120;
		static constexpr int viewport_headroom = 44; // keeps the content under the interior viewport: no scrollbar
		static constexpr int content_region_height = panel_height - viewport_headroom;
		static constexpr int line_gap = 2;       // extra px between wrapped message lines
		static constexpr int message_top_pad = 8;

		rich_text::paragraph m_body; // the death message, laid out once
		static constexpr int btn_bottom_pad = 8;

		std::function<void()> m_on_revive;
		kit_button m_revive{ui_widgets::kit_btn_l_normal, kit_button_role::primary};
	};

} // namespace hb::client
