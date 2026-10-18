#pragma once

#include "content_box.h" // kit_border_px
#include "events.h"
#include "renderer.h"
#include "rich_text.h"
#include "ui_press_state.h"
#include "ui_colors.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// The UI kit's return pill (HB-0561): the small floating button a scrolling log shows once the reader has left the
// newest line - an optional leading icon, then a label: one lang template through rich_text, so a count is coloured by
// the template's own markup ("[gold]{}[/] new messages"), never by splitting the string. The chat overlay's
// "N new messages" pill and the chat dialog's "Recent Conversations" button are this one widget; a style picks the
// quiet overlay look or the prominent dialog one.
namespace hb::client
{

	class font;


	struct return_pill_style
	{
		color fill;
		color fill_hover;
		color fill_pressed;
		color border;
		color border_hover;
		color border_pressed;
		color ink;
		color ink_hover;
		int height;
		int pad_x;
		int icon_gap;           // between the icon and the label
		int border_px;          // the border's thickness in whole output px (at most kit_max_border_px)
	};

	// the overlay's look: a translucent plate that sits quietly on its scrim
	inline constexpr return_pill_style subtle_return_pill{
		.fill = ui_colors::chat_pill_fill,
		.fill_hover = ui_colors::chat_pill_fill_hover,
		.fill_pressed = ui_colors::chat_pill_fill_pressed,
		.border = ui_colors::chat_pill_border,
		.border_hover = ui_colors::chat_pill_border_hover,
		.border_pressed = ui_colors::chat_pill_border_pressed,
		.ink = ui_colors::chat_pill_text,
		.ink_hover = ui_colors::chat_pill_text_hover,
		.height = 14,
		.pad_x = 6,
		.icon_gap = 3,
		.border_px = kit_border_px};

	// the dialog's look: fairly opaque with a 2 px gold border and bright ink, so it stands clear of the log behind it
	inline constexpr return_pill_style prominent_return_pill{
		.fill = ui_colors::return_pill_fill,
		.fill_hover = ui_colors::return_pill_fill_hover,
		.fill_pressed = ui_colors::return_pill_fill_pressed,
		.border = ui_colors::return_pill_border,
		.border_hover = ui_colors::return_pill_border_hover,
		.border_pressed = ui_colors::return_pill_border_pressed,
		.ink = ui_colors::return_pill_ink,
		.ink_hover = ui_colors::return_pill_ink_hover,
		.height = 22,
		.pad_x = 10,
		.icon_gap = 5,
		.border_px = kit_max_border_px};

	class return_pill
	{
	public:
		// lets go of an armed press without firing (a modal took the pointer)
		void cancel_press() { m_pointer.disarm(); }
		void set_style(const return_pill_style& style) { m_style = &style; }
		// The label: a lang template and its arguments (data, never parsed), parsed once here and laid out by measure.
		// Runs the template does not colour take the style's ink.
		void set_text(std::string_view lang_template, std::span<const std::string> arguments = {});
		// a Material Icons codepoint drawn before the label; 0 = none
		void set_icon(int codepoint) { m_icon = codepoint; }
		// Measures the pill against its faces; call after the text, the style or the faces change. `icon_face` is
		// needed only when an icon is set.
		void measure(font& face, font* icon_face);
		// Seats the measured pill with its top-left at (x, y).
		void set_origin(int x, int y)
		{
			m_box.x = x;
			m_box.y = y;
		}
		[[nodiscard]] const rect& bounds() const { return m_box; }
		// measured and not hidden: only a shown pill draws or takes the pointer
		[[nodiscard]] bool shown() const { return m_box.width > 0; }
		// hides the pill and drops its hover and press
		void hide();

		// `alpha` (0..1) multiplies every colour it draws: the overlay fades the pill with the rest of the block
		void render(renderer& target, font& face, font* icon_face, double alpha = 1.0) const;

		// From the pointer in the pill's own space: tracks the hover and drops a press when the pill has gone. The
		// overlay calls it every frame (a pill appearing under a still pointer is hovered too); a dialog calls it on
		// the frame the pill appears and relies on move events after.
		void update_hover(int pointer_x, int pointer_y);
		// ARMED on a press inside, ACTIVATED on the release inside; a press dragged off cancels. Both return consumed.
		bool press(int pointer_x, int pointer_y);
		bool release(int pointer_x, int pointer_y, bool& activated);
		[[nodiscard]] bool armed() const { return m_pointer.armed(); }
		// drops the hover and the press without hiding (the window was covered, or the pointer left it)
		void clear_pointer() { m_pointer.clear(); }
		// the same for a dialog that routes events: a left press / release, a move tracks the hover
		bool handle_event(const event& incoming, bool& activated);

	private:
		const return_pill_style* m_style = &subtle_return_pill;
		std::vector<rich_text::span> m_spans; // the parsed label
		rich_text::block m_label;             // laid out once, in measure
		int m_icon = 0;
		rect m_box{};
		press_state m_pointer;
	};

} // namespace hb::client
