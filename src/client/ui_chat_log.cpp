#include "ui_chat_log.h"

#include "font.h"

namespace hb::client
{

	int chat_row_text_offset(const font& body, int pitch)
	{
		return (pitch - body.get_line_height()) / 2;
	}

	void draw_chat_stamp(renderer& target, font& body, int pitch, std::string_view stamp, int x, int row_y,
	                     const color& ink, const color& shade)
	{
		body.draw_text_shadowed(target, stamp, x, row_y + chat_row_text_offset(body, pitch), ink, shade);
	}

	void draw_chat_row(renderer& target, const rich_text::block& laid, std::size_t row, const rich_text::faces& faces,
	                   const font& body, int pitch, float x, int row_y, const color& ink, const color& shade,
	                   double alpha)
	{
		rich_text::draw_row(target, laid, row, faces, x, static_cast<float>(row_y + chat_row_text_offset(body, pitch)),
		                    ink, shade, alpha);
	}

} // namespace hb::client
