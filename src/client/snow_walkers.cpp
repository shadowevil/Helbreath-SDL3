#include "snow_walkers.h"

#include "snow_core.h"
#include "snow_field.h"
#include "snow_look.h"

#include "shared/game/animation.h" // direction_count
#include "shared/util/log.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>

// The walkers' marks and sinking (HB-0905). Members declared in snow_walkers.h.

namespace hb::client
{
	namespace
	{
		constexpr double half = 0.5;
		constexpr std::size_t hash_mix = 0x9E3779B97F4A7C15ULL;
		constexpr int hash_shift_left = 6;
		constexpr int hash_shift_right = 2;
		constexpr double channel_max = 255.0;

		[[nodiscard]] double js_round(double value)
		{
			return std::floor(value + half);
		}

		// app.js boxBlur1: a separable box blur of radius r over a w x h grid, zero past its edges
		void box_blur(std::vector<float>& grid, int w, int h, int r)
		{
			std::vector<float> tmp(grid.size(), 0.0f);
			const float k = 1.0f / static_cast<float>(2 * r + 1);
			for (int y = 0; y < h; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					float sum = 0.0f;
					for (int d = -r; d <= r; ++d)
					{
						const int xx = x + d;
						if (xx >= 0 && xx < w)
						{
							sum += grid[static_cast<std::size_t>(y) * w + xx];
						}
					}
					tmp[static_cast<std::size_t>(y) * w + x] = sum * k;
				}
			}
			for (int y = 0; y < h; ++y)
			{
				for (int x = 0; x < w; ++x)
				{
					float sum = 0.0f;
					for (int d = -r; d <= r; ++d)
					{
						const int yy = y + d;
						if (yy >= 0 && yy < h)
						{
							sum += tmp[static_cast<std::size_t>(yy) * w + x];
						}
					}
					grid[static_cast<std::size_t>(y) * w + x] = sum * k;
				}
			}
		}

