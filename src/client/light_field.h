#pragma once

#include "renderer.h"   // color
#include "ui_effects.h" // glow_falloff - the SAME curve the drawn glow textures bake

#include "shared/game/tile_registry.h" // tile_pixels

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace hb::client
{

	// THE LIGHT FIELD: how much light of what colour reaches a given point of the world, sampled on a coarse
	// world-anchored grid.
	//
	// It exists because the light LAYER cannot answer that question. The layer is a texture composited over
	// the finished world, so by the time it applies, every sprite has already been drawn and the layer can
	// only scale whole pixels of a finished image - it has no idea what stands where. That is why a lamp
	// behind a wall lights the wall's face exactly as much as one in front of it. To deliver light PER SPRITE,
	// at that sprite's own depth, something has to be able to answer "how lit is this spot" BEFORE the world
	// draws. This is that something.
	//
	// IT IS A SAMPLING, NOT A SECOND SOURCE OF TRUTH. The field and the light layer are fed from the SAME
	// emitters in the same frame, so they cannot disagree about who is emitting - only about resolution, which
	// is inherent and intended. The layer keeps doing the GROUND at full pixel resolution, where a mask's
	// irregular shape and a pool's crisp falloff matter; the field answers for SPRITES, which need one value
	// each. Anything that lights the layer must light the field, or a sprite will stand unlit in a bright
	// patch of its own ground.
	//
	// RESOLUTION: half a tile. Tile-ALIGNED is the requirement rather than the size - ground tiles and the
	// objects standing on them have to sample the same field or they disagree about how lit they are, which
	// is the seam that shows up wherever a building is part baked tile and part object. Half a tile is two
	// cells per tile, so alignment holds while a wall no longer takes one flat value across its whole width.
	inline constexpr int light_field_cell_pixels = hb::shared::game::tile_pixels / 2;

	// A margin of cells beyond the view, so a sprite whose anchor sits just off-screen (it is tall, or it is
	// mid-step) still samples a real cell rather than the clamped edge.
	inline constexpr int light_field_margin_cells = 2;

	class light_field
	{
	public:
		// Starts a frame. The grid is anchored to WORLD space and snapped DOWN to a cell boundary, so a cell
		// covers the same patch of ground from frame to frame however the camera moves - without that, every
		// sprite's light would shimmer as the view scrolled it across a moving grid.
		void begin(double view_world_x, double view_world_y, int view_width, int view_height)
		{
			const double snapped_x = std::floor(view_world_x / light_field_cell_pixels) * light_field_cell_pixels;
			const double snapped_y = std::floor(view_world_y / light_field_cell_pixels) * light_field_cell_pixels;
			m_origin_x = snapped_x - light_field_margin_cells * light_field_cell_pixels;
			m_origin_y = snapped_y - light_field_margin_cells * light_field_cell_pixels;
			m_width = view_width / light_field_cell_pixels + 1 + light_field_margin_cells * 2;
			m_height = view_height / light_field_cell_pixels + 1 + light_field_margin_cells * 2;
			m_cells.assign(static_cast<std::size_t>(m_width) * static_cast<std::size_t>(m_height), cell{});
		}

		// A full-view contribution, ADDED. The sun and the moon are the only two, and they add rather than
		// screen because they are one light HANDING OVER to another rather than two lights both shining: their
		// weights are complements, so the sum is a convex combination that provably cannot clip, and screening
		// a handover subtracts a cross term that runs dawn and dusk dark and warm. Same rule the light layer
		// follows - see .claude/design/plans/partial/lighting-rework.md section 2a.
		void add_fill(const color& fill)
		{
			const float r = fill.r / channel_max;
			const float g = fill.g / channel_max;
			const float b = fill.b / channel_max;
			for (cell& c : m_cells)
			{
				c.r += r;
				c.g += g;
				c.b += b;
			}
		}

		// A local emitter with a radial falloff, SCREENED in. Screen because separate emitters are genuinely
		// independent sources that happen to overlap: it is bounded, it is commutative and associative so the
		// order emitters arrive in cannot matter, and two equal sources read about 1.5x rather than 2x.
		//
		// `plateau` and `falloff_power` MUST be the shape of the glow texture the light layer draws this same
		// contribution with, which is why they are parameters rather than constants in here: a lamp lays down
		// TWO of these (a sharp inner beam and a soft outer field) and the beam's shape is derived from how
		// hard it is burning, so the two would disagree the moment either picked its own. The field agreeing
		// with what the layer puts on the ground - not merely resembling it - is the whole invariant.
		// An ELLIPSE rather than a circle: the pool lies on the ground and the ground is seen at an angle, so
		// its two axes differ (the lamps author 15 x 7.5 tiles). Distance is normalised per axis, which makes
		// the falloff run over the ellipse exactly as it runs over the drawn quad.
		void add_radial(double world_x, double world_y, double radius_x, double radius_y, const color& tint,
		                double plateau, double falloff_power)
		{
			if (radius_x <= 0.0 || radius_y <= 0.0)
			{
				return;
			}
			const float tr = tint.r / channel_max;
			const float tg = tint.g / channel_max;
			const float tb = tint.b / channel_max;
			if (tr <= 0.0f && tg <= 0.0f && tb <= 0.0f)
			{
				return;
			}
			// only the cells the emitter can actually reach, clipped to the grid - the ellipse's own bounds,
			// so a foreshortened pool no longer walks four times the cells it can light
			const int min_x = cell_index(world_x - radius_x - m_origin_x);
			const int max_x = cell_index(world_x + radius_x - m_origin_x);
			const int min_y = cell_index(world_y - radius_y - m_origin_y);
			const int max_y = cell_index(world_y + radius_y - m_origin_y);
			for (int y = std::max(0, min_y); y <= std::min(m_height - 1, max_y); ++y)
			{
				for (int x = std::max(0, min_x); x <= std::min(m_width - 1, max_x); ++x)
				{
					const double dx = (cell_center_x(x) - world_x) / radius_x;
					const double dy = (cell_center_y(y) - world_y) / radius_y;
					const double distance = std::hypot(dx, dy); // 1 on the ellipse, whatever its aspect
					if (distance >= 1.0)
					{
						continue;
					}
					const auto falloff = static_cast<float>(glow_falloff(distance, plateau, falloff_power));
					cell& c = m_cells[index_of(x, y)];
					c.r = screen(c.r, tr * falloff);
					c.g = screen(c.g, tg * falloff);
					c.b = screen(c.b, tb * falloff);
				}
			}
		}

		// The light reaching a world point, as the colour a sprite drawn there should be modulated by.
		// Bilinear between cell centres, because a sprite stepping between cells would otherwise visibly
		// jump a shade. Clamped at the edges - the margin exists so that rarely matters.
		[[nodiscard]] color sample(double world_x, double world_y) const
		{
			if (m_cells.empty())
			{
				return color{channel_full, channel_full, channel_full, channel_full};
			}
			const double grid_x = (world_x - m_origin_x) / light_field_cell_pixels - 0.5;
			const double grid_y = (world_y - m_origin_y) / light_field_cell_pixels - 0.5;
			const int x0 = std::clamp(static_cast<int>(std::floor(grid_x)), 0, m_width - 1);
			const int y0 = std::clamp(static_cast<int>(std::floor(grid_y)), 0, m_height - 1);
			const int x1 = std::min(x0 + 1, m_width - 1);
			const int y1 = std::min(y0 + 1, m_height - 1);
			const auto fx = static_cast<float>(std::clamp(grid_x - std::floor(grid_x), 0.0, 1.0));
			const auto fy = static_cast<float>(std::clamp(grid_y - std::floor(grid_y), 0.0, 1.0));
			const cell& c00 = m_cells[index_of(x0, y0)];
			const cell& c10 = m_cells[index_of(x1, y0)];
			const cell& c01 = m_cells[index_of(x0, y1)];
			const cell& c11 = m_cells[index_of(x1, y1)];
			const auto mix = [&](float a, float b, float c, float d)
			{
				const float top = a + (b - a) * fx;
				const float bottom = c + (d - c) * fx;
				return top + (bottom - top) * fy;
			};
			return color{to_channel(mix(c00.r, c10.r, c01.r, c11.r)),
			             to_channel(mix(c00.g, c10.g, c01.g, c11.g)),
			             to_channel(mix(c00.b, c10.b, c01.b, c11.b)), channel_full};
		}

		[[nodiscard]] bool empty() const { return m_cells.empty(); }
		[[nodiscard]] int width() const { return m_width; }
		[[nodiscard]] int height() const { return m_height; }

	private:
		// Accumulated light per cell, in 0..1 per channel rather than 8-bit: a cell is written many times as
		// emitters land on it, and rounding to a byte at each step would drift.
		struct cell
		{
			float r = 0.0f;
			float g = 0.0f;
			float b = 0.0f;
		};

		static constexpr float channel_max = 255.0f;
		static constexpr std::uint8_t channel_full = 255;

		[[nodiscard]] static float screen(float dst, float src) { return dst + src - dst * src; }

		[[nodiscard]] static std::uint8_t to_channel(float value)
		{
			return static_cast<std::uint8_t>(
				std::clamp(static_cast<int>(std::lround(value * channel_max)), 0, static_cast<int>(channel_full)));
		}

		[[nodiscard]] static int cell_index(double offset)
		{
			return static_cast<int>(std::floor(offset / light_field_cell_pixels));
		}

		[[nodiscard]] double cell_center_x(int x) const
		{
			return m_origin_x + (x + 0.5) * light_field_cell_pixels;
		}

		[[nodiscard]] double cell_center_y(int y) const
		{
			return m_origin_y + (y + 0.5) * light_field_cell_pixels;
		}

		[[nodiscard]] std::size_t index_of(int x, int y) const
		{
			return static_cast<std::size_t>(y) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(x);
		}

		std::vector<cell> m_cells;
		double m_origin_x = 0.0; // world position of cell (0,0)'s top-left corner
		double m_origin_y = 0.0;
		int m_width = 0;
		int m_height = 0;
	};

} // namespace hb::client
