#pragma once

#include "dialog.h"
#include "text_box.h"

#include <cstddef>
#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// The modal "how many?" picker: a prompt, a numeric field between -/+ steppers, confirm / Cancel; the amount
	// is clamped to [1, max]. General-purpose: configure() sets the prompt, max and confirm label per use.
	class quantity_dialog : public notification_dialog
	{
	public:
		explicit quantity_dialog(font& field_font);

		// max = the stack size (the range is [1, max]); confirm_label = the OK text. Resets the field to max.
		void configure(std::string prompt, int max, std::string confirm_label);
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
		[[nodiscard]] bool page_is_capturing() const override { return true; } // keep the stream while typing
#ifdef DEF_CLAUDE_TESTING
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;
#endif

	private:
		[[nodiscard]] int current_value() const; // the field parsed + clamped to [1, m_max]
		void set_value(int value);                // clamp to [1, m_max] + write it back into the field
		bool handle_mouse_down(const event& incoming, screen_context& ctx);
		bool handle_key_down(const event& incoming);
		void finish(bool confirmed, int quantity); // deliver the outcome and close

		// panel geometry, shared by on_open (fitting) and layout_page (placing) so the two never drift apart
		static constexpr std::size_t field_max_digits = 6; // field capacity; the VALUE is clamped to [1, max]
		static constexpr int field_w = 60;
		static constexpr int field_h = 20;
		static constexpr int stepper_size = 16; // the -/+ button footprint (drawn from the ui_kit stepper frames)
		static constexpr int stepper_gap = 8;   // gap between a stepper and the field
		static constexpr int btn_w = 74;        // kit_btn_l
		static constexpr int btn_h = 17;
		static constexpr int btn_gap = 12;
		// vertical rhythm - the rows stack top to bottom with these gaps; the sum is the content height
		static constexpr int pad_y = 6;
		static constexpr int gap_prompt_field = 6;
		static constexpr int gap_field_hint = 3;
		static constexpr int gap_hint_buttons = 10;
		static constexpr int prompt_line_gap = 2; // extra px between wrapped prompt lines
		static constexpr int decimal_radix = 10;  // the field is parsed as base-10 digits
		static constexpr int placeholder_width = 210; // the size minted with, before on_open fits it
		static constexpr int placeholder_height = 150;
		static constexpr int placeholder_content_h = 100;

		std::function<void(bool, int)> m_on_result;
		std::string m_prompt;
		std::string m_confirm_label;
		int m_max = 1;
		int m_content_h = placeholder_content_h; // computed in on_open to fit the rows; drives page_content_height + the panel size

		text_box m_field;
		text_box_group m_boxes;

		rect m_field_rect{};
		rect m_minus_rect{};
		rect m_plus_rect{};
		rect m_confirm_rect{};
		rect m_cancel_rect{};
		bool m_confirm_hover = false;
		bool m_cancel_hover = false;
		bool m_minus_hover = false;
		bool m_plus_hover = false;
	};

} // namespace hb::client
