#include "static_electricity.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace hb::client
{
	double static_electricity::unit(std::mt19937& rng)
	{
		return std::uniform_real_distribution<double>(0.0, 1.0)(rng);
	}

	double static_electricity::signed_unit(std::mt19937& rng)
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

	void static_electricity::draw(renderer& target, const camera& view, const static_spec& spec, world_point foot,
	                              double body_height, std::uint32_t seed, double seconds, double strength)
	{
		if (strength <= 0.0 || body_height <= 0.0 || spec.arcs <= 0 || spec.intensity == 0 || spec.duty <= 0.0)
		{
			return;
		}
		if (m_strip == nullptr)
		{
			m_strip = make_bolt_strip(target);
			if (m_strip == nullptr)
			{
				return;
			}
		}
		const bolt_style primary = style_of(spec, spec.primary);
		const bolt_style accent = style_of(spec, spec.accent);
		const world_point centre{foot.x, foot.y - body_height * spec.root_center};
		const double radius_x = body_height * spec.root_width * half;
		const double radius_y = body_height * spec.root_height * half;
		const double peak = std::clamp(strength, 0.0, 1.0) * static_cast<double>(spec.intensity) / channel_max;
		for (int slot = 0; slot < spec.arcs; ++slot)
		{
			// the slot's own dwell and start, rolled from the body and slot alone so it holds for the body's life
			const std::uint32_t slot_seed =
				(seed * seed_mix) ^ ((static_cast<std::uint32_t>(slot) + 1u) * slot_salt);
			std::mt19937 slot_rng(slot_seed);
			const double dwell = std::max(min_dwell_seconds,
			                              spec.flicker_seconds * (1.0 + signed_unit(slot_rng) * spec.flicker_spread));
			const double clock = seconds / dwell + unit(slot_rng);
			const double step = std::floor(clock);
			const double within = clock - step;
			if (within >= spec.duty)
			{
				continue; // dark for the rest of this dwell
			}
			// this dwell's shape, rolled from the step, so a lit arc holds still until the next dwell strikes anew
			std::mt19937 rng(slot_seed ^ (static_cast<std::uint32_t>(static_cast<std::int64_t>(step)) * seed_mix));
			if (unit(rng) < spec.skip_chance)
			{
				continue;
			}
			// struck at full, decaying to nothing across the lit part of the dwell
			const double alpha = peak * (1.0 - within / spec.duty);
			const bolt_style& style = unit(rng) < spec.accent_share ? accent : primary;
			// rooted uniformly over the ellipse's AREA - the square root keeps roots from bunching at its centre
			const double root_angle = unit(rng) * two_pi;
			const double root_distance = std::sqrt(unit(rng));
			const world_point root{centre.x + std::cos(root_angle) * radius_x * root_distance,
			                       centre.y + std::sin(root_angle) * radius_y * root_distance};
			// OUTWARD: along the root's own angle off the centre, strayed by part of the fork angle
			const double heading = root_angle + signed_unit(rng) * spec.branch_angle_radians * arc_angle_share;
			const double length = body_height * spec.reach * (1.0 - spec.reach_spread * unit(rng));
			const world_point tip{root.x + std::cos(heading) * length, root.y + std::sin(heading) * length};
			build_bolt_path(m_tiers[0], root, tip, spec.splits, length * spec.wander, spec.roughness, rng);
			draw_bolt_path(target, *m_strip, view, m_tiers[0], style, alpha, fully_lit);
			grow(target, view, spec, style, rng, 0, heading, length, alpha);
		}
	}

	void static_electricity::grow(renderer& target, const camera& view, const static_spec& spec,
	                              const bolt_style& style, std::mt19937& rng, std::size_t tier, double heading,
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
			const double fork_length = length * std::max(left_past, min_parent_share) * spec.branch_reach;
			const world_point tip{root.x + std::cos(fork_heading) * fork_length,
			                      root.y + std::sin(fork_heading) * fork_length};
			build_bolt_path(m_tiers[tier + 1], root, tip, fork_splits, fork_length * spec.wander, spec.roughness,
			                rng);
			draw_bolt_path(target, *m_strip, view, m_tiers[tier + 1], style, fork_alpha, fully_lit);
			grow(target, view, spec, style, rng, tier + 1, fork_heading, fork_length, fork_alpha);
		}
	}

} // namespace hb::client
