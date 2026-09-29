#pragma once

#include "renderer.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/claude_testing.h"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	// One GPU sheet plus its frame table; draws apply the frame pivot (dest = x + pivot). A default-constructed
	// sprite is EMPTY: every draw is a no-op, and an out-of-range frame reports once, then no-ops.
	class sprite
	{
	public:
		sprite() = default;
		sprite(std::string name, std::unique_ptr<texture> sheet,
		       std::vector<hb::shared::sprite_sheet::sprite_frame> frames);

		void draw(renderer& target, std::size_t frame_index, int x, int y);
		void draw_tinted(renderer& target, std::size_t frame_index, int x, int y, const color& tint);
		// additively blended (glow / motion trail, e.g. the dash afterimage); tint.a scales intensity
		void draw_tinted_additive(renderer& target, std::size_t frame_index, int x, int y, const color& tint);

		// Draws the frame scaled into a destination rectangle. The pivot is ignored.
		void draw_scaled(renderer& target, std::size_t frame_index, const rect& dest);

		// Draws the frame as a full-window "cover" backdrop in output space (cover_fit.h). The pivot is ignored.
		void draw_screen_cover(renderer& target, std::size_t frame_index);

		// Draws the frame tiled at its native scale to fill `dest`, clipping the partial tiles. The pivot is
		// ignored.
		void draw_tiled(renderer& target, std::size_t frame_index, const rect& dest);

		// Draws the frame rotated `angle_degrees` clockwise, centred on (center_x, center_y). The pivot is ignored.
		void draw_rotated(renderer& target, std::size_t frame_index, int center_x, int center_y,
		                  double angle_degrees);

		// Draws the frame scaled into `dest`, modulated by `tint`. The pivot is ignored.
		void draw_tinted_scaled(renderer& target, std::size_t frame_index, const rect& dest, const color& tint);

		// Same as draw_tinted_scaled but ADDITIVELY blended; tint.a scales intensity.
		void draw_tinted_scaled_additive(renderer& target, std::size_t frame_index, const rect& dest,
		                                 const color& tint);

		// Draws only the leftmost clip_width pixels of the frame (the original's PutSpriteFastWidth).
		void draw_partial_width(renderer& target, std::size_t frame_index, int x, int y, int clip_width);

		// Draws a frame-local sub-rectangle onto a quad (TL, TR, BR, BL), tinted. The pivot is ignored.
		void draw_region_quad(renderer& target, std::size_t frame_index, const rect& region,
		                      const quad_corners& corner_xs, const quad_corners& corner_ys, const color& tint);

		// Draws a frame-local sub-rectangle 1:1 at (x, y), tinted and blended as `blend` says. The pivot is
		// ignored.
		void draw_region_tinted(renderer& target, std::size_t frame_index, const rect& region, int x, int y,
		                        const color& tint, tint_blend blend = tint_blend::alpha);

		[[nodiscard]] bool is_empty() const
		{
			return m_sheet == nullptr;
		}

		[[nodiscard]] std::size_t get_frame_count() const
		{
			return m_frames.size();
		}

		// Zero-sized frame when out of range.
		[[nodiscard]] hb::shared::sprite_sheet::sprite_frame get_frame(std::size_t frame_index) const;

#ifdef DEF_CLAUDE_TESTING
		// Live pivot reload (pivot_reload.h): copies only pivot_x / pivot_y from `source` in place. Returns
		// false, changing nothing, when the frame counts differ.
		bool set_pivots(const std::vector<hb::shared::sprite_sheet::sprite_frame>& source);
#endif

	private:
		// nullptr (reported once per index) when the sprite is empty or the index is out of range
		const hb::shared::sprite_sheet::sprite_frame* resolve_frame(std::size_t frame_index);

		static constexpr std::string_view empty_sprite_name = "(empty)";

		std::string m_name{empty_sprite_name};
		std::unique_ptr<texture> m_sheet;
		std::vector<hb::shared::sprite_sheet::sprite_frame> m_frames;
		std::unordered_set<std::size_t> m_reported_frames;
	};

} // namespace hb::client
