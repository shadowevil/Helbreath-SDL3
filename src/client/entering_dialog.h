#pragma once

#include "dialog.h"

#include <string>

namespace hb::client
{

	struct screen_context;

	// The "entering the world" popup shown while the client waits for the world server's spawn response, and
	// switched to an error notice if entry is refused or the link drops. It is a NORMAL-tier (not modal) dialog
	// on purpose: a modal would swallow Escape, and the connecting / failed screen relies on Escape to bail back
	// to character selection (a modal-blocked Escape would strand the player on a dead screen). It carries no
	// controls - the screen owns its lifetime (open on connect, close on entered, set the failure text on fail).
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
		std::string m_message;
	};

} // namespace hb::client
