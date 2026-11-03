#pragma once

#include "content_box.h" // kit_button
#include "dialog.h"
#include "ui_count_stepper.h"
#include "ui_text_memo.h" // face_stamp

#include <cstddef>
#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// The modal "how many?" picker, a numeric field in [1, max] between -/+ steppers; configure() sets it up
	// per use (see .claude/design/decisions/dialog-base-and-routing.md)
	class quantity_dialog : public notification_dialog
	{
	public:
		explicit quantity_dialog(font& field_font);

		// max = the stack size (the range is [1, max]); confirm_label = the OK text. Resets the field to `start`
		// (clamped to max), or to max when `start` is 0.
		void configure(std::string prompt, int max, std::string confirm_label, int start = 0);
		// set per open, so one instance serves every use: (true, amount) on OK / Enter, (false, 0) on Cancel
		void set_on_result(std::function<void(bool confirmed, int quantity)> on_result);

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		// no close (X) button - the confirm / Cancel buttons are the only way out
		[[nodiscard]] bool shows_close_button() const override { return false; }

	protected:
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		[[nodiscard]] bool page_is_capturing() const override { return true; } // keep the stream while typing
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		bool handle_key_down(const event& incoming);
		void finish(bool confirmed, int quantity); // deliver the outcome and close

		// panel geometry, shared by on_open (fitting) and layout_page (placing) so the two never drift apart
		static constexpr int field_w = 60;
		// vertical rhythm - the rows stack top to bottom with these gaps; the sum is the content height
		static constexpr int pad_y = 6;
		static constexpr int gap_prompt_field = 6;
		static constexpr int gap_field_hint = 3;
		static constexpr int gap_hint_buttons = 10;
		static constexpr int prompt_line_gap = 2; // extra px between wrapped prompt lines
		static constexpr int placeholder_width = 210; // the size minted with, before on_open fits it
		static constexpr int placeholder_height = 150;
		static constexpr int placeholder_content_h = 100;

		std::function<void(bool, int)> m_on_result;
		std::string m_prompt;
		rich_text::paragraph m_body;
		std::string m_confirm_label;
		int m_max = 1;
		std::string m_range_text; // "1 - <max>", built in configure
		int m_range_width = 0;
		face_stamp m_range_stamp; // the width was measured in this face bake
		int m_content_h = placeholder_content_h; // computed in on_open to fit the rows; drives page_content_height + the panel size

		count_stepper m_count; // the numeric field between its -/+ studs
		kit_button m_confirm{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_cancel{ui_widgets::button_width::l};
	};

} // namespace hb::client
