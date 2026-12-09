#include "snow_field.h"

#include "angles.h"
#include "grass_tiles.h"
#include "snow_core.h"
#include "water_bake.h"    // mask_water
#include "water_surface.h" // the rocky tiles' per-pixel water
#include "water_tiles.h"

#include "shared/game/map_file.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#include <numbers>
#include <utility>

// snow_layer.js, number for number (its constant names in the comments where they differ), the drift banks against
// objects included, except where the painter seams at chunk borders (HB-0912): the grid margin covers the chained blurs
// and the margin reads the neighbour chunks' grass holds. The disturbance field is a later phase; the caps and the front
// mounds are snow_caps'.

namespace hb::client
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		constexpr double chunk_bake_report_ms = 100.0; // a chunk bake past this on its worker is logged (Debug runs ~30-50)

		constexpr int share_blur_radius = 3;
		constexpr int share_blur_passes = 2;
		constexpr int surface_blur_radius = 6;
		constexpr int surface_blur_passes = 2;
		constexpr int slope_reach_px = 1; // the central-difference slopes and the kept 1 px ring read one px past the chunk
		// HB-0912: a chunk's depth grid reaches this far past it. The shading surface blurs the blurred share, so a grid px
		// is exact only this far in from the grid edge (each blur pass clamps there); any less and two neighbours shade
		// their shared border from different data (the painter's GRID_MARGIN 16 is short by 3)
		constexpr int grid_margin = share_blur_radius * share_blur_passes + surface_blur_radius * surface_blur_passes
		                            + slope_reach_px;
		static_assert(grid_margin <= grass_bake::chunk_px, "the margin's hold comes from the eight neighbour chunks only");
		constexpr int grid_side = grass_bake::chunk_px + 2 * grid_margin; // snow_layer.js S
		constexpr std::size_t grid_cells = static_cast<std::size_t>(grid_side) * grid_side;
		constexpr int step_edge_blur_radius = 2; // STEP_EDGE_BLUR_RADIUS: the step edge's own light blur
		constexpr double step_edge_span_widths = 2.0; // the step edge's bump spans 2 x step_edge_px
		// STEP_FACING_REACH_PX: the step edge reads which way it faces across this many px each side (the chamfer
		// distance is stepped; a wider read steadies the direction)
		constexpr int step_facing_reach_px = 3;
		constexpr double step_facing_floor = 1e-6; // a flatter distance than this faces nowhere (both weights blend)
		constexpr double step_crisp_low = 0.1;     // STEP_CRISP_LOW: the earliest a camera-facing edge may peak (of its span)
		constexpr double signed_noise_span = 2.0;     // 2 n - 1: value noise 0..1 to -1..1
		constexpr int max_reach_tiles = 3;   // the step reach slider's top: the distance field reads this far past
		constexpr int max_reach_px = max_reach_tiles * grass_bake::tile_px;
		constexpr int region_side = grid_side + 2 * max_reach_px; // snow_layer.js RW
		constexpr std::size_t region_cells = static_cast<std::size_t>(region_side) * region_side;
		// the step-down onto non-grass (user, 2026-12-08: "a few steps down from the thick snow on the grass")
		constexpr double step_noise_px = 6.0;
		constexpr double step_noise_scale = 14.0;
		constexpr double step_noise_fine = 2.7;
		constexpr double step_noise_fine_share = 0.35;
		constexpr std::int64_t step_salt = 5113;
		constexpr std::int64_t step_fine_salt = 1;
		constexpr std::int64_t step_grain_salt = 2;
		constexpr double edge_soft_px = 6.0;
		constexpr double dist_cap = 255.0;
		constexpr int chamfer_straight = 3;
		constexpr int chamfer_diagonal = 4;
		constexpr int chamfer_infinity = 65535;
		constexpr int hole_close_px = 8;     // grass mask holes and notches narrower than about 16 px fill with snow
		constexpr double step_soft = 0.55;   // the last 55 % of each terrace eases down to the next
		constexpr double step_feather_inner = 0.5;
		constexpr double step_grain = 0.6;
		constexpr double step_grain_freq = 0.8;
		constexpr double share_floor = 0.002; // a share under it lies bare
		// the very faint blue (user, 2026-12-08: "A very faint blue - but blue none the less"): snow_look.h snow_tint_of
		constexpr double shade_gain = 1.0;
		constexpr double shade_min = 0.8;
		constexpr double shade_max = 1.03;
		constexpr double bright_share = 0.2;
		constexpr double thick_shade_covers = 2.0;
		constexpr double slope_max = 0.45;
		constexpr double slope_half = 0.5; // central difference
		constexpr double shadow_blue = 0.6;
		constexpr double grain_breakup = 0.8;
		constexpr double grain_tone = 0.09;
		constexpr double thin_tone = 0.1;
		constexpr double thin_tone_covers = 3.0;
		constexpr double max_alpha = 0.97;
		constexpr double flat_tone = 0.97;
		constexpr std::int64_t grain_salt = 401;
		constexpr std::int64_t tone_salt = 402;
		constexpr double dust_full_px = 1.6;  // off grass, snow this deep reaches the blanket's full opacity
		// the walkers' marks (snow_layer.js renderBlock)
		constexpr double packed_darken = 0.06;    // PACKED_DARKEN: fully pressed snow reads 6 % darker
		constexpr double packed_blue = 0.55;      // PACKED_BLUE: and leans this far toward the blue-grey shade
		constexpr double disturb_slope_max = 1.2; // DISTURB_SLOPE_MAX: a print's or trail's own slopes shade much harder
		constexpr double mark_ridge_gain = 0.6;   // RIDGE_GAIN: ridge 1 raises the snow beside a trail by 60 % of its depth
		constexpr double disturb_fine_from = 0.6; // DISTURB_FINE_FROM: 2 px mark texels from here up, 4 px below
		constexpr float mark_floor = 1e-6f;       // a mark under this leaves the bake's px as it is
		// the drift bank against objects (snow.md sect. 4): deepest at the base, falling as (1 - d / width)^2 so its face
		// stays attached to the wall; deeper snow widens it
		constexpr double bank_w_base = 0.7;   // BANK_W_BASE: bank width x (0.7 + 0.6 x depth)
		constexpr double bank_w_grow = 0.6;   // BANK_W_GROW
		constexpr double bank_noise_px = 22.0; // BANK_NOISE_PX: its wander scale
		constexpr double bank_road_share = 0.5; // BANK_ROAD_SHARE: off grass a bank holds half plus half the share
		constexpr double bank_uneven_share = 0.5; // the wander moves the bank +-50 % of unevenness
		constexpr std::int64_t bank_salt = 5227;  // BANK_SALT
		constexpr int bank_blur_radius = 3;   // BANK_BLUR_RADIUS: the bank's own light smoothing (the ground's is 6)
		static_assert(grid_margin >= bank_blur_radius * surface_blur_passes + slope_reach_px
		                  && grid_margin >= step_facing_reach_px + step_edge_blur_radius * share_blur_passes + slope_reach_px,
		              "the grid margin covers every blur's reach");
		// a chunk's region reaches this far round it on each side (snow_layer.js: the grid margin plus the widest reach)
		constexpr int region_reach_px = grid_margin + max_reach_px;
		constexpr std::uint64_t fnv_offset = 1469598103934665603ULL;
		constexpr std::uint64_t fnv_prime = 1099511628211ULL;
		constexpr double channel_max = 255.0;
		constexpr double half = 0.5;
		// intensity cut-offs (snow.md sect. 6 "Snow intensity")
		constexpr double flat_below = snow_field::flat_intensity_below;
		constexpr double drift_fine_from = 0.75;
		constexpr double drift_mid_from = 0.35;
		constexpr int texel_fine = 1;
		constexpr int texel_mid = 2;
		constexpr int texel_coarse = 4;
		constexpr std::int64_t texel_row_stride = 65536; // a drift texel's cache key: row x stride + column
		constexpr double glint_cross_from = 0.7;
		constexpr double glint_bloom_from = 0.5;
		constexpr double glint_sparse_scale = 3.0;
		// glints
		constexpr double glint_cell_px = 7.0;
		constexpr double glint_density_floor = 0.05;
		constexpr int glint_cell_min = 2;
		constexpr std::int64_t glint_cell_salt = 7;
		constexpr double glint_sharpness = 28.0;
		constexpr double glint_light_turn = 2.0;
		constexpr double glint_view_x = 0.071;
		constexpr double glint_view_y = 0.053;
		constexpr double glint_min = 0.04;
		constexpr double glint_cross_min = 0.5;
		constexpr double glint_cross_alpha = 0.45;
		constexpr double bloom_min = 0.45;
		constexpr int bloom_radius = 4;
		constexpr double bloom_alpha = 0.45;
		constexpr double glint_depth_covers = 1.2; // a glint only on snow this many cover depths deep
		constexpr double moon_glint_strength = 0.45;
		constexpr std::array<std::uint8_t, 3> sun_glint{255, 250, 232};
		constexpr std::array<std::uint8_t, 3> moon_glint{176, 200, 255};
		// bloom(): a radial gradient's stops (offset, alpha)
		constexpr double bloom_inner_alpha = 0.9;
		constexpr double bloom_mid_offset = 0.35;
		constexpr double bloom_mid_alpha = 0.3;
		constexpr auto channel_full = static_cast<std::uint8_t>(channel_max); // an opaque or full colour byte

		[[nodiscard]] int floor_div(int value, int divisor)
		{
			return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
		}

		[[nodiscard]] double js_round(double value)
		{
			return std::floor(value + half);
		}

		[[nodiscard]] std::uint8_t to_channel(double value)
		{
			return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, static_cast<long>(channel_max)));
		}

		// one px to shade: its depth h (px) and slopes (px / px, clamped by the caller), its world px, how pressed it is
		// and the thin blanket's opacity floor
		struct shade_input
		{
			double h = 0.0;
			double hx = 0.0;
			double hy = 0.0;
			int wx = 0;
			int wy = 0;
			double packed = 0.0;
			double floor_share = 0.0;
			double edge = 0.0; // the step edge (0..1): a light-independent shade
		};

		// one px's RGBA (snow_layer.js shadePx), shared by the bake and the marks' repaint; false (rgba untouched) where
		// it shows nothing
		bool shade_px(const shade_input& in, const snow_look& look, bool flat, const snow_tint& tint, double light_x,
		              double light_y, std::uint8_t* rgba)
		{
			const double grain_n = flat ? 0.0 : grass_bake::hash(in.wx, in.wy, grain_salt);
			const double cover = std::max(in.floor_share,
			                              snow_core::clamp01((in.h - grain_n * look.grain * look.cover_px * grain_breakup)
			                                                 / look.cover_px));
			if (cover <= 0.0)
			{
				return false;
			}
			double s = flat_tone;
			double tone = 1.0;
			if (!flat)
			{
				// low contrast: away from the light shades soft blue-grey, toward it brightens only a little, and thin snow
				// takes almost no shading; pressed snow reads a little darker
				const double thick = snow_core::clamp01(in.h / (look.cover_px * thick_shade_covers));
				const double lit = -(in.hx * light_x + in.hy * light_y) * thick;
				const double edge_shade = in.edge * thick * look.step_edge_shade;
				s = std::clamp(1.0 + look.shade * shade_gain * (lit > 0.0 ? lit * bright_share : lit)
				                   - in.packed * packed_darken - edge_shade,
				               shade_min, shade_max);
				tone = 1.0 + (grass_bake::hash(in.wx, in.wy, tone_salt) - half) * look.grain * grain_tone;
			}
			const double k = s * tone * (1.0 - thin_tone + thin_tone * snow_core::clamp01(in.h / (look.cover_px * thin_tone_covers)));
			const double blue = std::max(s < 1.0 ? (1.0 - s) / (1.0 - shade_min) * shadow_blue : 0.0, in.packed * packed_blue);
			for (std::size_t c = 0; c < tint.snow.size(); ++c)
			{
				rgba[c] = to_channel((tint.snow[c] + (tint.shadow[c] - tint.snow[c]) * blue) * k);
			}
			rgba[tint.snow.size()] = to_channel(cover * max_alpha * channel_max);
			return rgba[tint.snow.size()] != 0;
		}

		// distance (px x 3) to the nearest seed px, capped (snow_layer.js chamfer)
		void chamfer(const std::vector<std::uint8_t>& seed, std::vector<std::uint16_t>& d)
		{
			const int w = region_side;
			d.resize(region_cells);
			for (std::size_t i = 0; i < region_cells; ++i)
			{
				d[i] = seed[i] != 0 ? 0 : static_cast<std::uint16_t>(chamfer_infinity);
			}
			const auto relax = [&d](std::size_t j, int step, int& v)
			{ v = std::min(v, static_cast<int>(d[j]) + step); };
			for (int y = 0; y < w; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					const std::size_t i = static_cast<std::size_t>(y) * w + x;
					int v = d[i];
					if (x > 0)
					{
						relax(i - 1, chamfer_straight, v);
					}
					if (y > 0)
					{
						relax(i - w, chamfer_straight, v);
						if (x > 0)
						{
							relax(i - w - 1, chamfer_diagonal, v);
						}
						if (x < w - 1)
						{
							relax(i - w + 1, chamfer_diagonal, v);
						}
					}
					d[i] = static_cast<std::uint16_t>(v);
				}
			}
			for (int y = w - 1; y >= 0; --y)
			{
				for (int x = w - 1; x >= 0; --x)
				{
					const std::size_t i = static_cast<std::size_t>(y) * w + x;
					int v = d[i];
					if (x < w - 1)
					{
						relax(i + 1, chamfer_straight, v);
					}
					if (y < w - 1)
					{
						relax(i + w, chamfer_straight, v);
						if (x < w - 1)
						{
							relax(i + w + 1, chamfer_diagonal, v);
						}
						if (x > 0)
						{
							relax(i + w - 1, chamfer_diagonal, v);
						}
					}
					d[i] = static_cast<std::uint16_t>(v);
				}
			}
		}

		// the same distance plus which seed it came from: own[i] = the owner (non-zero) of the nearest seed
		// (snow_layer.js chamferOwned)
		void chamfer_owned(const std::vector<std::int32_t>& seed, std::vector<std::uint16_t>& d, std::vector<std::int32_t>& own)
		{
			const int w = region_side;
			d.resize(region_cells);
			own = seed;
			for (std::size_t i = 0; i < region_cells; ++i)
			{
				d[i] = seed[i] != 0 ? 0 : static_cast<std::uint16_t>(chamfer_infinity);
			}
			const auto relax = [&d, &own](std::size_t i, std::size_t j, int step)
			{
				if (d[j] + step < d[i])
				{
					d[i] = static_cast<std::uint16_t>(d[j] + step);
					own[i] = own[j];
				}
			};
			for (int y = 0; y < w; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					const std::size_t i = static_cast<std::size_t>(y) * w + x;
					if (x > 0)
					{
						relax(i, i - 1, chamfer_straight);
					}
					if (y > 0)
					{
						relax(i, i - w, chamfer_straight);
						if (x > 0)
						{
							relax(i, i - w - 1, chamfer_diagonal);
						}
						if (x < w - 1)
						{
							relax(i, i - w + 1, chamfer_diagonal);
						}
					}
				}
			}
			for (int y = w - 1; y >= 0; --y)
			{
				for (int x = w - 1; x >= 0; --x)
				{
					const std::size_t i = static_cast<std::size_t>(y) * w + x;
					if (x < w - 1)
					{
						relax(i, i + 1, chamfer_straight);
					}
					if (y < w - 1)
					{
						relax(i, i + w, chamfer_straight);
						if (x < w - 1)
						{
							relax(i, i + w + 1, chamfer_diagonal);
						}
						if (x > 0)
						{
							relax(i, i + w - 1, chamfer_diagonal);
						}
					}
				}
			}
		}

		// a box blur along one axis of the grid: step 1 = rows, step grid_side = columns (edges clamp)
		void box_blur(const std::vector<float>& src, std::vector<float>& dst, int step, int line_step, int radius)
		{
			const float norm = 1.0f / static_cast<float>(2 * radius + 1);
			const int last = grid_side - 1;
			for (int line = 0; line < grid_side; ++line)
			{
				const int base = line * line_step;
				float sum = 0.0f;
				for (int k = -radius; k <= radius; ++k)
				{
					sum += src[static_cast<std::size_t>(base + std::clamp(k, 0, last) * step)];
				}
				for (int i = 0; i < grid_side; ++i)
				{
					dst[static_cast<std::size_t>(base + i * step)] = sum * norm;
					sum += src[static_cast<std::size_t>(base + std::min(last, i + radius + 1) * step)]
					       - src[static_cast<std::size_t>(base + std::max(0, i - radius) * step)];
				}
			}
		}

		void blur_grid(std::vector<float>& grid, std::vector<float>& scratch, int radius, int passes)
		{
			for (int k = 0; k < passes; ++k)
			{
				box_blur(grid, scratch, 1, grid_side, radius);
				box_blur(scratch, grid, grid_side, 1, radius);
			}
		}

		// the chunk's geometry: per grid px whether it is grass or water, and its distances to grass and to bare ground
		struct chunk_shape
		{
			int grid_x = 0; // world px of grid px 0
			int grid_y = 0;
			std::vector<std::uint8_t> grass;
			std::vector<std::uint8_t> water;
			std::vector<float> to_grass; // px, capped
			std::vector<float> to_bare;
		};

		// which way a step edge faces in screen space (snow_layer.js facingDown): -1 away from the camera (the top of the
		// screen) .. 1 toward it, the direction the distance from the grass grows
		[[nodiscard]] double facing_down(const chunk_shape& shape, std::size_t o)
		{
			const int x = static_cast<int>(o % grid_side);
			const int y = static_cast<int>(o / grid_side);
			const auto at = [&shape](int ax, int ay)
			{
				return static_cast<double>(shape.to_grass[static_cast<std::size_t>(std::clamp(ay, 0, grid_side - 1)) * grid_side
				                                          + static_cast<std::size_t>(std::clamp(ax, 0, grid_side - 1))]);
			};
			const double gx = at(x + step_facing_reach_px, y) - at(x - step_facing_reach_px, y);
			const double gy = at(x, y + step_facing_reach_px) - at(x, y - step_facing_reach_px);
			const double length = std::hypot(gx, gy);
			return length > step_facing_floor ? gy / length : 0.0;
		}

		// a px's share of the level from where it lies (snow_layer.js coverShare): grass eased in from its edge, water
		// none, other ground the blanket b with the step-down from the grass. `edge` (0..1): the step edge, the narrow
		// shade at the top of the step-down's first riser
		[[nodiscard]] double cover_share(const chunk_shape& shape, std::size_t o, const snow_look& look, double b,
		                                 std::int64_t seed, double& edge)
		{
			edge = 0.0;
			if (shape.water[o] != 0)
			{
				return 0.0;
			}
			if (shape.grass[o] != 0)
			{
				return look.edge_light + (1.0 - look.edge_light) * snow_core::ease(shape.to_bare[o] / edge_soft_px);
			}
			const double top = std::max(b, look.edge_light);
			const double reach = look.step_reach * grass_bake::tile_px;
			const double dg = shape.to_grass[o];
			const double feather = std::max(0.0, look.step_feather);
			if (reach <= 0.0 || dg >= reach + step_noise_px + feather * (1.0 + step_grain))
			{
				return b;
			}
			const double wx = shape.grid_x + static_cast<int>(o % grid_side);
			const double wy = shape.grid_y + static_cast<int>(o / grid_side);
			const std::int64_t salt = seed + step_salt;
			const double n = (1.0 - step_noise_fine_share) * snow_core::value_noise(wx / step_noise_scale, wy / step_noise_scale, salt)
			                 + step_noise_fine_share * snow_core::value_noise(wx * step_noise_fine / step_noise_scale,
			                                                                  wy * step_noise_fine / step_noise_scale,
			                                                                  salt + step_fine_salt);
			// the feather's grain: a fine per-px jitter of the distance, so each riser ends in a broken, thinning fringe
			const double grain = feather > 0.0 ? (snow_core::value_noise(wx * step_grain_freq, wy * step_grain_freq,
			                                                             salt + step_grain_salt) - half) * 2.0 * feather * step_grain
			                                   : 0.0;
			const double d = std::max(0.0, dg + (2.0 * n - 1.0) * step_noise_px + grain);
			// the step edge wanders with the risers' coarse noise only: their grain and fine wiggle would scratch a line
			const double coarse = snow_core::value_noise(wx / step_noise_scale, wy / step_noise_scale, salt);
			const double d_edge = std::max(0.0, dg + (signed_noise_span * coarse - 1.0) * step_noise_px);
			// a riser facing the camera shows its face, so its edge is the thick line; one facing away shows only its lip
			// (user, 2026-12-08: "the thicker line needs to be the edge facing the camera, the thinner line being away")
			const double edge_w = std::max(0.0, look.step_edge_px);
			const double facing = edge_w > 0.0 && top > b ? snow_core::ease(half + half * facing_down(shape, o)) : 0.0;
			const double w = edge_w * (look.step_edge_back + (look.step_edge_front - look.step_edge_back) * facing);
			// where the bump peaks across its span: a camera-facing edge darkens crisply at the drop and fades long down
			// the slope (a raised ledge, not a groove); one facing away stays even
			const double peak = half + (std::clamp(look.step_edge_crisp, step_crisp_low, half) - half) * facing;
			const int count = std::max(1, static_cast<int>(js_round(look.step_count)));
			const double terrace = reach / count;
			double steps = 0.0;
			for (int j = 1; j <= count; ++j)
			{
				const double fw = feather * (step_feather_inner + (1.0 - step_feather_inner) * j / count);
				const double rise_from = (j - step_soft) * terrace - fw;
				steps += snow_core::ease((d - rise_from) / (step_soft * terrace + 2.0 * fw));
				// the first riser only (one per change in elevation): a sine-squared bump 2 x its width wide, starting half
				// its width above where the snow starts to drop and peaking at `peak` of its span
				if (j == 1 && w > 0.0 && top > b)
				{
					const double t = (d_edge - rise_from + w * half) / (step_edge_span_widths * w);
					if (t > 0.0 && t < 1.0)
					{
						const double u = t < peak ? half * t / peak : half + half * (t - peak) / (1.0 - peak);
						const double bump = std::sin(std::numbers::pi * u);
						edge = bump * bump;
					}
				}
			}
			return b + (top - b) * std::max(0.0, 1.0 - steps / count);
		}
	}

	void snow_field::reset(const hb::shared::game::map_data& map, std::string_view map_name, const grass_tiles& grass,
	                       const water_tiles& water, const water_surface* water_masks, const grass_field& holds)
	{
		clear();
		m_width = map.width;
		m_height = map.height;
		m_chunks_x = (m_width + chunk_tiles - 1) / chunk_tiles;
		m_chunks_y = (m_height + chunk_tiles - 1) / chunk_tiles;
		m_tile_id = map.tile_id;
		m_water_flag.resize(map.attributes.size());
		for (std::size_t i = 0; i < map.attributes.size(); ++i)
		{
			m_water_flag[i] = (map.attributes[i] & hb::shared::game::map_flags::water) != 0 ? 1 : 0;
		}
		m_seed = snow_core::map_seed(map_name);
		m_grass = &grass;
		m_holds = &holds;
		m_water = &water;
		m_water_masks = water_masks; // loaded or not: set_params and the bakes ask when they run
		m_loaded = true;
	}

	void snow_field::clear()
	{
		++m_generation; // a bake still running for the old map is dropped when it lands
		drop_marks(nullptr);
		m_chunks.clear();
		m_pending.clear();
		m_uploads.clear();
		m_visible.clear();
		{
			const std::scoped_lock lock(m_request_mutex);
			m_requests.clear();
		}
		m_tile_id.clear();
		m_water_flag.clear();
		m_banks.clear();
		m_bank_buckets.clear();
		m_bank_signatures.clear();
		m_grass = nullptr;
		m_holds = nullptr;
		m_water = nullptr;
		m_water_masks = nullptr;
		m_loaded = false;
#ifdef DEF_CLAUDE_TESTING
		note_stats();
#endif
	}

	void snow_field::set_params(const params& chosen)
	{
		m_params = chosen;
		bake_key key{};
		key.level = js_round(std::clamp(chosen.level, 0.0, 1.0) / level_bake_step) * level_bake_step;
		key.blanket = js_round(std::clamp(chosen.blanket, 0.0, 1.0) / level_bake_step) * level_bake_step;
		const double intensity = std::clamp(chosen.intensity, 0.0, 1.0);
		key.flat = intensity < flat_below;
		key.texel = intensity >= drift_fine_from ? texel_fine : intensity >= drift_mid_from ? texel_mid : texel_coarse;
		key.theta = std::fmod(js_round(chosen.theta / theta_bake_step) * theta_bake_step + full_circle_degrees,
		                      full_circle_degrees);
		key.sun = chosen.sun;
		key.look = chosen.look;
		key.masks = m_water_masks != nullptr && m_water_masks->is_loaded(); // the Animated water setting turned on mid-map
		m_live = key.level > 0.0;
		if (key == m_key)
		{
			return;
		}
		m_key = key;
		// the chunks held stay and draw until their re-bake lands; nothing queued for the old key is baked
		++m_version;
		m_pending.clear();
		const std::scoped_lock lock(m_request_mutex);
		m_requests.clear();
	}

	void snow_field::set_banks(const std::vector<bank_column>& columns)
	{
		if (columns == m_banks)
		{
			return;
		}
		m_banks = columns;
		m_bank_buckets.clear();
		m_bank_signatures.clear();
		if (m_chunks_x <= 0 || m_chunks_y <= 0)
		{
			return;
		}
		// each column into every chunk whose region (the chunk plus region_reach_px round it) holds one of its seed px
		for (const bank_column& column : m_banks)
		{
			const int first_x = std::max(0, floor_div(column.x - region_reach_px - chunk_px, chunk_px) + 1);
			const int last_x = std::min(m_chunks_x - 1, floor_div(column.x + region_reach_px, chunk_px));
			const int top = column.y - (bank_seed_rows - 1);
			const int first_y = std::max(0, floor_div(top - region_reach_px - chunk_px, chunk_px) + 1);
			const int last_y = std::min(m_chunks_y - 1, floor_div(column.y + region_reach_px, chunk_px));
			for (int cy = first_y; cy <= last_y; ++cy)
			{
				for (int cx = first_x; cx <= last_x; ++cx)
				{
					m_bank_buckets[cy * m_chunks_x + cx].push_back(column);
				}
			}
		}
		for (const auto& [key, bucket] : m_bank_buckets)
		{
			std::uint64_t hash = fnv_offset;
			for (const bank_column& column : bucket)
			{
				for (const std::int64_t value : {static_cast<std::int64_t>(column.x), static_cast<std::int64_t>(column.y),
				                                 static_cast<std::int64_t>(std::lround(column.shade * channel_max))})
				{
					hash ^= static_cast<std::uint64_t>(value);
					hash *= fnv_prime;
				}
			}
			m_bank_signatures[key] = hash;
		}
	}

	snow_field::hold_views snow_field::holds_round(int chunk_x, int chunk_y) const
	{
		hold_views views{};
		for (int ny = 0; ny < hold_side; ++ny)
		{
			for (int nx = 0; nx < hold_side; ++nx)
			{
				views[static_cast<std::size_t>(ny) * hold_side + nx] =
					m_holds->snow_hold_of(chunk_x + nx - hold_side / 2, chunk_y + ny - hold_side / 2);
			}
		}
		return views;
	}

	bool snow_field::holds_moved(const hold_views& now, const hold_serials& baked)
	{
		for (std::size_t n = 0; n < hold_count; ++n)
		{
			if (now[n].serial != 0 && now[n].serial != baked[n])
			{
				return true;
			}
		}
		return false;
	}

	void snow_field::request_bake(int chunk_x, int chunk_y, const hold_views& holds)
	{
		const int key = chunk_y * m_chunks_x + chunk_x;
		if (m_pending.contains(key) || m_pending.size() >= bakes_in_flight)
		{
			return;
		}
		bake_request request{};
		request.key = key;
		request.chunk_x = chunk_x;
		request.chunk_y = chunk_y;
		request.generation = m_generation.load();
		request.version = m_version.load();
		request.params = m_key;
		request.seed = m_seed;
		// HB-0912: the hold over the whole grid, from the chunk's own grass chunk and its eight neighbours, so two
		// neighbours read the same hold at their shared border (a grass chunk with none holds 1 everywhere). Copied: the
		// grass may evict or re-bake its chunks while a worker reads this
		if (std::ranges::any_of(holds, [](const grass_field::snow_hold_view& view) { return view.hold != nullptr; }))
		{
			request.hold.assign(grid_cells, 1.0f);
			// a grid row or column's three runs: in the neighbour before, the chunk, the neighbour after
			constexpr std::array<int, hold_side + 1> run_start{0, grid_margin, grid_margin + chunk_px, grid_side};
			constexpr std::array<int, hold_side> run_local{chunk_px - grid_margin, 0, 0}; // the run's first px in its chunk
			for (int ny = 0; ny < hold_side; ++ny)
			{
				for (int nx = 0; nx < hold_side; ++nx)
				{
					const grass_field::snow_hold_view& view = holds[static_cast<std::size_t>(ny) * hold_side + nx];
					request.hold_serial[static_cast<std::size_t>(ny) * hold_side + nx] = view.serial;
					if (view.hold == nullptr)
					{
						continue;
					}
					const int width = run_start[nx + 1] - run_start[nx];
					for (int gy = run_start[ny]; gy < run_start[ny + 1]; ++gy)
					{
						const int local_y = run_local[ny] + gy - run_start[ny];
						const auto from = view.hold->begin() + static_cast<std::ptrdiff_t>(local_y) * chunk_px + run_local[nx];
						const auto to = request.hold.begin() + static_cast<std::ptrdiff_t>(gy) * grid_side + run_start[nx];
						std::copy_n(from, width, to);
					}
				}
			}
		}
		if (const auto bucket = m_bank_buckets.find(key); bucket != m_bank_buckets.end())
		{
			request.banks = bucket->second;
			request.bank_signature = m_bank_signatures[key];
		}
		const int region_x = chunk_x * chunk_px - grid_margin - max_reach_px;
		const int region_y = chunk_y * chunk_px - grid_margin - max_reach_px;
		request.tile_left = floor_div(region_x, tile_px);
		request.tile_top = floor_div(region_y, tile_px);
		request.tiles_wide = floor_div(region_x + region_side - 1, tile_px) - request.tile_left + 1;
		request.tiles_high = floor_div(region_y + region_side - 1, tile_px) - request.tile_top + 1;
		const std::size_t window = static_cast<std::size_t>(request.tiles_wide) * request.tiles_high;
		request.grass.assign(window, nullptr);
		request.water.assign(window, water_none);
		std::unordered_map<std::uint16_t, std::uint16_t> mask_index; // a rocky tile's mask, copied once per window
		for (int ty = 0; ty < request.tiles_high; ++ty)
		{
			for (int tx = 0; tx < request.tiles_wide; ++tx)
			{
				const std::size_t at = static_cast<std::size_t>(ty) * request.tiles_wide + tx;
				const int map_x = request.tile_left + tx;
				const int map_y = request.tile_top + ty;
				if (map_x < 0 || map_y < 0 || map_x >= m_width || map_y >= m_height)
				{
					request.water[at] = water_off_map;
					continue;
				}
				const std::size_t cell = static_cast<std::size_t>(map_y) * m_width + map_x;
				const std::uint16_t id = m_tile_id[cell];
				request.grass[at] = m_grass->mask_of(id);
				// the client's water table (snow_data.py water_rows): painted pixels, whole tiles, or the blue rule on a
				// masked or water-flagged tile; water stays open
				const water_tiles::kind kind = m_water->kind_of(id);
				if (kind == water_tiles::kind::none && m_water_flag[cell] == 0)
				{
					continue;
				}
				if (kind == water_tiles::kind::full)
				{
					request.water[at] = water_full;
					continue;
				}
				const water_tiles::pixel_mask* painted = kind == water_tiles::kind::painted ? m_water->painted_mask(id) : nullptr;
				const auto* rocky = painted == nullptr && m_key.masks ? m_water_masks->tile_mask(id) : nullptr;
				if (painted == nullptr && rocky == nullptr)
				{
					request.water[at] = water_full; // no per-pixel read of this tile: open water whole
					continue;
				}
				const auto found = mask_index.find(id);
				if (found != mask_index.end())
				{
					request.water[at] = found->second;
					continue;
				}
				std::array<std::uint8_t, tile_pixel_count> bits{};
				for (std::size_t p = 0; p < tile_pixel_count; ++p)
				{
					const bool wet = painted != nullptr ? (*painted)[p] != 0 : ((*rocky)[p] & water_bake::mask_water) != 0;
					bits[p] = wet ? 1 : 0;
				}
				const auto index = static_cast<std::uint16_t>(request.water_masks.size());
				request.water_masks.push_back(bits);
				mask_index.emplace(id, index);
				request.water[at] = index;
			}
		}
		m_pending.insert(key);
		{
			const std::scoped_lock lock(m_request_mutex);
			m_requests.push_back(std::move(request));
		}
		if (m_workers == nullptr)
		{
			m_workers = std::make_unique<worker_pool>(worker_pool::default_worker_count());
		}
		m_workers->submit([this]() { bake_next(); });
	}

	bool snow_field::still_wanted(const bake_request& request) const
	{
		return request.generation == m_generation.load() && request.version == m_version.load()
		       && request.chunk_x >= m_focus.first_x && request.chunk_x <= m_focus.last_x
		       && request.chunk_y >= m_focus.first_y && request.chunk_y <= m_focus.last_y;
	}

	void snow_field::bake_next()
	{
		std::vector<bake_request> taken_list;
		std::vector<finished_bake> stale;
		{
			const std::scoped_lock lock(m_request_mutex);
			double nearest = std::numeric_limits<double>::infinity();
			std::size_t best = m_requests.size();
			for (std::size_t at = 0; at < m_requests.size();)
			{
				bake_request& request = m_requests[at];
				if (!still_wanted(request))
				{
					finished_bake done{};
					done.key = request.key;
					done.generation = request.generation;
					done.version = request.version;
					done.skipped = true;
					stale.push_back(std::move(done));
					m_requests[at] = std::move(m_requests.back());
					m_requests.pop_back();
					continue;
				}
				const double dx = request.chunk_x + chunk_centre_share - m_focus.centre_x;
				const double dy = request.chunk_y + chunk_centre_share - m_focus.centre_y;
				const double distance = dx * dx + dy * dy;
				if (distance < nearest)
				{
					nearest = distance;
					best = at;
				}
				++at;
			}
			if (best < m_requests.size())
			{
				taken_list.push_back(std::move(m_requests[best]));
				m_requests[best] = std::move(m_requests.back());
				m_requests.pop_back();
			}
		}
		std::vector<finished_bake> done_list = std::move(stale);
		for (const bake_request& taken : taken_list)
		{
			finished_bake done{};
			try
			{
				done = bake(taken);
			}
			catch (const std::exception&)
			{
				done.empty = true; // posted all the same, so the frame clears the pending key; the chunk draws bare
				done.failed = true;
			}
			done.key = taken.key;
			done.generation = taken.generation;
			done.version = taken.version;
			done.hold_serial = taken.hold_serial;
			done.bank_signature = taken.bank_signature;
#ifdef DEF_CLAUDE_TESTING
			m_last_bake_ms.store(done.milliseconds);
#endif
			done_list.push_back(std::move(done));
		}
		const std::scoped_lock lock(m_finished_mutex);
		for (finished_bake& done : done_list)
		{
			m_finished.push_back(std::move(done));
		}
	}

	snow_field::finished_bake snow_field::bake(const bake_request& request)
	{
		const clock::time_point start = clock::now();
		const bake_key& key = request.params;
		const snow_look& look = key.look;
		finished_bake out{};

		// ---- buildChunk: the region's grass, water and map edge, then the distance fields ----
		const int region_x = request.chunk_x * chunk_px - grid_margin - max_reach_px;
		const int region_y = request.chunk_y * chunk_px - grid_margin - max_reach_px;
		std::vector<std::uint8_t> grass(region_cells, 0);
		std::vector<std::uint8_t> water(region_cells, 0);
		std::vector<std::uint8_t> outside(region_cells, 0);
		bool any_grass = false;
		constexpr int row_msb_bit = tile_px - 1; // bit (31 - x) of a tile row is pixel x
		for (int ty = 0; ty < request.tiles_high; ++ty)
		{
			for (int tx = 0; tx < request.tiles_wide; ++tx)
			{
				const std::size_t at = static_cast<std::size_t>(ty) * request.tiles_wide + tx;
				const grass_bake::tile_rows* mask = request.grass[at];
				const std::uint16_t wet = request.water[at];
				const bool off = wet == water_off_map;
				const std::array<std::uint8_t, tile_pixel_count>* wet_mask =
					wet != water_none && wet != water_full && !off ? &request.water_masks[wet] : nullptr;
				if (mask != nullptr)
				{
					any_grass = true;
				}
				for (int y = 0; y < tile_px; ++y)
				{
					const int ry = (request.tile_top + ty) * tile_px + y - region_y;
					if (ry < 0 || ry >= region_side)
					{
						continue;
					}
					const std::uint32_t bits = mask != nullptr ? mask->grass[static_cast<std::size_t>(y)] : 0U;
					for (int x = 0; x < tile_px; ++x)
					{
						const int rx = (request.tile_left + tx) * tile_px + x - region_x;
						if (rx < 0 || rx >= region_side)
						{
							continue;
						}
						const std::size_t r = static_cast<std::size_t>(ry) * region_side + rx;
						if (off)
						{
							outside[r] = 1;
						}
						else if (((bits >> (row_msb_bit - x)) & 1U) != 0)
						{
							grass[r] = 1;
						}
						else if (wet == water_full
						         || (wet_mask != nullptr && (*wet_mask)[static_cast<std::size_t>(y) * tile_px + x] != 0))
						{
							water[r] = 1;
						}
					}
				}
			}
		}
		chunk_shape shape{};
		shape.grid_x = request.chunk_x * chunk_px - grid_margin;
		shape.grid_y = request.chunk_y * chunk_px - grid_margin;
		shape.grass.assign(grid_cells, 0);
		shape.water.assign(grid_cells, 0);
		shape.to_grass.assign(grid_cells, static_cast<float>(dist_cap));
		shape.to_bare.assign(grid_cells, 0.0f);
		std::vector<std::uint16_t> to_grass;
		std::vector<std::uint16_t> to_bare;
		if (any_grass)
		{
			// close the grass mask over holes and notches up to hole_close_px (dilate, then erode)
			constexpr int close_reach = hole_close_px * chamfer_straight;
			std::vector<std::uint16_t> raw;
			chamfer(grass, raw);
			std::vector<std::uint8_t> not_dilated(region_cells, 0);
			for (std::size_t i = 0; i < region_cells; ++i)
			{
				not_dilated[i] = raw[i] > close_reach ? 1 : 0;
			}
			std::vector<std::uint16_t> to_not_dilated;
			chamfer(not_dilated, to_not_dilated);
			for (std::size_t i = 0; i < region_cells; ++i)
			{
				if (grass[i] == 0 && water[i] == 0 && to_not_dilated[i] > close_reach)
				{
					grass[i] = 1;
				}
			}
			chamfer(grass, to_grass);
			std::vector<std::uint8_t> bare(region_cells, 0);
			for (std::size_t i = 0; i < region_cells; ++i)
			{
				bare[i] = grass[i] != 0 ? 0 : 1;
			}
			chamfer(bare, to_bare);
		}
		for (int y = 0; y < grid_side; ++y)
		{
			for (int x = 0; x < grid_side; ++x)
			{
				const std::size_t r = static_cast<std::size_t>(y + max_reach_px) * region_side + x + max_reach_px;
				const std::size_t o = static_cast<std::size_t>(y) * grid_side + x;
				shape.grass[o] = grass[r];
				shape.water[o] = water[r] != 0 || outside[r] != 0 ? 1 : 0;
				if (any_grass)
				{
					shape.to_grass[o] = static_cast<float>(std::min(dist_cap, to_grass[r] / static_cast<double>(chamfer_straight)));
					shape.to_bare[o] = static_cast<float>(std::min(dist_cap, to_bare[r] / static_cast<double>(chamfer_straight)));
				}
			}
		}

		// drifts against objects: the distance to the nearest object base px (its bottom bank_seed_rows rows) and whose
		std::vector<float> to_base;
		std::vector<std::int32_t> base_owner;
		if (!request.banks.empty())
		{
			std::vector<std::int32_t> seed(region_cells, 0);
			for (std::size_t c = 0; c < request.banks.size(); ++c)
			{
				const bank_column& column = request.banks[c];
				const int rx = column.x - region_x;
				for (int r = 0; r < bank_seed_rows; ++r)
				{
					const int ry = column.y - r - region_y;
					if (rx >= 0 && ry >= 0 && rx < region_side && ry < region_side)
					{
						seed[static_cast<std::size_t>(ry) * region_side + rx] = static_cast<std::int32_t>(c + 1);
					}
				}
			}
			std::vector<std::uint16_t> distance;
			std::vector<std::int32_t> owner;
			chamfer_owned(seed, distance, owner);
			to_base.assign(grid_cells, static_cast<float>(dist_cap));
			base_owner.assign(grid_cells, 0);
			for (int y = 0; y < grid_side; ++y)
			{
				for (int x = 0; x < grid_side; ++x)
				{
					const std::size_t r = static_cast<std::size_t>(y + max_reach_px) * region_side + x + max_reach_px;
					const std::size_t o = static_cast<std::size_t>(y) * grid_side + x;
					to_base[o] = static_cast<float>(std::min(dist_cap, distance[r] / static_cast<double>(chamfer_straight)));
					base_owner[o] = owner[r];
				}
			}
		}

		// ---- depthGrid: the cover share, blurred, times the level and the drift; the shading surface blurred wide ----
		const double level_px = key.level * look.depth_px;
		// deeper snow widens the bank; its crest stays capped
		const double bank_w = look.bank_width * tile_px * (bank_w_base + bank_w_grow * key.level);
		std::vector<float> bank_shading(to_base.empty() ? 0 : grid_cells, 0.0f);
		const double b = key.level > 0.0 ? std::min(1.0, key.blanket / key.level) : 0.0;
		std::vector<float> share(grid_cells, 0.0f);
		std::vector<float> step_edge(grid_cells, 0.0f);
		std::vector<float> scratch(grid_cells, 0.0f);
		if (level_px > 0.0)
		{
			for (std::size_t o = 0; o < grid_cells; ++o)
			{
				double edge = 0.0;
				share[o] = static_cast<float>(cover_share(shape, o, look, b, request.seed, edge));
				step_edge[o] = static_cast<float>(edge);
			}
		}
		blur_grid(share, scratch, share_blur_radius, share_blur_passes);
		// the step edge only loses its grain speckle: a wider blur would widen it back into a band
		blur_grid(step_edge, scratch, step_edge_blur_radius, share_blur_passes);
		// the risers' share of the slope shading: the surface keeps the drift's relief in full and the share's at step_shade
		const double riser_keep = 1.0 - std::clamp(look.step_shade, 0.0, 1.0);
		std::vector<float> depth(grid_cells, 0.0f);
		std::vector<float> surface(grid_cells, 0.0f);
		double noise = half;
		std::int64_t last_texel = -1;
		for (int y = 0; y < grid_side; ++y)
		{
			for (int x = 0; x < grid_side; ++x)
			{
				const std::size_t o = static_cast<std::size_t>(y) * grid_side + x;
				const double here = share[o];
				if (here <= share_floor || shape.water[o] != 0)
				{
					continue;
				}
				double drift = 1.0;
				if (!key.flat)
				{
					const int wx = shape.grid_x + x;
					const int wy = shape.grid_y + y;
					const int tx = floor_div(wx, key.texel);
					const int ty = floor_div(wy, key.texel);
					const std::int64_t texel = static_cast<std::int64_t>(ty) * texel_row_stride + tx;
					if (texel != last_texel)
					{
						noise = snow_core::drift((tx + half) * key.texel, (ty + half) * key.texel, look.drift_scale,
						                         request.seed);
						last_texel = texel;
					}
					drift = snow_core::drift_factor(noise, look.drift_strength);
				}
				// snow_layer.js clumpHold: on grass, bald ground holds less and a clump's crown a little more. HB-0912: read
				// from the neighbours' holds in the margin (the painter clamps to its chunk's tint rect, which seams)
				const double hold = shape.grass[o] != 0 && !request.hold.empty() ? request.hold[o] : 1.0;
				// the shading surface's slope is the drift's level * share * grad(hold * drift) in full plus
				// level * (hold * drift - riser_keep) * grad(share): the risers at step_shade (snow_layer.js depthGrid)
				surface[o] = static_cast<float>(level_px * here * (hold * drift - riser_keep));
				depth[o] = static_cast<float>(level_px * here * hold * drift);
				if (to_base.empty() || to_base[o] >= bank_w)
				{
					continue;
				}
				// a drift banked against an object's base: deepest at it, easing out over the bank width, a little uneven
				const int wx = shape.grid_x + x;
				const int wy = shape.grid_y + y;
				const double uneven = key.flat ? 0.0
				                               : look.unevenness * (snow_core::value_noise(wx / bank_noise_px, wy / bank_noise_px,
				                                                                           request.seed + bank_salt) - half) * 2.0;
				const double fall = 1.0 - to_base[o] / bank_w;
				const double bank = level_px * look.bank_height * fall * fall * (1.0 + uneven * bank_uneven_share)
				                    * (bank_road_share + (1.0 - bank_road_share) * std::min(1.0, here));
				// the depth counts in full; the shading takes the object's own share
				const std::int32_t owner = base_owner[o];
				const double shade_share = owner > 0 ? request.banks[static_cast<std::size_t>(owner - 1)].shade : 0.0;
				bank_shading[o] = static_cast<float>(bank * shade_share);
				depth[o] += static_cast<float>(bank);
			}
		}
		blur_grid(surface, scratch, surface_blur_radius, surface_blur_passes);
		if (!bank_shading.empty())
		{
			// the bank joins the shading surface after its wide blur (blurring it against the bare floor under the object
			// pulled its crest off the wall); a light blur of its own irons out the distance field's stair steps
			blur_grid(bank_shading, scratch, bank_blur_radius, surface_blur_passes);
			for (std::size_t o = 0; o < grid_cells; ++o)
			{
				surface[o] += bank_shading[o];
			}
		}

		// ---- renderChunk: each px's colour from its depth and slopes ----
		const snow_tint tint = snow_tint_of(look, !key.sun);
		const double theta = key.theta * std::numbers::pi / half_circle_degrees;
		const double light_x = std::cos(theta);
		const double light_y = std::sin(theta);
		const double glint_depth = look.cover_px * glint_depth_covers;
		out.rgba.assign(chunk_pixels * grass_bake::rgba_bytes, 0);
		out.glinty.assign(chunk_pixels, 0);
		for (int y = 0; y < chunk_px; ++y)
		{
			for (int x = 0; x < chunk_px; ++x)
			{
				const std::size_t o = static_cast<std::size_t>(y + grid_margin) * grid_side + x + grid_margin;
				const double h = depth[o];
				if (h <= 0.0)
				{
					continue;
				}
				const std::size_t px = static_cast<std::size_t>(y) * chunk_px + x;
				out.glinty[px] = h >= glint_depth ? 1 : 0;
				const double hx = std::clamp((surface[o + 1] - surface[o - 1]) * slope_half, -slope_max, slope_max);
				const double hy = std::clamp((surface[o + grid_side] - surface[o - grid_side]) * slope_half, -slope_max,
				                             slope_max);
				const int wx = shape.grid_x + x + grid_margin;
				const int wy = shape.grid_y + y + grid_margin;
				// the thin blanket's opacity floor off grass, so a road reads evenly dusted, not speckled
				const double floor_share = shape.grass[o] != 0 ? 0.0 : look.blanket_opacity * snow_core::ease(h / dust_full_px);
				std::uint8_t* rgba = out.rgba.data() + px * grass_bake::rgba_bytes;
				if (shade_px({h, hx, hy, wx, wy, 0.0, floor_share, step_edge[o]}, look, key.flat, tint, light_x, light_y,
				             rgba))
				{
					out.empty = false;
				}
			}
		}
		// what the marks repaint from: the depth, the shading surface and the grass over the chunk and its 1 px ring
		out.depth.assign(kept_cells, 0);
		out.surface.assign(kept_cells, 0);
		out.grass.assign(kept_cells, 0);
		out.edge.assign(kept_cells, 0);
		for (int y = 0; y < kept_side; ++y)
		{
			for (int x = 0; x < kept_side; ++x)
			{
				const std::size_t o = static_cast<std::size_t>(y + grid_margin - 1) * grid_side + x + grid_margin - 1;
				const std::size_t k = static_cast<std::size_t>(y) * kept_side + x;
				out.depth[k] = to_kept(depth[o]);
				// the surface is read only as slopes and may dip below zero (the risers' share): kept biased
				out.surface[k] = to_kept(surface[o] + kept_surface_bias_px);
				out.grass[k] = shape.grass[o];
				out.edge[k] = to_channel(step_edge[o] * channel_max);
			}
		}
		out.milliseconds = std::chrono::duration<double, std::milli>(clock::now() - start).count();
		return out;
	}

	std::uint16_t snow_field::to_kept(double px)
	{
		return static_cast<std::uint16_t>(std::clamp(std::lround(px * kept_depth_scale), 0L, kept_max));
	}

	void snow_field::upload_finished(renderer& target)
	{
		{
			const std::scoped_lock lock(m_finished_mutex);
			for (finished_bake& done : m_finished)
			{
				m_uploads.push_back(std::move(done));
			}
			m_finished.clear();
		}
		int uploads = 0;
		std::size_t next = 0;
		for (; next < m_uploads.size() && uploads < uploads_per_frame; ++next)
		{
			finished_bake& done = m_uploads[next];
			if (done.generation != m_generation.load() || done.version != m_version.load())
			{
				continue; // an earlier map's or params' bake
			}
			m_pending.erase(done.key);
			if (done.skipped)
			{
				continue;
			}
			if (done.failed)
			{
				hb::log::warning("snow: chunk {} shows bare ground: its bake failed", done.key);
			}
			else if (done.milliseconds >= chunk_bake_report_ms)
			{
				hb::log::info("snow: chunk {} took {:.1f} ms to bake on its worker", done.key, done.milliseconds);
			}
			cached_chunk& chunk = m_chunks[done.key];
			chunk.pixels = nullptr;
			chunk.serial = ++m_texture_serial;
			chunk.rgba.clear();
			chunk.depth.clear();
			chunk.surface.clear();
			chunk.grass.clear();
			chunk.edge.clear();
			if (!done.empty)
			{
				// create_texture throws on failure; the chunk then draws bare rather than taking the frame down
				try
				{
					chunk.pixels = target.create_texture(done.rgba.data(), chunk_px, chunk_px);
				}
				catch (const std::exception& error)
				{
					hb::log::warning("snow: chunk {} unavailable: {}", done.key, error.what());
				}
				// kept for the walkers' marks: their repaints and their put-backs, the sinking and the light/deep test
				chunk.rgba = std::move(done.rgba);
				chunk.depth = std::move(done.depth);
				chunk.surface = std::move(done.surface);
				chunk.grass = std::move(done.grass);
				chunk.edge = std::move(done.edge);
			}
			chunk.glinty = std::move(done.glinty);
			chunk.version = done.version;
			chunk.hold_serial = done.hold_serial;
			chunk.bank_signature = done.bank_signature;
			chunk.last_used = m_frame;
			++uploads;
		}
		m_uploads.erase(m_uploads.begin(), m_uploads.begin() + static_cast<std::ptrdiff_t>(next));
	}

	void snow_field::drop_held()
	{
		drop_marks(nullptr); // the textures go with the chunks: nothing to put back
		m_chunks.clear();
		m_uploads.clear();
		const std::scoped_lock lock(m_finished_mutex);
		m_finished.clear();
	}

	void snow_field::evict_unused()
	{
		if (m_chunks.size() <= chunk_cache_limit)
		{
			return;
		}
		std::vector<std::pair<std::uint64_t, int>> by_age;
		by_age.reserve(m_chunks.size());
		for (const auto& [key, chunk] : m_chunks)
		{
			if (chunk.last_used != m_frame)
			{
				by_age.emplace_back(chunk.last_used, key);
			}
		}
		std::ranges::sort(by_age);
		for (const auto& [age, key] : by_age)
		{
			if (m_chunks.size() <= chunk_cache_limit)
			{
				break;
			}
			m_chunks.erase(key);
		}
	}

	bool snow_field::prepare(renderer& target, int origin_x, int origin_y)
	{
		m_visible.clear();
		++m_frame;
		if (!m_loaded || !m_live)
		{
			drop_held();
#ifdef DEF_CLAUDE_TESTING
			note_stats();
#endif
			return false;
		}
		upload_finished(target);
		int width = 0;
		int layer_height = 0;
		target.world_layer_size(width, layer_height);
		const int height = layer_height - renderer::world_overscan_bottom_px;
		if (width <= 0 || height <= 0)
		{
			return false;
		}
		m_origin_x = origin_x;
		m_origin_y = origin_y;
		m_view_width = width;
		m_view_height = height;
		const int first_x = std::max(floor_div(-origin_x, chunk_px), 0);
		const int first_y = std::max(floor_div(-origin_y, chunk_px), 0);
		const int last_x = std::min(floor_div(-origin_x + width - 1, chunk_px), m_chunks_x - 1);
		const int last_y = std::min(floor_div(-origin_y + layer_height - 1, chunk_px), m_chunks_y - 1);
		const int ring_first_x = std::max(first_x - ring_chunks, 0);
		const int ring_first_y = std::max(first_y - ring_chunks, 0);
		const int ring_last_x = std::min(last_x + ring_chunks, m_chunks_x - 1);
		const int ring_last_y = std::min(last_y + ring_chunks, m_chunks_y - 1);
		{
			const std::scoped_lock lock(m_request_mutex);
			m_focus = focus{ring_first_x, ring_first_y, ring_last_x, ring_last_y,
			                static_cast<double>(-origin_x + width / view_centre_divisor) / chunk_px,
			                static_cast<double>(-origin_y + height / view_centre_divisor) / chunk_px};
		}
		const std::uint64_t version = m_version.load();
		for (int cy = ring_first_y; cy <= ring_last_y; ++cy)
		{
			for (int cx = ring_first_x; cx <= ring_last_x; ++cx)
			{
				const int key = cy * m_chunks_x + cx;
				const bool inside = cx >= first_x && cx <= last_x && cy >= first_y && cy <= last_y;
				const auto found = m_chunks.find(key);
				const hold_views holds = holds_round(cx, cy);
				const auto signature = m_bank_signatures.find(key);
				const std::uint64_t banks = signature == m_bank_signatures.end() ? 0 : signature->second;
				if (found == m_chunks.end() || found->second.version != version
				    || holds_moved(holds, found->second.hold_serial) || found->second.bank_signature != banks)
				{
					request_bake(cx, cy, holds); // an older one draws until its re-bake lands
				}
				if (found == m_chunks.end())
				{
					continue;
				}
				found->second.last_used = m_frame;
				if (inside && found->second.pixels != nullptr)
				{
					m_visible.push_back(key);
				}
			}
		}
		evict_unused();
#ifdef DEF_CLAUDE_TESTING
		note_stats();
#endif
		return !m_visible.empty();
	}

	double snow_field::base_depth(double world_x, double world_y) const
	{
		const int x = static_cast<int>(std::floor(world_x));
		const int y = static_cast<int>(std::floor(world_y));
		if (!m_loaded || x < 0 || y < 0 || x >= m_chunks_x * chunk_px || y >= m_chunks_y * chunk_px)
		{
			return 0.0;
		}
		const auto found = m_chunks.find((y / chunk_px) * m_chunks_x + x / chunk_px);
		if (found == m_chunks.end() || found->second.depth.empty())
		{
			return 0.0;
		}
		const std::size_t k = static_cast<std::size_t>(y % chunk_px + 1) * kept_side + x % chunk_px + 1;
		return found->second.depth[k] / kept_depth_scale;
	}

	snow_field::cached_chunk* snow_field::chunk_of_block(int block_x, int block_y)
	{
		const int x = block_x * snow_marks::block_px;
		const int y = block_y * snow_marks::block_px;
		if (x < 0 || y < 0 || x >= m_chunks_x * chunk_px || y >= m_chunks_y * chunk_px)
		{
			return nullptr;
		}
		const auto found = m_chunks.find((y / chunk_px) * m_chunks_x + x / chunk_px);
		if (found == m_chunks.end() || found->second.pixels == nullptr || found->second.depth.empty())
		{
			return nullptr;
		}
		return &found->second;
	}

	void snow_field::drop_marks(renderer* target)
	{
		if (target != nullptr)
		{
			for (const auto& [key, block] : m_marks.blocks())
			{
				cached_chunk* chunk = chunk_of_block(snow_marks::key_x(key), snow_marks::key_y(key));
				if (block.painted && chunk != nullptr && chunk->serial == block.painted_serial)
				{
					restore_block(*target, snow_marks::key_x(key), snow_marks::key_y(key), *chunk);
				}
			}
		}
		m_marks.clear();
	}

	void snow_field::paint_marks(renderer& target, double now)
	{
#ifdef DEF_CLAUDE_TESTING
		const auto started = std::chrono::steady_clock::now();
		m_stats.mark_painted = 0;
#endif
		if (!marks_on())
		{
			if (!m_marks.empty())
			{
				drop_marks(&target); // the flat tier: the bake shows again where marks were
			}
		}
		else
		{
			const int texel = std::clamp(m_params.intensity, 0.0, 1.0) >= disturb_fine_from ? snow_marks::fine_texel_px
			                                                                                : snow_marks::coarse_texel_px;
			if (texel != m_marks.texel_px())
			{
				drop_marks(&target);
			}
			m_marks.configure(texel, m_key.look.refill_s);
			// every repaint and restore counts against mark_paints_per_frame, oldest due first in each queue. The urgent
			// queue (a block not on screen yet, on another texture, or stamped again) takes all but mark_fading_paints;
			// the fading queue (refill steps and restores to the bake) is sure of those, and either takes what the other
			// leaves
			struct due_block
			{
				double due = 0.0;
				std::int64_t key = 0;
				bool restore = false;
			};
			std::vector<due_block> urgent;
			std::vector<due_block> fading;
			auto& blocks = m_marks.blocks();
			for (auto it = blocks.begin(); it != blocks.end();)
			{
				const int bx = snow_marks::key_x(it->first);
				const int by = snow_marks::key_y(it->first);
				snow_marks::live_block& block = it->second;
				cached_chunk* chunk = chunk_of_block(bx, by);
				const bool on_texture = block.painted && chunk != nullptr && chunk->serial == block.painted_serial;
				if (block.until <= now)
				{
					if (!on_texture)
					{
						it = blocks.erase(it); // nothing of it on a texture: nothing to put back
						continue;
					}
					fading.push_back({block.until, it->first, true});
					++it;
					continue;
				}
				++it;
				if (chunk == nullptr)
				{
					block.painted = false; // its texture went with its chunk
					continue;
				}
				const int screen_x = m_origin_x + bx * snow_marks::block_px;
				const int screen_y = m_origin_y + by * snow_marks::block_px;
				if (screen_x >= m_view_width || screen_y >= m_view_height || screen_x + snow_marks::block_px <= 0
				    || screen_y + snow_marks::block_px <= 0)
				{
					continue;
				}
				const std::int64_t key = snow_marks::block_key(bx, by);
				if (!on_texture)
				{
					urgent.push_back({mark_due_now, key, false});
				}
				else if (block.stamped)
				{
					// a walker stamps its block every frame it moves: the repaint keeps to mark_stamp_seconds (the body
					// hides its own feet)
					if (now - block.painted_at >= mark_stamp_seconds)
					{
						urgent.push_back({block.painted_at + mark_stamp_seconds, key, false});
					}
				}
				else if (now - block.painted_at >= mark_refresh_seconds)
				{
					fading.push_back({block.painted_at + mark_refresh_seconds, key, false});
				}
			}
			const auto by_due = [](const due_block& a, const due_block& b) { return a.due < b.due; };
			std::ranges::sort(urgent, by_due);
			std::ranges::sort(fading, by_due);
			const std::size_t fading_sure = std::min(fading.size(), mark_fading_paints);
			const std::size_t urgent_take = std::min(urgent.size(), mark_paints_per_frame - fading_sure);
			const std::size_t fading_take = std::min(fading.size(), mark_paints_per_frame - urgent_take);
			for (std::size_t i = 0; i < urgent_take; ++i)
			{
				const int bx = snow_marks::key_x(urgent[i].key);
				const int by = snow_marks::key_y(urgent[i].key);
				cached_chunk* chunk = chunk_of_block(bx, by);
				snow_marks::live_block& block = blocks.at(urgent[i].key);
				paint_block(target, bx, by, *chunk, now);
				block.stamped = false;
				block.painted = true;
				block.painted_at = now;
				block.painted_serial = chunk->serial;
			}
			for (std::size_t i = 0; i < fading_take; ++i)
			{
				const int bx = snow_marks::key_x(fading[i].key);
				const int by = snow_marks::key_y(fading[i].key);
				cached_chunk* chunk = chunk_of_block(bx, by);
				if (fading[i].restore)
				{
					restore_block(target, bx, by, *chunk);
					blocks.erase(fading[i].key);
					continue;
				}
				snow_marks::live_block& block = blocks.at(fading[i].key);
				paint_block(target, bx, by, *chunk, now);
				block.painted_at = now;
			}
			m_marks.forget_refilled(now);
#ifdef DEF_CLAUDE_TESTING
			m_stats.mark_painted = urgent_take + fading_take;
#endif
		}
#ifdef DEF_CLAUDE_TESTING
		m_stats.mark_blocks = m_marks.blocks().size();
		m_stats.mark_paint_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
#endif
	}

	void snow_field::paint_block(renderer& target, int block_x, int block_y, cached_chunk& chunk, double now)
	{
		constexpr int block = snow_marks::block_px;
		constexpr int window = snow_marks::window_px;
		const snow_look& look = m_key.look;
		const int x0 = block_x * block;
		const int y0 = block_y * block;
		const int local_x = x0 % chunk_px;
		const int local_y = y0 % chunk_px;
		// trail_feather (round 4, user: "it shouldn't have super hard edges like this"): the marks read through a box blur
		m_marks.marks_of(block_x, block_y, now, look.trail_feather * snow_marks::feather_step, m_mark_press, m_mark_ridge);
		const auto window_cells = static_cast<std::size_t>(window) * window;
		m_block_height.assign(window_cells, 0.0f);
		m_block_press.assign(window_cells, 0.0f);
		// the kept grids start one px before the chunk, the window one px before the block: the same offset
		const auto kept_at = [&](int x, int y) { return static_cast<std::size_t>(local_y + y) * kept_side + local_x + x; };
		for (int y = 0; y < window; ++y)
		{
			for (int x = 0; x < window; ++x)
			{
				const std::size_t o = static_cast<std::size_t>(y) * window + x;
				const double d = chunk.depth[kept_at(x, y)] / kept_depth_scale;
				if (d <= 0.0)
				{
					continue;
				}
				const double keep = 1.0 - m_mark_press[o];
				m_block_height[o] = static_cast<float>(d * keep + d * mark_ridge_gain * look.ridge * m_mark_ridge[o] * keep);
				m_block_press[o] = m_mark_press[o];
			}
		}
		const snow_tint tint = snow_tint_of(look, !m_key.sun);
		const double theta = m_key.theta * std::numbers::pi / half_circle_degrees;
		const double light_x = std::cos(theta);
		const double light_y = std::sin(theta);
		m_block_rgba.assign(static_cast<std::size_t>(block) * block * grass_bake::rgba_bytes, 0);
		const auto marked = [&](std::size_t o) { return m_mark_press[o] > mark_floor || m_mark_ridge[o] > mark_floor; };
		for (int y = 0; y < block; ++y)
		{
			for (int x = 0; x < block; ++x)
			{
				const std::size_t o = static_cast<std::size_t>(y + 1) * window + x + 1;
				std::uint8_t* out = m_block_rgba.data() + (static_cast<std::size_t>(y) * block + x) * grass_bake::rgba_bytes;
				if (!marked(o) && !marked(o - 1) && !marked(o + 1) && !marked(o - window) && !marked(o + window))
				{
					// untouched: the bake's own px (the same shading, so the edge of a mark never shows a seam)
					const std::uint8_t* baked =
						chunk.rgba.data() + (static_cast<std::size_t>(local_y + y) * chunk_px + local_x + x) * grass_bake::rgba_bytes;
					std::copy_n(baked, grass_bake::rgba_bytes, out);
					continue;
				}
				// the base slopes from the smoothed surface (as the chunk shades), plus the mark's own (a wall reads)
				const auto kept = [&](const std::vector<std::uint16_t>& grid, int dx, int dy)
				{ return grid[kept_at(x + 1 + dx, y + 1 + dy)] / kept_depth_scale; };
				const double base_x = (kept(chunk.depth, 1, 0) - kept(chunk.depth, -1, 0)) * slope_half;
				const double base_y = (kept(chunk.depth, 0, 1) - kept(chunk.depth, 0, -1)) * slope_half;
				const double hx = std::clamp((kept(chunk.surface, 1, 0) - kept(chunk.surface, -1, 0)) * slope_half, -slope_max, slope_max)
				                  + std::clamp((m_block_height[o + 1] - m_block_height[o - 1]) * slope_half - base_x,
				                               -disturb_slope_max, disturb_slope_max);
				const double hy = std::clamp((kept(chunk.surface, 0, 1) - kept(chunk.surface, 0, -1)) * slope_half, -slope_max, slope_max)
				                  + std::clamp((m_block_height[o + window] - m_block_height[o - window]) * slope_half - base_y,
				                               -disturb_slope_max, disturb_slope_max);
				const double h = m_block_height[o];
				const double press = m_block_press[o];
				// a print on a road still shows: the dust floor lifts with the press
				const double floor_share = chunk.grass[kept_at(x + 1, y + 1)] != 0 || h <= 0.0
				                               ? 0.0
				                               : look.blanket_opacity * snow_core::ease(h / dust_full_px);
				if (h > 0.0)
				{
					const double edge = chunk.edge[kept_at(x + 1, y + 1)] / static_cast<double>(channel_max);
					shade_px({h, hx, hy, x0 + x, y0 + y, press, floor_share * (1.0 - press), edge}, look, false, tint,
					         light_x, light_y, out);
				}
			}
		}
		static_cast<void>(target.update_texture(*chunk.pixels, rect{local_x, local_y, block, block}, m_block_rgba.data(),
		                                        block * grass_bake::rgba_bytes));
	}

	void snow_field::restore_block(renderer& target, int block_x, int block_y, cached_chunk& chunk)
	{
		constexpr int block = snow_marks::block_px;
		const int local_x = (block_x * block) % chunk_px;
		const int local_y = (block_y * block) % chunk_px;
		m_block_rgba.resize(static_cast<std::size_t>(block) * block * grass_bake::rgba_bytes);
		for (int y = 0; y < block; ++y)
		{
			std::copy_n(chunk.rgba.data() + (static_cast<std::size_t>(local_y + y) * chunk_px + local_x) * grass_bake::rgba_bytes,
			            static_cast<std::size_t>(block) * grass_bake::rgba_bytes,
			            m_block_rgba.data() + static_cast<std::size_t>(y) * block * grass_bake::rgba_bytes);
		}
		static_cast<void>(target.update_texture(*chunk.pixels, rect{local_x, local_y, block, block}, m_block_rgba.data(),
		                                        block * grass_bake::rgba_bytes));
	}