		[[nodiscard]] bool rounds(double d1_x, double d1_y, double d2_x, double d2_y, double straight, double reversal)
		{
			const double dot = d1_x * d2_x + d1_y * d2_y;
			return dot < straight && dot > reversal;
		}
	}

	std::size_t snow_walkers::layers_hash::operator()(const std::vector<leg_layer>& layers) const
	{
		std::size_t seed = layers.size();
		const auto mix = [&seed](std::size_t value)
		{ seed ^= value + hash_mix + (seed << hash_shift_left) + (seed >> hash_shift_right); };
		for (const leg_layer& layer : layers)
		{
			mix(std::hash<const void*>{}(layer.caster));
			mix(layer.sheet);
			mix(layer.frame);
		}
		return seed;
	}

	void snow_walkers::begin_frame(snow_field& field, const snow_look& look, double now, bool on, bool thin_prints,
	                               bool night)
	{
		m_field = &field;
		m_look = &look;
		m_now = now;
		m_on = on;
		m_thin_prints = thin_prints;
		const snow_tint tint = snow_tint_of(look, night);
		const auto channel = [](double value)
		{ return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, static_cast<long>(channel_max))); };
		m_fringe_tint = color{channel(tint.snow[0]), channel(tint.snow[1]), channel(tint.snow[2]),
		                      channel(fringe_alpha * channel_max)};
		// the shade subtracts what lit snow has over shaded snow: the snow takes the shadow tint and the legs darken
		// too, where a blend toward the tint would lighten dark legs
		m_shade_tint = color{channel(tint.snow[0] - tint.shadow[0]), channel(tint.snow[1] - tint.shadow[1]),
		                     channel(tint.snow[2] - tint.shadow[2]), channel(contact_shade_alpha * channel_max)};
		// the casters let go of their shapes (a pivot reload): every pointer the cache keys on may be stale
		if (shadow_caster::contact_generation() != m_contact_generation || m_shapes.size() > shape_cache_limit)
		{
			m_shapes.clear();
			m_contact_generation = shadow_caster::contact_generation();
		}
		for (auto& [id, state] : m_walkers)
		{
			state.seen = false;
		}
	}

	void snow_walkers::end_frame()
	{
		std::erase_if(m_walkers, [](const auto& entry) { return !entry.second.seen; });
	}

	void snow_walkers::clear()
	{
		m_walkers.clear();
	}

	int snow_walkers::sink_of(std::uint32_t id, int& fringe_half) const
	{
		const auto found = m_walkers.find(id);
		if (found == m_walkers.end())
		{
			fringe_half = 0;
			return 0;
		}
		fringe_half = found->second.fringe_half;
		return found->second.sink;
	}

	double snow_walkers::units_at(double x, double y) const
	{
		return m_field->base_depth(x, y) / m_look->depth_px;
	}

	const snow_leg_shape* snow_walkers::shape_of(std::span<const leg_layer> layers)
	{
		if (layers.empty())
		{
			return nullptr;
		}
		m_key.assign(layers.begin(), layers.end());
		const auto found = m_shapes.find(m_key);
		if (found != m_shapes.end())
		{
			return found->second.get();
		}
		snow_leg_shape built = build_shape(layers);
		auto held = built.width > 0 ? std::make_unique<snow_leg_shape>(std::move(built)) : nullptr;
		const snow_leg_shape* shape = held.get();
		m_shapes.emplace(m_key, std::move(held));
		return shape;
	}

	snow_leg_shape snow_walkers::build_shape(std::span<const leg_layer> layers)
	{
		// the layers' union in anchor space (the feet at 0, 0)
		int box_left = std::numeric_limits<int>::max();
		int box_top = std::numeric_limits<int>::max();
		int box_right = std::numeric_limits<int>::min();
		int box_bottom = std::numeric_limits<int>::min();
		for (const leg_layer& layer : layers)
		{
			const hb::shared::sprite_sheet::sprite_frame* frame = layer.caster->frame_at(layer.sheet, layer.frame);
			if (frame == nullptr || frame->width <= 0 || frame->height <= 0)
			{
				continue;
			}
			box_left = std::min(box_left, static_cast<int>(frame->pivot_x));
			box_top = std::min(box_top, static_cast<int>(frame->pivot_y));
			box_right = std::max(box_right, frame->pivot_x + frame->width - 1);
			box_bottom = std::max(box_bottom, frame->pivot_y + frame->height - 1);
		}
		snow_leg_shape shape;
		if (box_right < box_left)
		{
			return shape;
		}
		const int box_w = box_right - box_left + 1;
		const int box_h = box_bottom - box_top + 1;
		std::vector<std::uint8_t> solid(static_cast<std::size_t>(box_w) * box_h, 0);
		for (const leg_layer& layer : layers)
		{
			const hb::shared::sprite_sheet::sprite_frame* frame = layer.caster->frame_at(layer.sheet, layer.frame);
			if (frame == nullptr || frame->width <= 0 || frame->height <= 0)
			{
				continue;
			}
			for (int fy = 0; fy < frame->height; ++fy)
			{
				for (int fx = 0; fx < frame->width; ++fx)
				{
					if (layer.caster->alpha_at(layer.sheet, layer.frame, fx, fy) >= leg_alpha)
					{
						const int bx = frame->pivot_x + fx - box_left;
						const int by = frame->pivot_y + fy - box_top;
						solid[static_cast<std::size_t>(by) * box_w + bx] = 1;
					}
				}
			}
		}
		const auto at = [&](int x, int y) { return solid[static_cast<std::size_t>(y - box_top) * box_w + (x - box_left)] != 0; };
		int top = std::numeric_limits<int>::max();
		int bottom = std::numeric_limits<int>::min();
		for (int y = box_top; y <= box_bottom; ++y)
		{
			for (int x = box_left; x <= box_right; ++x)
			{
				if (at(x, y))
				{
					top = std::min(top, y);
					bottom = std::max(bottom, y);
					break;
				}
			}
		}
		if (bottom < top)
		{
			return shape;
		}
		// the leg band: the bottom leg_share of the sprite above its feet line
		const int band = std::max(min_leg_band_px, static_cast<int>(js_round(leg_share * (std::min(bottom, 0) - top))));
		const int y0 = bottom - band;
		int xmin = std::numeric_limits<int>::max();
		int xmax = std::numeric_limits<int>::min();
		for (int y = std::max(y0, box_top); y <= bottom; ++y)
		{
			for (int x = box_left; x <= box_right; ++x)
			{
				if (at(x, y))
				{
					xmin = std::min(xmin, x);
					xmax = std::max(xmax, x);
				}
			}
		}
		// the ground grid: band columns, band rows squashed round the feet line
		const int gy0 = static_cast<int>(std::floor(y0 * ground_squash)) - shape_pad_px;
		const int gy1 = static_cast<int>(std::ceil(bottom * ground_squash)) + shape_pad_px;
		const int w = xmax - xmin + 1 + 2 * shape_pad_px;
		const int h = gy1 - gy0 + 1;
		std::vector<float> cover(static_cast<std::size_t>(w) * h, 0.0f);
		double contact_sum_x = 0.0;
		double contact_sum_y = 0.0;
		int contact_count = 0;
		int contact_min = std::numeric_limits<int>::max();
		int contact_max = std::numeric_limits<int>::min();
		for (int y = std::max(y0, box_top); y <= bottom; ++y)
		{
			for (int x = xmin; x <= xmax; ++x)
			{
				if (!at(x, y))
				{
					continue;
				}
				const int gx = x - xmin + shape_pad_px;
				const int gy = static_cast<int>(js_round(y * ground_squash)) - gy0;
				cover[static_cast<std::size_t>(gy) * w + gx] = 1.0f;
				if (y > bottom - contact_rows)
				{
					contact_sum_x += x;
					contact_sum_y += y;
					++contact_count;
					contact_min = std::min(contact_min, x);
					contact_max = std::max(contact_max, x);
				}
			}
		}
		std::vector<float> press = cover;
		std::vector<float> wide = cover;
		box_blur(press, w, h, press_soft_px);
		box_blur(wide, w, h, ridge_reach_px);
		std::vector<float> ridge(cover.size(), 0.0f);
		for (std::size_t i = 0; i < cover.size(); ++i)
		{
			press[i] = static_cast<float>(snow_core::ease(press[i] * press_gain));
			ridge[i] = static_cast<float>(std::clamp((wide[i] - press[i] * ridge_press_share) * ridge_gain, 0.0, 1.0)
			                              * (1.0 - press[i]));
		}
		shape.left = xmin - shape_pad_px;
		shape.top = gy0;
		shape.width = w;
		shape.height = h;
		shape.press = std::move(press);
		shape.ridge = std::move(ridge);
		shape.band = band;
		if (contact_count > 0)
		{
			shape.has_contact = true;
			shape.contact_x = contact_sum_x / contact_count;
			shape.contact_y = contact_sum_y / contact_count * ground_squash;
			shape.contact_width = std::max(1, contact_max - contact_min + 1);
		}
		return shape;
	}

	void snow_walkers::walk(std::uint32_t id, const hb::shared::game::entity& subject, bool creature, double x,
	                        double y, std::span<const leg_layer> layers)
	{
		walker& state = m_walkers[id];
		state.seen = true;
		const snow_leg_shape* shape = m_on ? shape_of(layers) : nullptr;
		// sinking by the body's own leg band: the local snow over a player's band, scaled to this sprite's, never past it
		state.sink = 0;
		state.fringe_half = 0;
		if (m_on)
		{
			const int band = shape != nullptr ? shape->band : static_cast<int>(player_leg_band_px);
			const double share = m_field->base_depth(js_round(x), js_round(y)) * m_look->sink / player_leg_band_px;
			state.sink = static_cast<int>(js_round(std::min(1.0, share) * band));
			state.fringe_half = shape != nullptr && shape->has_contact
			                        ? std::max(min_fringe_half_px, static_cast<int>(js_round(shape->width * half)) - shape_pad_px)
			                        : default_fringe_half_px;
		}
		if (!state.placed || !m_on || std::hypot(x - state.trail_x, y - state.trail_y) > jump_px)
		{
			// first sight, a warp or a snap-back: start over here, pressing nothing on the way
			state.trail_x = x;
			state.trail_y = y;
			state.placed = true;
			state.has_direction = false;
			state.in_segment = false;
			state.stepped = false;
			return;
		}
		track_segment(state, subject, shape);
		if (subject.is_moving() || subject.is_sliding())
		{
			state.moved_at = m_now;
		}
		// a footfall frame: the action's step changed onto one where a foot is planted
		const std::size_t step = subject.animation_step();
		if (!state.stepped || step != state.last_step)
		{
			// a creature's sheet holds its directions one after another: the cycle's length is a direction's share
			const std::size_t frames = layers.empty() ? 0
			                                          : layers.front().caster->frame_count(layers.front().sheet)
			                                                / hb::shared::game::direction_count;
			const bool falls = creature ? (step == 0 || step == frames / creature_footfall_divisor)
			                            : (step == player_footfall_a || step == player_footfall_b);
			if (state.stepped && falls && subject.is_moving() && shape != nullptr)
			{
				footfall(state, subject, x, y, *shape);
			}
			state.last_step = step;
			state.stepped = true;
		}
		if (shape != nullptr && subject.is_moving() && (x != state.trail_x || y != state.trail_y))
		{
			press_path(state.trail_x, state.trail_y, x, y, *shape);
		}
		state.trail_x = x;
		state.trail_y = y;
	}

	void snow_walkers::track_segment(walker& state, const hb::shared::game::entity& subject,
	                                 const snow_leg_shape* shape)
	{
		if (!subject.is_sliding())
		{
			state.in_segment = false;
			return;
		}
		const double from_x = subject.slide_from_x() * tile_px + tile_centre_px;
		const double from_y = subject.slide_from_y() * tile_px + tile_centre_px;
		const int to_x = subject.tile_x();
		const int to_y = subject.tile_y();
		if (state.in_segment && state.segment_to_x == to_x && state.segment_to_y == to_y
		    && state.segment_from_x == from_x && state.segment_from_y == from_y)
		{
			return;
		}
		// a new step: the client learns its direction only now, so the bend is pressed through the corner it starts from
		const double dx = to_x * tile_px + tile_centre_px - from_x;
		const double dy = to_y * tile_px + tile_centre_px - from_y;
		const double length = std::hypot(dx, dy);
		if (length <= 0.0)
		{
			return;
		}
		const double d2_x = dx / length;
		const double d2_y = dy / length;
		if (state.has_direction && shape != nullptr && subject.is_moving()
		    && m_now - state.moved_at <= turn_continuity_seconds
		    && rounds(state.direction_x, state.direction_y, d2_x, d2_y, straight_dot, reversal_dot)
		    && units_at(from_x, from_y) >= m_look->threshold)
		{
			const double radius = std::min({turn_radius_px, state.segment_length * half, length * half});
			press_bend(from_x, from_y, state.direction_x, state.direction_y, d2_x, d2_y, radius, *shape);
		}
		state.segment_from_x = from_x;
		state.segment_from_y = from_y;
		state.segment_to_x = to_x;
		state.segment_to_y = to_y;
		state.in_segment = true;
		state.direction_x = d2_x;
		state.direction_y = d2_y;
		state.segment_length = length;
		state.has_direction = true;
	}

	void snow_walkers::press_bend(double corner_x, double corner_y, double d1_x, double d1_y, double d2_x, double d2_y,
	                              double radius, const snow_leg_shape& shape)
	{
		// app.js bend: the quadratic from (c - d1 R) through the control point c to (c + d2 R)
		const double ax = corner_x - d1_x * radius;
		const double ay = corner_y - d1_y * radius;
		const double bx = corner_x + d2_x * radius;
		const double by = corner_y + d2_y * radius;
		const int steps = std::max(1, static_cast<int>(std::ceil(bend_span_radii * radius / stamp_step_px)));
		const double depth = m_look->trail_depth;
		for (int i = 0; i <= steps; ++i)
		{
			const double t = static_cast<double>(i) / steps;
			const double u = 1.0 - t;
			const double px = u * u * ax + bezier_middle_weight * u * t * corner_x + t * t * bx;
			const double py = u * u * ay + bezier_middle_weight * u * t * corner_y + t * t * by;
			m_field->marks().stamp_shape(px, py, shape, depth, m_now);
		}
	}

	void snow_walkers::footfall(walker& state, const hb::shared::game::entity& subject, double x, double y,
	                            const snow_leg_shape& shape)
	{
		// light snow: every print; inside a trail they still show while the snow is shallow enough to keep their shape
		if (!shape.has_contact)
		{
			return;
		}
		const double units = units_at(x, y);
		const double threshold = m_look->threshold;
		if (units <= 0.0 || units >= threshold * deep_print_share)
		{
			return;
		}
		++state.prints;
		if (m_thin_prints && state.prints % thin_print_every != 0)
		{
			return;
		}
		// facing the step under way (app.js travel), straight down the screen at rest
		double dir_x = 0.0;
		double dir_y = 1.0;
		if (subject.is_sliding() && state.has_direction)
		{
			dir_x = state.direction_x;
			dir_y = state.direction_y;
		}
		const double half_width = std::max(1.0, std::min(foot_max_half_px, shape.contact_width * half));
		m_field->marks().stamp_foot(x + shape.contact_x, y + shape.contact_y, dir_x, dir_y, m_now, units >= threshold,
		                            half_width * foot_length_per_half, half_width);
	}

	void snow_walkers::press_path(double from_x, double from_y, double to_x, double to_y, const snow_leg_shape& shape)
	{
		// deep snow: the leg shape pressed along the path since the last frame, at least every stamp_step_px
		if (units_at(to_x, to_y) < m_look->threshold)
		{
			return;
		}
		const double distance = std::hypot(to_x - from_x, to_y - from_y);
		const int steps = std::max(1, static_cast<int>(std::ceil(distance / stamp_step_px)));
		const double depth = m_look->trail_depth;
		for (int i = 1; i <= steps; ++i)
		{
			const double t = static_cast<double>(i) / steps;
			m_field->marks().stamp_shape(from_x + (to_x - from_x) * t, from_y + (to_y - from_y) * t, shape, depth, m_now);
		}
	}

	const texture* snow_walkers::fringe_art(renderer& target, int fringe_half)
	{
		fringe_half = std::clamp(fringe_half, min_fringe_half_px, max_fringe_half_px);
		const auto found = m_fringes.find(fringe_half);
		if (found != m_fringes.end())
		{
			return found->second.get();
		}
		// app.js drawBody: a filled ellipse, half wide and min(FRINGE_H, half / 2) tall, its edge anti-aliased
		const double rx = fringe_half;
		const double ry = std::min(static_cast<double>(fringe_height_px), rx * half);
		const int w = fringe_half * 2 + 2;
		const int h = static_cast<int>(std::ceil(ry)) * 2 + 2;
		const double cx = w * half;
		const double cy = h * half;
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * rgba_bytes_per_pixel, 0);
		constexpr double sample_count = static_cast<double>(fringe_samples * fringe_samples);
		for (int y = 0; y < h; ++y)
		{
			for (int x = 0; x < w; ++x)
			{
				int inside = 0;
				for (int sy = 0; sy < fringe_samples; ++sy)
				{
					for (int sx = 0; sx < fringe_samples; ++sx)
					{
						const double px = x + (sx + half) / fringe_samples - cx;
						const double py = y + (sy + half) / fringe_samples - cy;
						if ((px * px) / (rx * rx) + (py * py) / (ry * ry) <= 1.0)
						{
							++inside;
						}
					}
				}
				std::uint8_t* px = pixels.data() + (static_cast<std::size_t>(y) * w + x) * rgba_bytes_per_pixel;
				px[0] = static_cast<std::uint8_t>(channel_max);
				px[1] = static_cast<std::uint8_t>(channel_max);
				px[2] = static_cast<std::uint8_t>(channel_max);
				px[3] = static_cast<std::uint8_t>(std::lround(inside / sample_count * channel_max));
			}
		}
		std::unique_ptr<texture> made = make_art(target, pixels, w, h);
		const texture* art = made.get();
		m_fringes.emplace(fringe_half, std::move(made));
		return art;
	}

	std::unique_ptr<texture> snow_walkers::make_art(renderer& target, const std::vector<std::uint8_t>& pixels, int w,
	                                                int h)
	{
		try
		{
			return target.create_texture(pixels.data(), w, h);
		}
		catch (const std::exception& error)
		{
			hb::log::warning("snow: the sinking art is unavailable: {}", error.what());
		}
		return nullptr;
	}

	const texture* snow_walkers::shade_art(renderer& target, int fringe_half)
	{
		fringe_half = std::clamp(fringe_half, min_fringe_half_px, max_fringe_half_px);
		const auto found = m_shades.find(fringe_half);
		if (found != m_shades.end())
		{
			return found->second.get();
		}
		// white, its alpha the shade's falloff: eased off up the body and down into the snow from the line (row
		// contact_shade_rise_px), and rounded off toward both ends
		const int half_w = fringe_half + contact_shade_margin_px;
		const int w = half_w * 2;
		const int h = contact_shade_rise_px + contact_shade_fall_px;
		std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * rgba_bytes_per_pixel, 0);
		for (int y = 0; y < h; ++y)
		{
			const double centre_y = y + half;
			const double off = centre_y - contact_shade_rise_px;
			const double reach = off < 0.0 ? contact_shade_rise_px : contact_shade_fall_px;
			const double vertical = std::max(0.0, 1.0 - std::abs(off) / reach);
			for (int x = 0; x < w; ++x)
			{
				const double across = (x + half - half_w) / half_w;
				const double horizontal = std::max(0.0, 1.0 - across * across);
				const double a = snow_core::ease(vertical) * horizontal;
				std::uint8_t* px = pixels.data() + (static_cast<std::size_t>(y) * w + x) * rgba_bytes_per_pixel;
				px[0] = static_cast<std::uint8_t>(channel_max);
				px[1] = static_cast<std::uint8_t>(channel_max);
				px[2] = static_cast<std::uint8_t>(channel_max);
				px[3] = static_cast<std::uint8_t>(std::lround(a * channel_max));
			}
		}
		std::unique_ptr<texture> made = make_art(target, pixels, w, h);
		const texture* art = made.get();
		m_shades.emplace(fringe_half, std::move(made));
		return art;
	}

	void snow_walkers::draw_fringe(renderer& target, int x, int y, int fringe_half)
	{
		const texture* art = fringe_art(target, fringe_half);
		if (art == nullptr)
		{
			return;
		}
		const int clamped = std::clamp(fringe_half, min_fringe_half_px, max_fringe_half_px);
		const double ry = std::min(static_cast<double>(fringe_height_px), clamped * half);
		const int w = clamped * 2 + 2;
		const int h = static_cast<int>(std::ceil(ry)) * 2 + 2;
		target.draw_tinted(*art, rect{0, 0, w, h}, x - w / 2, y - h / 2, m_fringe_tint);
		// the contact shade over the lip and the legs just above it
		const texture* shade = shade_art(target, fringe_half);
		if (shade == nullptr)
		{
			return;
		}
		const int shade_w = (clamped + contact_shade_margin_px) * 2;
		target.draw_tinted_subtractive(*shade, rect{0, 0, shade_w, contact_shade_rise_px + contact_shade_fall_px}, x - shade_w / 2,
		                   y - contact_shade_rise_px, m_shade_tint);
	}
}
