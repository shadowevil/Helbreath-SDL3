#include "static_electricity.h"

#include <algorithm>
#include <cmath>

namespace hb::client
{
	void static_electricity::lap([[maybe_unused]] cost_bucket bucket)
	{
#ifdef DEF_CLAUDE_TESTING
		const auto now = std::chrono::steady_clock::now();
		const auto spent =
			static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now - m_lap_start).count());
		m_lap_start = now;
		switch (bucket)
		{
		case cost_bucket::rolls:
			m_cost.rolls_ns += spent;
			break;
		case cost_bucket::build:
			m_cost.build_ns += spent;
			break;
		case cost_bucket::depth:
			m_cost.depth_ns += spent;
			break;
		case cost_bucket::quads:
			m_cost.quads_ns += spent;
			break;
		}
#endif
	}

	static_words::result_type static_words::operator()()
	{
		if (m_cache != nullptr && m_next < m_cache->size())
		{
			return (*m_cache)[m_next++];
		}
		if (!m_live.has_value())
		{
			// seeded only now, and wound on past the words already replayed: the stream continues unbroken
			m_live.emplace(m_seed);
			m_live->discard(m_next);
		}
		const result_type word = (*m_live)();
		if (m_cache != nullptr)
		{
			m_cache->push_back(word);
		}
		++m_next;
		return word;
	}

	double static_electricity::unit(static_words& rng)
	{
		return std::uniform_real_distribution<double>(0.0, 1.0)(rng);
	}

	double static_electricity::signed_unit(static_words& rng)
	{
		return unit(rng) * 2.0 - 1.0;
	}

	bolt_style static_electricity::style_of(const static_spec& spec, const static_palette& palette)
	{
		bolt_style style;
		style.core_width = spec.core_width;
		style.glow_width = spec.glow_width;
		style.core = palette.core;
		style.glow = palette.glow;
		style.hot = spec.hot;
		style.hot_mix = spec.hot_mix;
		style.hot_width_gain = no_width_gain;
		style.leader_alpha = fully_lit;
		return style;
	}

	static_roots static_roots::over_body(const static_spec& spec, world_point foot, double body_height)
	{
		constexpr double half_extent = 0.5;
		static_roots roots;
		roots.shape = static_root_shape::ellipse;
		roots.scale = body_height;
		roots.centre = world_point{foot.x, foot.y - body_height * spec.root_center};
		roots.radius_x = body_height * spec.root_width * half_extent;
		roots.radius_y = body_height * spec.root_height * half_extent;
		return roots;
	}

	static_roots static_roots::along(world_point from, world_point to, double scale, const static_depth* depth)
	{
		static_roots roots;
		roots.shape = static_root_shape::segment;
		roots.scale = scale;
		roots.from = from;
		roots.to = to;
		roots.depth = depth;
		return roots;
	}

	double static_electricity::front_share(double past_front, double width)
	{
		if (width <= 0.0)
		{
			return past_front > 0.0 ? 1.0 : 0.0;
		}
		return std::clamp(past_front / width, 0.0, 1.0);
	}

	double static_electricity::swept_share(const static_roots& roots, double along)
	{
		const double grown = roots.growing ? front_share(roots.grow_front - along, roots.grow_width) : 1.0;
		const double kept = roots.sweeping ? front_share(along - roots.sweep_front, roots.sweep_width) : 1.0;
		return grown * kept;
	}

	double static_electricity::clipped_length(const static_roots& roots, world_point root, double heading,
	                                          double length)
	{
		if (roots.shape != static_root_shape::segment || length <= 0.0)
		{
			return length;
		}
		const double dx = roots.to.x - roots.from.x;
		const double dy = roots.to.y - roots.from.y;
		const double span = std::sqrt(dx * dx + dy * dy);
		if (span <= 0.0)
		{
			return 0.0;
		}
		// never longer than the way to the target itself, so a spark aimed at it stops on it
		const double to_target = std::hypot(roots.to.x - root.x, roots.to.y - root.y);
		const double reach = std::min(length, to_target);
		// and never past the target's end of the segment, or behind its start, measured ALONG it
		const double at = std::clamp(((root.x - roots.from.x) * dx + (root.y - roots.from.y) * dy) / span, 0.0, span);
		const double advance = (std::cos(heading) * dx + std::sin(heading) * dy) / span * reach;
		if (at + advance > span)
		{
			return reach * (span - at) / advance;
		}
		if (at + advance < 0.0)
		{
			return reach * at / -advance;
		}
		return reach;
	}

	bool static_electricity::place_root(const static_spec& spec, const static_roots& roots, static_words& rng,
	                                    world_point& root, double& heading, double& along)
	{
		if (roots.shape == static_root_shape::ellipse)
		{
			// rooted uniformly over the ellipse's AREA - the square root keeps roots from bunching at its centre
			const double root_angle = unit(rng) * two_pi;
			const double root_distance = std::sqrt(unit(rng));
			root = world_point{roots.centre.x + std::cos(root_angle) * roots.radius_x * root_distance,
			                   roots.centre.y + std::sin(root_angle) * roots.radius_y * root_distance};
			// OUTWARD: along the root's own angle off the centre, strayed by part of the fork angle
			heading = root_angle + signed_unit(rng) * spec.branch_angle_radians * arc_angle_share;
			along = 0.0;
			return true;
		}
		// seeded from `lead` behind the start to the end (density growing as t^bias toward the impact), then slid on
		// by `pull`: a root not yet onto the segment, or carried past its end into the target, is not drawn
		const double lead = std::max(0.0, roots.lead);
		const double seeded = std::pow(unit(rng), 1.0 / (1.0 + std::max(0.0, roots.impact_bias)));
		along = -lead + (1.0 + lead) * seeded + std::max(0.0, roots.pull);
		if (along < 0.0 || along > 1.0)
		{
			return false;
		}
		const double dx = roots.to.x - roots.from.x;
		const double dy = roots.to.y - roots.from.y;
		const double length = std::sqrt(dx * dx + dy * dy);
		const double normal_x = length > 0.0 ? -dy / length : 0.0;
		const double normal_y = length > 0.0 ? dx / length : 0.0;
		// the field narrows to nothing over the last `taper` before `to` (smoothstepped), so it closes on the target
		const double narrowing =
			roots.taper > 0.0 ? std::clamp((1.0 - along) / roots.taper, 0.0, 1.0) : 1.0;
		const double taper_scale = narrowing * narrowing * (smoothstep_square - smoothstep_cube * narrowing);
		const double stray = signed_unit(rng) * std::max(0.0, roots.spread) * taper_scale;
		root = world_point{roots.from.x + dx * along + normal_x * stray, roots.from.y + dy * along + normal_y * stray};
		// AT the target from wherever it sits, strayed a little like a body arc, so the sparks visibly head in
		heading = std::atan2(roots.to.y - root.y, roots.to.x - root.x) +
		          signed_unit(rng) * spec.branch_angle_radians * arc_angle_share;
		return true;
	}

	std::size_t static_electricity::draw(renderer& target, const camera& view, const static_spec& spec,
	                                     const static_roots& roots, std::uint32_t seed, double seconds,
	                                     double strength, static_cache* cache)
	{
		std::size_t drawn = 0;
		if (strength <= 0.0 || roots.scale <= 0.0 || spec.arcs <= 0 || spec.intensity == 0 || spec.duty <= 0.0)
		{
			return drawn;
		}
		if (m_strip == nullptr)
		{
			m_strip = make_bolt_strip(target);
			if (m_strip == nullptr)
			{
				return drawn;
			}
		}
#ifdef DEF_CLAUDE_TESTING
		++m_cost.draws;
		m_lap_start = std::chrono::steady_clock::now();
#endif
		const bolt_style primary = style_of(spec, spec.primary);
		const bolt_style accent = style_of(spec, spec.accent);
		const double peak = std::clamp(strength, 0.0, 1.0) * static_cast<double>(spec.intensity) / channel_max;
		const bool snap = spec.strikes > 0;
		// only a snap's words are kept: its steps stop at `strikes`, a body's crackle steps on for ever
		static_cache* const kept = snap ? cache : nullptr;
		if (kept != nullptr && kept->slots.size() < static_cast<std::size_t>(spec.arcs))
		{
			kept->slots.resize(static_cast<std::size_t>(spec.arcs));
		}
		for (int slot = 0; slot < spec.arcs; ++slot)
		{
			static_cache::slot_words* const slot_kept =
				kept != nullptr ? &kept->slots[static_cast<std::size_t>(slot)] : nullptr;
			// the slot's own dwell and start, rolled from the body and slot alone so it holds for the body's life
			const std::uint32_t slot_seed =
				(seed * seed_mix) ^ ((static_cast<std::uint32_t>(slot) + 1u) * slot_salt);
			static_words slot_rng(slot_seed, slot_kept != nullptr ? &slot_kept->slot : nullptr);
			const double dwell = std::max(min_dwell_seconds,
			                              spec.flicker_seconds * (1.0 + signed_unit(slot_rng) * spec.flicker_spread));
			// out of step forever over a body; a limited snap strikes every slot together at its start
			const double phase = unit(slot_rng);
			const double clock = seconds / dwell + (snap ? 0.0 : phase);
			const double last_step = static_cast<double>(spec.strikes - 1);
			// a snap's last strike holds, lit, until its owner ends the effect
			const bool holding = snap && clock >= last_step;
			const double step = holding ? last_step : std::floor(clock);
			const double within = clock - step;
			if (!holding && within >= spec.duty)
			{
				continue; // dark for the rest of this dwell
			}
			// this dwell's shape, rolled from the step, so a lit arc holds still until the next dwell strikes anew
			const std::int64_t step_index = static_cast<std::int64_t>(step);
			std::vector<std::uint32_t>* step_kept = nullptr;
			if (slot_kept != nullptr)
			{
				if (slot_kept->steps.size() < static_cast<std::size_t>(spec.strikes))
				{
					slot_kept->steps.resize(static_cast<std::size_t>(spec.strikes));
				}
				step_kept = &slot_kept->steps[static_cast<std::size_t>(step_index)];
			}
			static_words rng(slot_seed ^ (static_cast<std::uint32_t>(step_index) * seed_mix), step_kept);
			if (unit(rng) < spec.skip_chance)
			{
				continue;
			}
			// a body's strike is struck at full and decays to nothing across the lit part of its dwell; a snap's burns
			// steady, so the strike reads whole until its owner fades it
			const double alpha = snap ? peak : peak * (1.0 - within / spec.duty);
			const bolt_style& style = unit(rng) < spec.accent_share ? accent : primary;
			world_point root{};
			double heading = 0.0;
			double along = 0.0;
			lap(cost_bucket::rolls);
			if (!place_root(spec, roots, rng, root, heading, along))
			{
				lap(cost_bucket::build);
				continue;
			}
			// the growing front has not reached this spark yet, or the sweeping fade has passed it: nothing to draw
			const double lit_alpha = alpha * swept_share(roots, along);
			if (lit_alpha <= 0.0)
			{
				continue;
			}
			const double length =
				clipped_length(roots, root, heading, roots.scale * spec.reach * (1.0 - spec.reach_spread * unit(rng)));
			const world_point tip{root.x + std::cos(heading) * length, root.y + std::sin(heading) * length};
			build_bolt_path(m_tiers[0], root, tip, spec.splits, length * spec.wander, spec.roughness, rng);
			lap(cost_bucket::build);
			// a segment's arc is cut at its own root's row; an ellipse's caller brackets the whole body at the foot
			const bool depth_tested =
				roots.depth != nullptr &&
				target.begin_depth_lit(std::lerp(roots.depth->row_from, roots.depth->row_to, static_cast<float>(along)),
				                       roots.depth->softness);
			lap(cost_bucket::depth);
			m_quads.clear();
			add_quads(view, m_tiers[0], style, lit_alpha);
			lap(cost_bucket::quads);
			grow(view, spec, roots, style, rng, 0, heading, length, lit_alpha);
			target.draw_quads_additive(*m_strip, bolt_strip_source, m_quads);
			lap(cost_bucket::quads);
			if (depth_tested)
			{
				target.end_depth_lit();
			}
			lap(cost_bucket::depth);
			++drawn;
		}
#ifdef DEF_CLAUDE_TESTING
		m_cost.arcs += drawn;
#endif
		return drawn;
	}

	void static_electricity::add_quads(const camera& view, const std::vector<world_point>& path,
	                                   const bolt_style& style, double alpha)
	{
		for_each_bolt_quad(view, path, style, alpha, fully_lit,
		                   [this](const quad_corners& xs, const quad_corners& ys, const color& tint)
		                   { m_quads.push_back(tinted_quad{xs, ys, tint}); });
	}

	void static_electricity::grow(const camera& view, const static_spec& spec, const static_roots& roots,
	                              const bolt_style& style, static_words& rng, std::size_t tier, double heading,
	                              double length, double alpha)
	{
		const int forks = tier == 0 ? spec.branches : (tier == 1 ? spec.twigs : 0);
		if (forks <= 0 || tier + 1 >= tier_count)
		{
			return;
		}
		const double fork_alpha = alpha * spec.branch_alpha;
		const int fork_splits = std::max(1, spec.splits - static_cast<int>(tier) - 1);
		for (int fork = 0; fork < forks; ++fork)
		{
			// the parent is re-read each fork: a sibling's own forks overwrite only the tiers BELOW this one
			const std::vector<world_point>& parent = m_tiers[tier];
			if (parent.size() < min_forkable_points)
			{
				return; // nowhere along it to hang a fork but its two ends
			}
			const std::size_t last = parent.size() - 1;
			const std::size_t at = 1 + static_cast<std::size_t>(unit(rng) * static_cast<double>(last - 1));
			const world_point root = parent[at];
			const double left_past = 1.0 - static_cast<double>(at) / static_cast<double>(last);
			const double side = unit(rng) < half ? -1.0 : 1.0;
			const double fork_heading =
				heading + side * spec.branch_angle_radians * (min_fork_turn + (1.0 - min_fork_turn) * unit(rng));
			const double fork_length = clipped_length(
				roots, root, fork_heading, length * std::max(left_past, min_parent_share) * spec.branch_reach);
			const world_point tip{root.x + std::cos(fork_heading) * fork_length,
			                      root.y + std::sin(fork_heading) * fork_length};
			build_bolt_path(m_tiers[tier + 1], root, tip, fork_splits, fork_length * spec.wander, spec.roughness,
			                rng);
			lap(cost_bucket::build);
			add_quads(view, m_tiers[tier + 1], style, fork_alpha);
			lap(cost_bucket::quads);
			grow(view, spec, roots, style, rng, tier + 1, fork_heading, fork_length, fork_alpha);
		}
	}

} // namespace hb::client
