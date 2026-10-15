#pragma once

#include "chat_message_face.h"
#include "renderer.h"
#include "rich_text.h"

#include <cstddef>
#include <string_view>

// The kit's chat-log row (HB-0561): how ONE row of chat text sits in its chat_line_height_for pitch, shared by the
// overlay log and the chat dialog so the two can never drift apart.
namespace hb::client
{

	class font;

	// The glyph box is centred in a `pitch`-tall row (chat_line_height_for in the overlay,
	// chat_line_height_in_dialog_for in a dialog); a taller face gives a negative offset (it bleeds).
	[[nodiscard]] int chat_row_text_offset(const font& body, int pitch);

	// the HH:MM that leads a message's first row; `row_y` is the row's top
	void draw_chat_stamp(renderer& target, font& body, int pitch, std::string_view stamp, int x, int row_y,
	                     const color& ink, const color& shade);

	// one row of a laid-out message with its pitch top at `row_y`
	void draw_chat_row(renderer& target, const rich_text::block& laid, std::size_t row, const rich_text::faces& faces,
	                   const font& body, int pitch, float x, int row_y, const color& ink, const color& shade,
	                   double alpha);

} // namespace hb::client
