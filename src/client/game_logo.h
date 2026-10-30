#pragma once

#include "renderer.h"

namespace hb::client
{

	struct screen_context;

	// The game logo (HB-0797): the ONE placement shared by every front-end screen that shows it (main menu, loading
	// screen), so the logo sits at the same window position on both. Horizontally centred on the window, a fixed margin
	// below the top edge, at the frame's logical size scaled by the window height (the art is baked denser and drawn
	// pre-resampled to those exact pixels). It is placed in OUTPUT pixels: the menu (4:3 view) and the loading screen
	// (window-filling view) round their logical widths differently, so a logical placement would drift by a pixel or two.
	inline constexpr int game_logo_top_margin = 28; // logical px (at the window height / native_height scale) between the window top and the logo (keeps the sky clear)

	inline constexpr float game_logo_round_to_nearest = 0.5f; // pixel sizes round, never truncate

	// The logo's rect in OUTPUT pixels for the current window.
	[[nodiscard]] rect game_logo_rect(const renderer& target, screen_context& ctx);

	// Draws the logo at game_logo_rect.
	void draw_game_logo(renderer& target, screen_context& ctx);

} // namespace hb::client
