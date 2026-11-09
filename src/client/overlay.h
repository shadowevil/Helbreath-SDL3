#pragma once

#include "content_box.h" // kit_button
#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_colors.h"

#include "shared/util/claude_testing.h"

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	struct screen_context;

	// Modal activity/response overlay: a dimmed screen and a content-box panel showing either ongoing activity
	// (animated dots; a Cancel appears after the shared waiting delay) or a response message with a bold OK button
	// (a click anywhere, Enter or Escape also dismiss it). Consumes all input while up.
	class overlay
	{
	public:
		explicit overlay(screen_context& context);

		// `on_cancel` runs when the player gives up the wait (the Cancel shown after the shared delay, or Escape once
		// it shows); the overlay is already hidden then. Empty = the wait offers no Cancel.
		void show_busy(std::string_view title, std::string_view text, std::function<void()> on_cancel);
		void show_message(std::string_view title, std::string_view text,
		                  std::function<void()> on_dismiss = {});
		// A question with two answers (HB-0900): `text` is a lang.json template taking `arguments` (data, never
		// parsed). The primary (bold) button runs `on_primary`, the secondary one (and Escape) `on_secondary`; the
		// overlay is hidden first. Enter and a click elsewhere do nothing: only a button answers.
		void show_choice(std::string_view title, std::string_view text, std::span<const std::string> arguments,
		                 std::string_view primary_label, std::string_view secondary_label,
		                 std::function<void()> on_primary, std::function<void()> on_secondary);
		void hide();

		// Whether the overlay is up and swallowing every event; the agent bridge's widget report marks a
		// screen's widgets disabled while it is.
		[[nodiscard]] bool is_active() const { return m_state != state::hidden; }

		// returns true when the overlay consumed the event (always, while active)
		bool handle_event(const event& incoming);
		void update(double step_seconds);
		void render(renderer& target);

#ifdef DEF_CLAUDE_TESTING
		// the overlay's live button (overlay.ok / overlay.cancel), put at the FRONT of the screen's widget report
		void agent_widgets(std::vector<agent_widget>& out) const;
#endif

	private:
		enum class state : std::uint8_t
		{
			hidden,
			busy,
			message,
			choice,
		};

		// The content-box panel: fixed and centred (content_box derives its slice geometry from the area).
		static constexpr int panel_width = 320;
		static constexpr int panel_height = 160;
		static constexpr int text_side_margin = 28;   // body wrap inset from the panel sides
		static constexpr int body_top_offset = 28;    // body starts below the top border / header label
		static constexpr int content_gap = 5;         // air between the frame's border slice and the button
		static constexpr int button_body_gap = 4;     // air between the body block and the button row
		static constexpr int line_gap = 3;
		[[nodiscard]] rich_text::faces body_faces() const;
		static constexpr int label_header_style = 2;  // content_box header 2: the label plate carrying the title

		// The busy state's animated dots.
		static constexpr double dot_interval_seconds = 0.35;
		static constexpr int dot_count = 3;
		static constexpr char busy_dot = '.';

		void show(state new_state, std::string_view title, std::string_view text, std::function<void()> action,
		          std::span<const std::string> arguments = {});
		// the choice's answer: hides first, then runs the primary or the secondary action
		void answer(bool primary);
		// seats the choice's pair on the button row
		void place_choice_pair();
		// the button's action: dismiss a message, or give up a wait; hides before the callback runs
		void activate();
		// a message always shows OK; a wait shows Cancel once the shared delay has passed and a Cancel exists
		[[nodiscard]] bool button_visible() const;
		// the panel, placed so the whole drawn box (the header's art above it included) is centred on the window
		[[nodiscard]] rect panel_area() const;
		// the button: the kit frame's own size, bottom-centred in the panel
		[[nodiscard]] rect button_rect() const;
		// seats the button where button_rect() says, or takes it away while it is not shown
		void place_button();

		screen_context& m_context;
		kit_button m_button{ui_widgets::button_width::l}; // a message's bold OK, or a wait's regular Cancel
		int m_button_width = 0;  // the kit frame's own size, measured once
		int m_button_height = 0;
		int m_border_height = 0; // the panel's bottom border slice, which the button clears
		int m_header_rise = 0;   // how far the header's art reaches above the panel, measured once
		state m_state = state::hidden;
		std::string m_title;
		rich_text::block m_body; // the body as rich text (a lang.json template), laid out once when shown
		std::function<void()> m_action;   // the message's dismiss, or the wait's cancel
		// the choice's two answers: bold primary then regular secondary (xl frames hold a longer label)
		kit_button m_choice_primary{ui_widgets::button_width::xl, kit_button_role::primary};
		kit_button m_choice_secondary{ui_widgets::button_width::xl};
		std::string m_primary_label;
		std::string m_secondary_label;
		std::function<void()> m_secondary_action; // the choice's Cancel (m_action is its primary)
		double m_elapsed = 0.0;
	};

} // namespace hb::client
