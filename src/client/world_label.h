#pragma once

#include "renderer.h" // renderer, color, rect

#include <string_view>

namespace hb::client
{
	class font;

	// A world label (HB-0497 ground-item names, HB-0715 the bobber's hint): one plain run of text on a tight rounded
	// plate, anchored in the world and drawn in overlay pixels at the world text scale. Lifted from the ground-item
	// labels so every world-anchored label shares the plate, the padding and the inks.
	struct world_label_style
	{
		float pad_x = 0.0f; // plate past the text, each side (already world-scaled)
		float pad_y = 0.0f;
		float scale = 1.0f; // the world text scale the face is baked at
		color plate{};
		color ink{};
	};

	// The plate a label takes: `text_width` and `text_height` are already scaled; centred on centre_x, its top at top.
	struct world_label_box
	{
		float left = 0.0f;
		float top = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
	};
	[[nodiscard]] world_label_box world_label_box_at(float centre_x, float top, float text_width, float text_height,
	                                                 const world_label_style& style);

	// Draws the plate and the text inside its padding.
	void draw_world_label(renderer& target, font& face, std::string_view text, const world_label_box& box,
	                      const world_label_style& style);

} // namespace hb::client
