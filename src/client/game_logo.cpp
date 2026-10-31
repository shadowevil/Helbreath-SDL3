#include "game_logo.h"

#include "screen.h" // screen_context
#include "ui_slots.h"

#include "shared/game/sprite_sheet.h"

namespace hb::client
{

	rect game_logo_rect(const renderer& target, screen_context& ctx)
	{
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		const float scale = static_cast<float>(out_h) / static_cast<float>(native_height); // the UI's vertical scale

		const hb::shared::sprite_sheet::sprite_frame frame =
			ctx.ui_widgets[ui_widgets::logo].get_frame(ui_widgets::logo_frame);
		const int width = static_cast<int>(static_cast<float>(frame.logical_width()) * scale + game_logo_round_to_nearest);
		const int height = static_cast<int>(static_cast<float>(frame.logical_height()) * scale + game_logo_round_to_nearest);
		const int top = static_cast<int>(static_cast<float>(game_logo_top_margin) * scale + game_logo_round_to_nearest);
		return rect{(out_w - width) / 2, top, width, height};
	}

	void draw_game_logo(renderer& target, screen_context& ctx)
	{
		const rect place = game_logo_rect(target, ctx);
		target.begin_overlay();
		ctx.ui_widgets[ui_widgets::logo].draw_scaled(target, ui_widgets::logo_frame, place);
		target.end_overlay();
	}

} // namespace hb::client
