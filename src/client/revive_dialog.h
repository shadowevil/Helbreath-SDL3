#pragma once

#include "dialog.h"

#include <functional>

namespace hb::client
{

	struct screen_context;

	// The "You have died" window, shown the moment the local player is killed. It is a NORMAL-tier (not modal)
	// window on purpose: the player can still open Settings to switch character / log out while dead, so this must
	// not swallow the rest of the UI. It is movable (the base handles dragging) but has NO close button and ignores
	// Escape / right-click, so the only ways to clear it are the Revive button or leaving the world (which
	// auto-revives at the next login). The Revive action is a caller-supplied callback - the in-game screen sends
	// the revive request; the server's warp home closes this window.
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
		std::function<void()> m_on_revive;
		rect m_revive_rect{};
		bool m_revive_hover = false;
	};

} // namespace hb::client
