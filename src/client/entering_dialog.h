#pragma once

#include "dialog.h"

#include <string>

namespace hb::client
{

	struct screen_context;

	// The "entering the world" popup, switched to an error notice on a refused entry or a dropped link.
	// NORMAL-tier (not modal) so Escape still reaches the connecting/failed screen to bail to character select.
	// It carries no controls - the screen owns its lifetime.
	class entering_dialog : public dialog
	{
	public:
		entering_dialog();

		void set_message(std::string message) { m_message = std::move(message); } // swap the body (e.g. to the failure notice)

		[[nodiscard]] bool dismissable() const override { return false; } // Escape leaves the world, never closes this

		void on_open(screen_context& ctx) override; // centre in the live UI width before the first render (no flash)

	protected:
		[[nodiscard]] bool can_close() const override { return false; }            // no working close button; screen-owned
		[[nodiscard]] int page_content_height(int /*page*/) const override;
		void layout_page(int /*page*/, const rect& /*area*/, int /*top_y*/, screen_context& /*ctx*/) override {}
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& /*incoming*/, int /*page*/, screen_context& /*ctx*/) override { return false; }

	private:
		static constexpr int connecting_view_height = 480; // the UI view is 480 tall; the popup centres in it
		static constexpr int popup_width = 380;            // wide enough for the failure notice to wrap to a few lines
		static constexpr int popup_height = 128;
		// the body region the message centres within - kept below the chrome-inset viewport so it never scrolls
		static constexpr int content_region_height = 72;
		static constexpr int line_gap = 2; // extra px between wrapped message lines

		std::string m_message;
	};

} // namespace hb::client
