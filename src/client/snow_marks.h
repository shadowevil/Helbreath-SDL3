#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	// HB-0905: a walker's leg band laid on the ground (snow painter app.js legShape): the press (the furrow) and the ridge
	// (the pushed shoulder) on a 1 px grid round the feet, and where the feet touch. Built once per pose (snow_walkers).
	struct snow_leg_shape
	{
		int left = 0; // the grid's top-left from the feet (world px)
		int top = 0;
		int width = 0;
		int height = 0;
		std::vector<float> press; // 0..1 per grid px
		std::vector<float> ridge; // 0..1 per grid px
		int band = 0;             // the leg band's height (sprite px): the sinking's scale
		bool has_contact = false;
		double contact_x = 0.0;   // the feet's centre from the draw anchor (world px, on the ground)
		double contact_y = 0.0;
		int contact_width = 0;    // px across the feet
	};

	// HB-0905: the disturbance field (snow_layer.js "the disturbance field", snow.md sect. 5). World-space texels hold a
	// press and a ridge with the time each was stamped; a mark eases back to nothing exactly refill seconds after it was
	// made. Texels live per 32 px block only while a mark in them lives, so the field costs nothing where nobody walks.
	// The blocks a mark shows in are kept apart (live_block), so the snow field repaints only those.
	class snow_marks
	{
	public:
		static constexpr int block_px = 32;          // snow_layer.js BLOCK_PX: disturbed ground repaints in 32 px blocks
		static constexpr int fine_texel_px = 2;      // DISTURB_FINE_FROM up
		static constexpr int coarse_texel_px = 4;    // below it
		static constexpr int feather_reach_px = 7;   // TRAIL_FEATHER_REACH_PX: the slider's 8 px x 0.75, rounded up
		static constexpr double feather_step = 0.75; // TRAIL_FEATHER_STEP: trail_feather 1 blurs the marks +-0.75 px
		static constexpr int window_px = block_px + 2; // a block and its 1 px ring (the slopes read it)
		// light snow: a print presses 70 % of the snow at its centre; inside a trail all of it (FOOT_DEPTH, FOOT_IN_TRAIL)
		static constexpr double foot_depth = 0.7;
		static constexpr double foot_in_trail = 1.0;
		static constexpr double stamp_edge_px = 1.5;   // STAMP_EDGE: px of soft edge round a print
		static constexpr double stamp_floor = 0.002;   // a leg shape px under this presses nothing

		// A block a mark shows in: until when (every mark it can read is gone then), whether a stamp landed since its
		// last paint, and which chunk texture that paint went into.
		struct live_block
		{
			double until = 0.0;
			bool stamped = true;
			bool painted = false;
			double painted_at = 0.0;
			std::uint64_t painted_serial = 0;
		};

		// Drops every mark.
		void clear();
		// The texel size (fine_texel_px or coarse_texel_px; a change drops every mark) and the refill time.
		void configure(int texel_px, double refill_seconds);
		[[nodiscard]] int texel_px() const { return m_texel_px; }
		[[nodiscard]] bool empty() const { return m_blocks.empty(); }

		// A footprint at world px (x, y), its long axis along the unit (dir_x, dir_y); deep: a print inside a trail.
		void stamp_foot(double x, double y, double dir_x, double dir_y, double now, bool deep, double length,
		                double width);
		// A leg shape pressed in with its feet at world px (x, y), `depth` the share of the snow it carves.
		void stamp_shape(double x, double y, const snow_leg_shape& shape, double depth, double now);

		[[nodiscard]] std::unordered_map<std::int64_t, live_block>& blocks() { return m_blocks; }
		// The marks over a block and its 1 px ring (window_px squared, row-major from the block's (-1, -1)), read through
		// a box blur of +-feather_px (trail_feather x feather_step, capped at feather_reach_px).
		void marks_of(int block_x, int block_y, double now, double feather_px, std::vector<float>& press,
		              std::vector<float>& ridge);
		// Lets go of texels whose every mark has refilled.
		void forget_refilled(double now);

		[[nodiscard]] static std::int64_t block_key(int block_x, int block_y)
		{
			return (static_cast<std::int64_t>(block_y) << key_shift) | static_cast<std::uint32_t>(block_x);
		}
		[[nodiscard]] static int key_x(std::int64_t key) { return static_cast<std::int32_t>(key & key_low_mask); }
		[[nodiscard]] static int key_y(std::int64_t key) { return static_cast<int>(key >> key_shift); }

	private:
		static constexpr int key_shift = 32;
		static constexpr std::int64_t key_low_mask = 0xFFFFFFFF;
		static constexpr double never_stamped = -1e9; // a texel's stamp time before any stamp
		// the field's ceilings (20 walkers in deep snow hold ~260 blocks, measured 2026-12-08): texel blocks drop the
		// oldest refill past theirs (~6 KiB each at the fine texel); live blocks refuse new ones past theirs
		static constexpr std::size_t max_texel_blocks = 2048;
		static constexpr std::size_t max_live_blocks = 4096;

		// one block's texels, (block_px / texel_px) squared
		struct texel_block
		{
			std::vector<float> press;
			std::vector<float> ridge;
			std::vector<double> press_at;
			std::vector<double> ridge_at;
			double last_stamp = 0.0;
		};

		[[nodiscard]] int texels_per_block() const { return block_px / m_texel_px; }
		// a mark of amplitude a stamped at `at`, eased back over the refill time
		[[nodiscard]] double faded(float amplitude, double at, double now) const;
		void stamp_texel(int texel_x, int texel_y, double press, double ridge, double now);
		// the blocks over world px [x0, x1] x [y0, y1], widened by the feather's reach, live until a refill from now
		void mark_blocks(double x0, double y0, double x1, double y1, double now);

		int m_texel_px = fine_texel_px;
		double m_refill_seconds = 5.0;
		std::unordered_map<std::int64_t, texel_block> m_texels;
		std::unordered_map<std::int64_t, live_block> m_blocks;
		// marks_of's working grids, kept so a repaint allocates nothing
		std::vector<float> m_grid_press;
		std::vector<float> m_grid_ridge;
		std::vector<float> m_wide_press;
		std::vector<float> m_wide_ridge;
		std::vector<float> m_blur;
	};
}
