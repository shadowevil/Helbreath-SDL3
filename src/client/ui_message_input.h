#pragma once

#include "events.h"
#include "renderer.h"
#include "text_box.h"
#include "ui_icon_button.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>

// The UI kit's message input (HB-0560): the kit text_box with a placeholder shown while it is empty and an icon
// send button seated at its right end. Enter or a click on the button submits. One owner per input: the dialog
// places it, renders it and routes events, and reads the text back with take_value().
namespace hb::client
{

	class font;

	class message_input
	{
	public:
		message_input(font& field_font, std::size_t max_length);

		// the greyed text the empty field shows; the dialog supplies it (lang.json), never the kit
		void set_placeholder(std::string text) { m_placeholder = std::move(text); }
		// HB-0612: the owner may hide the placeholder while the empty field means something else (a command line)
		void set_placeholder_visible(bool visible) { m_placeholder_visible = visible; }
		// the button's glyph (ui_icons.h); send by default, an add glyph where the field adds a name (HB-0563)
		void set_send_icon(int codepoint) { m_send.set_icon(codepoint); }
		// Seats the whole input; the send button takes a square the height of the box at the right end, a gap off
		// the field.
		void set_bounds(const rect& whole);
		[[nodiscard]] const rect& bounds() const { return m_bounds; }
		[[nodiscard]] const rect& field_bounds() const { return m_field.bounds(); }
		[[nodiscard]] const rect& send_bounds() const { return m_send.bounds(); }

		// the underlying field, for a dialog that needs the caret or the emoji / syntax options
		[[nodiscard]] text_box& field() { return m_field; }
		[[nodiscard]] const text_box& field() const { return m_field; }
		void set_font(font& field_font) { m_field.set_font(field_font); }
		void set_active(bool active) { m_field.set_active(active); }
		[[nodiscard]] bool is_active() const { return m_field.is_active(); }
		[[nodiscard]] bool empty() const { return m_field.get_value().empty(); }

		// The typed text, leaving the field empty - what a submit reads.
		[[nodiscard]] std::string take_value();

		void update(double step_seconds); // the caret's blink
		// `placeholder_face` is the field's own face; `icon_face` is icon_button_font() at the density this draws at.
		void render(renderer& target, font& placeholder_face, font& icon_face);
		// Routes a pointer or key event. A press on the field focuses it and one elsewhere unfocuses it (not
		// consumed); `submitted` is set by Enter on a non-empty field or a release on the send button. Returns consumed.
		bool handle_event(const event& incoming, sound_manager& audio, bool& submitted);
		// lets go of the send button's armed press (a modal took the pointer)
		void cancel_press()
		{
			m_send.cancel_press();
			m_field.cancel_press();
		}

	private:
		static constexpr int send_gap = 4; // between the field and its send button

		std::string m_placeholder;
		bool m_placeholder_visible = true;
		rect m_bounds{};
		text_box m_field;
		icon_button m_send;
	};

	// HB-0618: a pane's input band - a message_input seated at the foot of a pane's footer, with the shared focus
	// rules: a focused input takes every key (so world hotkeys never fire mid-word), Enter focuses it when the band is
	// live, a press elsewhere blurs it, and a hidden pane lets go of it. Enter or the button calls the owner's submit.
	class pane_input
	{
	public:
		static constexpr int field_height = 20; // the field and its button
		static constexpr int band_pad = 3;      // the band's air above and below the field
		static constexpr int band_height = field_height + 2 * band_pad;

		// the field needs a face, so the input is made when the owning dialog opens
		void open(font& field_font, std::size_t max_length, std::function<void()> on_submit);
		// nullptr until open
		[[nodiscard]] message_input* input() { return m_input.get(); }
		[[nodiscard]] const message_input* input() const { return m_input.get(); }

		// the field at the foot of `footer`, inset by the band's pad, so a clamped band cuts what is above it first
		void place(const rect& footer);
		[[nodiscard]] bool active() const { return m_input && m_input->is_active(); }
		void focus();
		void blur();
		// a press at (x, y) off the input lets go of the keyboard
		void blur_unless_on(int x, int y);
		// Keys while focused (always consumed), Enter to focus when `live`, and pointer events when `live`. true =
		// consumed; a submit has already been called.
		bool handle_event(const event& incoming, bool live, sound_manager& audio);
		void cancel_press()
		{
			if (m_input)
			{
				m_input->cancel_press();
			}
		}
		// the caret's blink; a hidden pane (`shown` false) lets go of the keyboard
		void update(double step_seconds, bool shown);

	private:
		std::unique_ptr<message_input> m_input;
		std::function<void()> m_on_submit;
	};

} // namespace hb::client
