#include "entering_dialog.h"

#include "lang.h"
#include "screen.h"
#include "ui_colors.h"

#include <string>
#include <vector>

namespace hb::client
{

	entering_dialog::entering_dialog()
		: dialog(dialog_id::entering, std::string(lang::get("world.title")), dialog_tier::normal),
		  m_message(lang::get("world.entering"))
	{
		set_size(popup_width, popup_height);
	}

	void entering_dialog::on_open(screen_context& ctx)
	{
		// centre in the live window width BEFORE the first render (no flash). The connecting screen fills the
		// window, so centre against ui_width rather than a fixed 640 (which would sit left of centre when wide).
		center_in(ctx.target.ui_width(), connecting_view_height);
	}

	int entering_dialog::page_content_height(int /*page*/) const
	{
		return content_region_height; // the message centres within the body; the popup never scrolls
	}

	void entering_dialog::render_contents(renderer& target, int /*page*/, const rect& area, screen_context& ctx)
	{
		font& body = ctx.dialog_font_regular;
		const std::vector<std::string> lines = body.wrap_text(m_message, area.width);
		const int line_step = body.get_line_height() + line_gap;
		const int block_height = lines.empty() ? 0 : static_cast<int>(lines.size()) * line_step - line_gap;
		int y = area.y + (area.height - block_height) / 2; // vertically centred in the body
		for (const std::string& line : lines)
		{
			body.draw_text_centered(target, line, area.x, area.width, y, ui_colors::panel_body);
			y += line_step;
		}
	}

} // namespace hb::client
