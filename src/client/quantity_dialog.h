#pragma once

#include "dialog.h"
#include "text_box.h"

#include <functional>
#include <string>

namespace hb::client
{

	struct screen_context;

	// A modal "how many?" amount picker: a prompt line, a numeric field (type a value) flanked by -/+ stepper
	// buttons, and confirm / Cancel buttons. The amount is clamped to [1, max]. General-purpose - a stack DROP
	// today (inventory -> world), a panel-to-panel transfer later - so configure() sets the prompt, the max, and
	// the confirm-button label per use, and the outcome (confirmed + the chosen amount) is delivered through the
	// callback wired at registration. A notification_dialog, so it is modal (dims + blocks) with no X button.
	class quantity_dialog : public notification_dialog
	{
	public:
		explicit quantity_dialog(font& field_font);

		// prompt = the message line; max = the stack size (the picker's range is [1, max]); confirm_label = the OK
		// button text (e.g. "Drop"). Resets the field to `max` (the whole stack).
		void configure(std::string prompt, int max, std::string confirm_label);
		// The completion callback, set per-open by the owner so ONE instance serves drop / sell / future transfers.
		// Invoked (confirmed, amount) on OK/Enter and (false, 0) on Cancel.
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

		std::function<void(bool, int)> m_on_result;
		std::string m_prompt;
		std::string m_confirm_label;
		int m_max = 1;
		int m_content_h = 100; // computed in on_open to fit the rows; drives page_content_height + the panel size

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
