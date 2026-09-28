#pragma once

#include "dialog.h"

#include <functional>

namespace hb::client
{

	struct screen_context;

	// The "You have died" window, shown the moment the local player is killed. NORMAL-tier (not modal) so
	// Settings stays reachable while dead; movable but has no close button and ignores Escape / right-click, so
	// only the Revive button or leaving the world clears it.
	class revive_dialog : public dialog
	{
	public:
		explicit revive_dialog(std::function<void()> on_revive);

		void on_open(screen_context& ctx) override; // centre in the live UI width before the first render (no flash)

		[[nodiscard]] bool dismissable() const override { return false; } // Escape leaves the world, never closes this

	protected:
		[[nodiscard]] bool can_close() const override { return false; }        // cannot be closed - revive (or leave)
		[[nodiscard]] bool shows_close_button() const override { return false; } // ...and no dead X socket in the header
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		static constexpr int view_height = 480; // the UI view is 480 tall; the window centres vertically in it
		static constexpr int panel_width = 240;
		static constexpr int panel_height = 120;
		// the scroll content height: kept comfortably UNDER the panel's interior viewport so the scroll_view
		// never reports overflow (no scrollbar). content_rect is always the viewport, so the button bottom-anchors.
		static constexpr int content_region_height = panel_height - 44;
		static constexpr int line_gap = 2;       // extra px between wrapped message lines
		static constexpr int message_top_pad = 8;
		static constexpr int revive_btn_w = 74;  // kit_btn_l
		static constexpr int revive_btn_h = 17;
		static constexpr int btn_bottom_pad = 8;

		std::function<void()> m_on_revive;
		rect m_revive_rect{};
		bool m_revive_hover = false;
	};

} // namespace hb::client
