#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstdint>
#include <memory>
#include <string_view>

namespace hb::client
{
	class asset_archives;
	class sharp_resampler;

	// HB-0479: the gm_tag art, loaded once and sharp-enabled (Lanczos reductions, never linear). The world overlay
	// draws it additive, centred on a GM-mode character's body; the chat log draws it before a GM-mode speaker's name.
	class gm_tag_art
	{
	public:
		// The sheet this instance serves: gm_tag_path or bot_tag_path (HB-0723: one class, two instances).
		explicit gm_tag_art(std::string_view path) : m_path(path) {}

		// One attempt: a missing sheet logs once, then every draw is a no-op.
		void load(renderer& target, const asset_archives& archives, sharp_resampler& resampler);

		// Additive, centred on (center_x, center_y) in world pixels, at the world size measured at load.
		void draw_world(renderer& target, int center_x, int center_y, std::uint8_t alpha);

		// Normal alpha, its top-left at (x, y), `height` tall at the art's own proportions.
		void draw_chat(renderer& target, int x, int y, int height, std::uint8_t alpha);

		// The width the art takes at `height` (0 when the sheet is missing).
		[[nodiscard]] int width_at(int height) const;

		[[nodiscard]] bool loaded() const
		{
			return m_sprite != nullptr;
		}

		static constexpr std::string_view gm_tag_path = "sprites/effects/gm_tag";
		static constexpr std::string_view bot_tag_path = "sprites/effects/bot_tag";
		// User, 2026-10-12: at most 15% of the character's height, measured against the nominal body height.
		static constexpr double max_height_fraction = 0.15;
		static constexpr int nominal_body_height = 80; // in_game_screen::caster_body_height

	private:
		std::string_view m_path;
		std::unique_ptr<sprite> m_sprite;
		bool m_tried = false;
		int m_frame_width = 0;
		int m_frame_height = 0;
		int m_world_width = 0;  // measured once at load
		int m_world_height = 0;
	};
} // namespace hb::client
