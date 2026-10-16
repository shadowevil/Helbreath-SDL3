#pragma once

#include "events.h"
#include "renderer.h"
#include "text_box.h"
#include "ui_icon_button.h"

#include <cstddef>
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
		bool handle_event(const event& incoming, bool& submitted);

	private:
		static constexpr int send_gap = 4; // between the field and its send button

		std::string m_placeholder;
		bool m_placeholder_visible = true;
		rect m_bounds{};
		text_box m_field;
		icon_button m_send;
	};

} // namespace hb::client