#ifdef DEF_CLAUDE_TESTING
	void snow_field::note_stats()
	{
		std::size_t kept_bytes = 0;
		for (const auto& [key, chunk] : m_chunks)
		{
			kept_bytes += chunk.rgba.size() + (chunk.depth.size() + chunk.surface.size()) * sizeof(std::uint16_t)
			              + chunk.grass.size() + chunk.edge.size();
		}
		constexpr std::size_t bytes_per_kib = 1024;
		m_stats.kept_kib = kept_bytes / bytes_per_kib;
		m_stats.chunks = m_visible.size();
		m_stats.cached = m_chunks.size();
		m_stats.pending = m_pending.size();
		m_stats.glints = 0; // draw_glints counts this frame's after
		m_stats.bake_ms_last = m_last_bake_ms.load();
		m_stats.banks = m_banks.size();
		m_stats.level = m_loaded && m_live ? m_key.level : 0.0;
		m_stats.blanket = m_key.blanket;
		m_stats.theta = m_key.theta;
		m_stats.sun = m_key.sun;
		m_stats.texel = m_key.texel;
		m_stats.flat = m_key.flat;
	}
#endif

	void snow_field::draw(renderer& target)
	{
		for (const int key : m_visible)
		{
			const cached_chunk& chunk = m_chunks.at(key);
			const int cx = key % m_chunks_x;
			const int cy = key / m_chunks_x;
			target.draw(*chunk.pixels, rect{0, 0, chunk_px, chunk_px}, m_origin_x + cx * chunk_px,
			            m_origin_y + cy * chunk_px);
		}
		draw_glints(target);
	}

	void snow_field::ensure_glint_art(renderer& target)
	{
		if (m_glint_art_tried)
		{
			return;
		}
		m_glint_art_tried = true;
		const std::array<std::uint8_t, grass_bake::rgba_bytes> white{channel_full, channel_full, channel_full, channel_full};
		constexpr int side = bloom_radius * 2 + 1;
		std::vector<std::uint8_t> disc(static_cast<std::size_t>(side) * side * grass_bake::rgba_bytes, 0);
		for (int y = 0; y < side; ++y)
		{
			for (int x = 0; x < side; ++x)
			{
				// a radial gradient from the disc's centre: 0.9 at it, 0.3 at 35 %, 0 at the rim
				const double t = std::hypot(x + half - (bloom_radius + half), y + half - (bloom_radius + half)) / bloom_radius;
				const double alpha = t <= bloom_mid_offset
				                         ? bloom_inner_alpha + (bloom_mid_alpha - bloom_inner_alpha) * t / bloom_mid_offset
				                     : t < 1.0 ? bloom_mid_alpha * (1.0 - (t - bloom_mid_offset) / (1.0 - bloom_mid_offset))
				                               : 0.0;
				std::uint8_t* px = disc.data() + (static_cast<std::size_t>(y) * side + x) * grass_bake::rgba_bytes;
				px[0] = channel_full;
				px[1] = channel_full;
				px[2] = channel_full;
				px[3] = to_channel(alpha * channel_max);
			}
		}
		// create_texture throws on failure: no glints then (draw_glints reads a null m_dot), never a lost frame
		try
		{
			m_dot = target.create_texture(white.data(), 1, 1);
			m_bloom = target.create_texture(disc.data(), side, side);
		}
		catch (const std::exception& error)
		{
			m_dot = nullptr;
			m_bloom = nullptr;
			hb::log::warning("snow: glint art unavailable, no glints: {}", error.what());
		}
	}

	void snow_field::draw_glints(renderer& target)
	{
#ifdef DEF_CLAUDE_TESTING
		m_stats.glints = 0;
#endif
		const snow_look& look = m_key.look;
		if (!m_live || look.glint <= 0.0 || m_visible.empty())
		{
			return;
		}
		ensure_glint_art(target);
		if (m_dot == nullptr)
		{
			return;
		}
		const double intensity = std::clamp(m_params.intensity, 0.0, 1.0);
		const double cell = glint_cell_px / std::sqrt(std::max(glint_density_floor, look.glint_density))
		                    * (glint_sparse_scale + (1.0 - glint_sparse_scale) * intensity);
		const int cs = std::max(glint_cell_min, static_cast<int>(js_round(cell)));
		const std::array<std::uint8_t, 3>& colour = m_params.sun ? sun_glint : moon_glint;
		const double strength = look.glint * (m_params.sun ? 1.0 : moon_glint_strength);
		// the clip in world px (snow_layer.js clip): target px p shows world px p - origin
		const int clip_x = -m_origin_x;
		const int clip_y = -m_origin_y;
		const double cam_x = clip_x + m_view_width / 2.0;
		const double cam_y = clip_y + m_view_height / 2.0;
		const double turn = m_params.theta * std::numbers::pi / half_circle_degrees * glint_light_turn;
		const bool cross = intensity >= glint_cross_from;
		const bool bloom = intensity >= glint_bloom_from && look.bloom > 0.0 && !m_key.flat && m_bloom != nullptr;
		const std::int64_t salt = static_cast<std::int64_t>(cs) * glint_cell_salt;
		const rect dot_source{0, 0, 1, 1};
		const rect bloom_source{0, 0, bloom_radius * 2 + 1, bloom_radius * 2 + 1};
		for (int gy = floor_div(clip_y, cs); gy * cs < clip_y + m_view_height; ++gy)
		{
			for (int gx = floor_div(clip_x, cs); gx * cs < clip_x + m_view_width; ++gx)
			{
				const auto x = static_cast<int>(std::floor(gx * cs + grass_bake::hash(gx, gy, salt + 1) * cs));
				const auto y = static_cast<int>(std::floor(gy * cs + grass_bake::hash(gx, gy, salt + 2) * cs));
				if (x < clip_x || y < clip_y || x >= clip_x + m_view_width || y >= clip_y + m_view_height)
				{
					continue;
				}
				const double facet = grass_bake::hash(gx, gy, salt + 3) * std::numbers::pi * 2.0;
				const double tilt = grass_bake::hash(gx, gy, salt + 4);
				const double cosv = std::cos(facet + turn + (x - cam_x) * glint_view_x + (y - cam_y) * glint_view_y);
				if (cosv <= 0.0)
				{
					continue;
				}
				const double brightness = std::pow(cosv, glint_sharpness) * strength * (half + half * tilt);
				// the painter's sun shaft boost is not drawn here: brightness stands as outside no shaft
				if (brightness < glint_min || x < 0 || y < 0)
				{
					continue;
				}
				const int glint_chunk_x = x / chunk_px;
				const int glint_chunk_y = y / chunk_px;
				if (glint_chunk_x >= m_chunks_x || glint_chunk_y >= m_chunks_y)
				{
					continue; // off the map's chunks: the key would wrap into the next row
				}
				const auto found = m_chunks.find(glint_chunk_y * m_chunks_x + glint_chunk_x);
				if (found == m_chunks.end() || found->second.glinty.empty()
				    || found->second.glinty[static_cast<std::size_t>(y % chunk_px) * chunk_px + x % chunk_px] == 0)
				{
					continue;
				}
				const double alpha = std::min(1.0, brightness);
				const int sx = x + m_origin_x;
				const int sy = y + m_origin_y;
				target.draw_tinted_additive(*m_dot, dot_source, sx, sy,
				                            color{colour[0], colour[1], colour[2], to_channel(alpha * channel_max)});
				if (cross && brightness > glint_cross_min)
				{
					const color arm{colour[0], colour[1], colour[2], to_channel(alpha * glint_cross_alpha * channel_max)};
					target.draw_tinted_additive(*m_dot, dot_source, sx - 1, sy, arm);
					target.draw_tinted_additive(*m_dot, dot_source, sx + 1, sy, arm);
					target.draw_tinted_additive(*m_dot, dot_source, sx, sy - 1, arm);
					target.draw_tinted_additive(*m_dot, dot_source, sx, sy + 1, arm);
				}
				if (bloom && brightness > bloom_min)
				{
					const double glow = std::min(1.0, look.bloom * brightness * bloom_alpha);
					target.draw_tinted_additive(*m_bloom, bloom_source, sx - bloom_radius, sy - bloom_radius,
					                            color{channel_full, channel_full, channel_full, to_channel(glow * channel_max)});
				}
#ifdef DEF_CLAUDE_TESTING
				++m_stats.glints;
#endif
			}
		}
	}
}
