#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// The "entering the world" popup, and its failure notice; NORMAL-tier and screen-owned (see
	// .claude/design/decisions/dialog-base-and-routing.md). A waiting popup (ui-kit.md sect. 14): no button at first,
	// a Cancel once the shared waiting delay has passed; once entry fails, a bold Character Select at once. Both run
	// `on_leave` (back to character select); the screen routes Escape to the same place while the button shows.
	class entering_dialog : public dialog
	{
	public:
		explicit entering_dialog(std::function<void()> on_leave);

		// entry failed: the body becomes `message` and the button the bold way back, shown at once
		void show_failure(std::string message);
		// whether the button shows now, so Escape may do what it does
		[[nodiscard]] bool offers_leave() const;

		[[nodiscard]] bool dismissable() const override { return false; } // its button leaves; never closes alone
		[[nodiscard]] bool is_popup() const override { return true; } // a normal-tier alert the manager keeps centred

		void on_open(screen_context& ctx) override; // fits the panel to its content, once
		void update(double step_seconds) override;

	protected:
		[[nodiscard]] bool can_close() const override { return false; }            // no working close button; screen-owned
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		// the size before on_open fits the panel to its content (the popup's former fixed size)
		static constexpr int placeholder_width = 380;
		static constexpr int placeholder_height = 128;
		static constexpr int content_width = 340; // wide enough for a failure reason to wrap to two or three lines
		static constexpr int message_band_height = 48; // the message centres within this band above the button row
		static constexpr int button_gap = 6;  // between the message band and the button row
		static constexpr int bottom_gap = 4;  // under the button to the panel's inner edge
		static constexpr int line_gap = 2;    // extra px between wrapped message lines

		// the button's label for the current phase (Cancel while waiting, the way back once failed)
		[[nodiscard]] std::string_view button_label() const;
		void leave();

		std::function<void()> m_on_leave;
		std::string m_message;
		rich_text::paragraph m_body; // m_message laid out; again only when the message changes
		bool m_failed = false;
		bool m_left = false;      // one way back only: the screen is already on its way out
		double m_elapsed = 0.0;   // since the popup opened, against the shared waiting delay
		// the one button: a wait's Cancel (button_width::l, regular), then a failure's longer way back (button_width::xl, bold)
		static constexpr ui_widgets::button_width cancel_width = ui_widgets::button_width::l;
		static constexpr ui_widgets::button_width back_width = ui_widgets::button_width::xl;
		kit_button m_button{cancel_width};
		int m_row_h = 0; // the taller of the two frames, measured once in on_open, so the panel never resizes
	};

} // namespace hb::client
