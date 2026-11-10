#include "water_fish.h"

#include "asset_archives.h"
#include "water_surface.h"

#include "shared/game/tile_geometry.h"
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{
		// Units are map px and seconds. Every number below is the preview's (template.tpl, the user's locked look,
		// plans/completed/water_and_fish.md) unless its comment says otherwise.
		constexpr float pi = std::numbers::pi_v<float>;
		constexpr float two_pi = 2.0f * pi;
		constexpr float deepest_phase = pi / 2.0f; // sin = 1: the depth cycle's bottom
		constexpr float tile_px = static_cast<float>(hb::shared::game::tile_pixels);

		// the fixed step: frame-rate independent; the draw interpolates between the last two steps
		// 1/60 s, the preview's display rate: at 1/30 s one shore push could reverse a fish in a single step
		constexpr double step_seconds = 1.0 / 60.0;
		constexpr double max_frame_seconds = 0.1; // a long frame (a load, a drag) steps at most this much
		// report only what costs this much (CLAUDE.md: runtime work reports past a named threshold), once per map
		constexpr double update_report_ms = 2.0;

		// the shore (plan sect. 3): goals and spawns want open_water_px, fish turn back at shore_turn_px, bank
		// cruisers hold shore_cruise_px out and only get the hard floor cruise_floor_inset_px inside it
		constexpr float open_water_px = 20.0f;
		constexpr float fallback_depth_px = 10.0f; // a goal where a patch has no open water
		constexpr float shore_turn_px = 16.0f;
		constexpr float shore_cruise_px = 16.0f;
		constexpr float cruise_floor_inset_px = 6.0f;
		// the field's slope is taken this far either side: one field cell (water_bake::field_cell_px); the preview's
		// per-pixel field used 2 px, so its "lost the bank" slope scales by the ratio
		constexpr float slope_step_px = 4.0f;
		constexpr float preview_slope_step_px = 2.0f;
		constexpr float lost_bank_slope = 0.2f * slope_step_px / preview_slope_step_px;
		constexpr float lost_bank_turn_rate = 0.3f; // chance per second a cruiser off the bank turns round

		// spawning (user, 2026-10-22): a group of 1-5, its spawn point a rolled 3-6 tiles from every other group's
		constexpr int group_size_min = 1;
		constexpr int group_size_max = 5;
		constexpr float spacing_min_px = 3.0f * tile_px;
		constexpr float spacing_max_px = 6.0f * tile_px;
		constexpr float loner_shore_share = 0.5f; // loners: half along the bank, half in open water
		constexpr int spawn_tries_per_step = 8;
		constexpr int goal_tries = 32;
		// spawn steps failed in a row before the out-of-view fill counts as full (8 tries each); then in-view spots
		// are tried, and past the same again the fill rests until the view moves a tile or a group goes
		constexpr int fill_miss_limit = 64;
		constexpr int fill_rest_limit = 2 * fill_miss_limit; // the out-of-view misses, then as many in view
		// a spawn keeps this clear of the view, so even its scattered members start off-screen (user, 2026-10-22)
		constexpr float spawn_view_clearance_px = tile_px;
		constexpr float spawn_scatter_px = 10.0f;
		// a group is dropped past the render distance plus this, and only while it is off-screen
		constexpr float drop_hysteresis_px = 2.0f * tile_px;
		constexpr float drop_view_margin_px = tile_px;

		// the depth cycle: radians per second (schools, then loners), the members' spread, and the fades
		constexpr float school_rate_min = 0.12f;
		constexpr float loner_rate_min = 0.1f;
		constexpr float rate_spread = 0.1f;
		constexpr float depth_offset_reach = 0.125f; // +-: the preview's 0.25-wide spread
		constexpr float depth_mid = 0.5f;            // the cycle swings 0..1 about this
		constexpr float side_share = 0.5f;           // a shore loner keeps either hand to the bank
		constexpr float ms_per_second = 1000.0f;
		constexpr float emerge_seconds = 2.5f; // a new or moved group rises out of nothing (no pop-in, user)
		constexpr float leave_seconds = 1.0f;  // and fades out at its deepest before it moves
		// shallow water cannot hide a fish: depth is capped by how far out it is
		constexpr float shallow_px = 4.0f;
		constexpr float shallow_span_px = 18.0f;
		constexpr float glow_base = 0.82f;
		constexpr float depth_fade = 0.85f;   // user, 2026-10-22: "It looked good"
		constexpr float additive_share = 0.4f; // user, 2026-10-21: additive at 40%
		constexpr float channel_max = 255.0f;
		constexpr float glow_visible = 1.0f / channel_max;

		// goals
		constexpr float first_retarget_min = 4.0f;
		constexpr float first_retarget_spread = 6.0f;
		constexpr float retarget_min = 5.0f;
		constexpr float retarget_spread = 7.0f;
		constexpr float arrived_px = 14.0f;
		constexpr float stray_arrived_px = 10.0f;

		// boids
		constexpr float separation_sq_px = 49.0f;
		constexpr float separation_min_sq = 0.01f;
		constexpr float separation_weight = 30.0f;
		constexpr float alignment_weight = 0.9f;
		constexpr float cohesion_weight = 0.5f;
		constexpr float school_pull = 0.6f;
		constexpr float alone_pull = 1.0f; // a loner or a stray
		constexpr float stray_rate = 0.04f; // chance per second a school fish strays
		constexpr std::uint8_t stray_min_members = 3;
		constexpr float stray_min_seconds = 3.0f;
		constexpr float stray_spread_seconds = 5.0f;
		constexpr float cruise_follow = 1.5f;
		constexpr float cruise_hold = 3.0f;
		constexpr float look_ahead_seconds = 0.9f;
		constexpr float turn_push = 2.2f;
		// the shore push's ceiling, in the species' speed per second (HB-0721 jitter: the quadratic reached 2250)
		constexpr float turn_push_cap_speeds = 4.0f;
		constexpr float jitter_reach = 6.0f; // +-: the preview's 12-wide random push
		constexpr float speed_low = 0.45f;
		constexpr float speed_high = 1.3f;
		constexpr float speed_start = 0.5f;

		// the swim loop: 8 source frames played forward then back, 100 ms each (working/new_fish json)
		constexpr float frame_ms = 100.0f;
		constexpr float anim_start_spread_ms = 1400.0f;
		constexpr std::array<std::uint8_t, 14> ping_pong{0, 1, 2, 3, 4, 5, 6, 7, 6, 5, 4, 3, 2, 1};
		constexpr float direction_step = pi / 4.0f;
		constexpr float angle_wrap_shift = 3.0f * pi; // keeps the facing difference positive before the wrap
		// hold the row until clearly past the next direction's edge (the preview's 0.65 flipped near a boundary)
		constexpr float facing_hold = 0.85f;
		constexpr float facing_smoothing_seconds = 0.25f; // the row's heading lags the steering by about this
		constexpr float pace_smoothing_seconds = 0.3f;    // and the swim loop's rate follows the speed this slowly
		constexpr std::uint8_t start_direction = 2;
		// the largest baked cell (39 px): a fish this far outside the view cannot reach into it
		constexpr int draw_cull_px = 40;

		// Stand-in species until authored fish exist: one sheet, tinted by a multiply. The preview lightened two of
		// them, which a multiply cannot, so those stay untinted. Sizes are sheet indices, repeats weight the pick.
		struct species_look
		{
			std::array<std::uint8_t, 4> sizes{};
			std::uint8_t size_choices = 0;
			float speed = 0.0f;
			color tint = untinted_color;
		};
		constexpr color stand_in_green{170, 215, 150, 255};
		constexpr color stand_in_dark{158, 158, 158, 255};
		constexpr std::array<species_look, 5> stand_ins{{
			{{3, 3, 4, 2}, 4, 15.0f, untinted_color},
			{{2, 2, 1, 3}, 4, 22.0f, untinted_color},
			{{2, 3, 1, 0}, 3, 18.0f, stand_in_green},
			{{0, 0, 1, 0}, 3, 26.0f, untinted_color},
			{{4, 3, 0, 0}, 2, 12.0f, stand_in_dark},
		}};

		using clock = std::chrono::steady_clock;

		[[nodiscard]] bool inside(const rect& area, float x, float y, float margin)
		{
			return x >= static_cast<float>(area.x) - margin && y >= static_cast<float>(area.y) - margin
			       && x < static_cast<float>(area.x + area.width) + margin
			       && y < static_cast<float>(area.y + area.height) + margin;
		}

		[[nodiscard]] float field_slope_x(const water_surface& water, float x, float y)
		{
			return water.shore_px_at(x + slope_step_px, y) - water.shore_px_at(x - slope_step_px, y);
		}

		[[nodiscard]] float field_slope_y(const water_surface& water, float x, float y)
		{
			return water.shore_px_at(x, y + slope_step_px) - water.shore_px_at(x, y - slope_step_px);
		}
	}

	void water_fish::load(renderer& target, const asset_archives& archives)
	{
		if (m_tried)
		{
			return;
		}
		m_tried = true;
		std::vector<loaded_sprite> sheets = archives.load_group(sheet_prefix);
		std::string missing;
		for (std::size_t i = 0; i < size_count; ++i)
		{
			if (i >= sheets.size() || sheets[i].empty() || sheets[i].frames.size() < directions * source_frames)
			{
				missing += (missing.empty() ? "" : ", ") + std::to_string(i);
				continue;
			}
			loaded_sprite& sheet = sheets[i];
			// linear filtered so a fish can sit between pixels; it is never drawn scaled (water_fish::draw)
			constexpr bool sub_pixel_filter = true; // scale-ok: user 2026-10-22, sub-pixel fish motion (translation only, no scale)
			std::unique_ptr<texture> pixels =
				target.create_texture(sheet.rgba.data(), sheet.width, sheet.height, sub_pixel_filter);
			if (pixels != nullptr)
			{
				m_sizes[i] = std::make_unique<sprite>(std::string(sheet_prefix), std::move(pixels),
				                                      std::move(sheet.frames));
				m_any_size = true;
			}
		}
		if (!missing.empty())
		{
			hb::log::warning("ambient fish: '{}' sizes missing or short of {} frames: {} - those fish are not drawn",
			                 sheet_prefix, directions * source_frames, missing);
		}
	}

	void water_fish::clear()
	{
		for (group& g : m_groups)
		{
			g.live = false;
		}
		m_live_groups = 0;
		m_carry_seconds = 0.0;
		m_misses = 0;
		m_reported = false;
		m_hook = hook{};
	}

	bool water_fish::is_hooked(const group& g, std::uint8_t member_index) const
	{
		return m_hook.active && &m_groups[m_hook.group] == &g && m_hook.member == member_index;
	}

	bool water_fish::lure_to(float world_x, float world_y, float radius)
	{
		m_hook = hook{};
		float best = radius;
		for (std::size_t gi = 0; gi < m_groups.size(); ++gi)
		{
			const group& g = m_groups[gi];
			if (!g.live || g.state != group_state::swimming)
			{
				continue;
			}
			for (std::uint8_t i = 0; i < g.count; ++i)
			{
				const member& m = g.members[i];
				const float distance = std::hypot(m.x - world_x, m.y - world_y);
				// a visible fish only: one too deep to see would swim over unseen anyway
				if (m.glow >= glow_visible && distance < best)
				{
					best = distance;
					m_hook = hook{.active = true, .group = gi, .member = i, .x = world_x, .y = world_y,
					              .interest_left = lure_interest_seconds};
				}
			}
		}
		return m_hook.active;
	}

	void water_fish::lure_bite()
	{
		if (m_hook.active)
		{
			m_hook.interest_left = lure_interest_seconds;
		}
	}

	void water_fish::lure_release()
	{
		if (!m_hook.active)
		{
			return;
		}
		group& g = m_groups[m_hook.group];
		if (g.live && m_hook.member < g.count)
		{
			// it darts off straight away from the bobber for a while, then rejoins its school; the shore push keeps
			// that goal's path in the water
			member& m = g.members[m_hook.member];
			const float away_x = m.x - m_hook.x;
			const float away_y = m.y - m_hook.y;
			const float length = std::hypot(away_x, away_y);
			const float unit_x = length > 0.0f ? away_x / length : 1.0f;
			const float unit_y = length > 0.0f ? away_y / length : 0.0f;
			m.stray_left = lure_leave_seconds;
			m.stray_x = m.x + unit_x * lure_leave_px;
			m.stray_y = m.y + unit_y * lure_leave_px;
		}
		m_hook = hook{};
	}

	void water_fish::lure_caught()
	{
		if (!m_hook.active)
		{
			return;
		}
		group& g = m_groups[m_hook.group];
		if (g.live && m_hook.member < g.count)
		{
			// the last member takes its slot; a group with none left is gone
			g.members[m_hook.member] = g.members[static_cast<std::size_t>(g.count) - 1];
			--g.count;
			if (g.count == 0)
			{
				g.live = false;
				--m_live_groups;
				m_misses = 0;
			}
		}
		m_hook = hook{};
	}

	float water_fish::uniform(float low, float high)
	{
		return std::uniform_real_distribution<float>(low, high)(m_random);
	}

	water_fish::point water_fish::centroid(const group& g)
	{
		point mid{};
		for (std::uint8_t i = 0; i < g.count; ++i)
		{
			mid.x += g.members[i].x;
			mid.y += g.members[i].y;
		}
		const float n = static_cast<float>(std::max<std::uint8_t>(g.count, 1));
		return point{mid.x / n, mid.y / n};
	}

	bool water_fish::any_in_view(const rect& view_world) const
	{
		for (const group& g : m_groups)
		{
			if (!g.live)
			{
				continue;
			}
			for (std::uint8_t i = 0; i < g.count; ++i)
			{
				const member& m = g.members[i];
				if (std::max(m.glow, m.last_glow) >= glow_visible
				    && inside(view_world, m.x, m.y, static_cast<float>(draw_cull_px)))
				{
					return true;
				}
			}
		}
		return false;
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<water_fish::agent_fish> water_fish::agent_visible() const
	{
		std::vector<agent_fish> out;
		for (const group& g : m_groups)
		{
			if (!g.live)
			{
				continue;
			}
			for (std::uint8_t i = 0; i < g.count; ++i)
			{
				const member& m = g.members[i];
				if (std::max(m.glow, m.last_glow) >= glow_visible)
				{
					out.push_back({m.x, m.y, m.size, m.glow});
				}
			}
		}
		return out;
	}
#endif

	void water_fish::update(const water_surface& water, const living_area& area, double frame_seconds)
	{
		const clock::time_point start = clock::now();
		m_area = area;
		// the fill wakes when the view moves a tile
		const int tile_x = static_cast<int>(std::floor(static_cast<float>(m_area.view.x) / tile_px));
		const int tile_y = static_cast<int>(std::floor(static_cast<float>(m_area.view.y) / tile_px));
		if (tile_x != m_rest_tile_x || tile_y != m_rest_tile_y)
		{
			m_rest_tile_x = tile_x;
			m_rest_tile_y = tile_y;
			m_misses = 0;
		}
		const double elapsed = std::min(frame_seconds, max_frame_seconds);
		m_carry_seconds += elapsed;
		while (m_carry_seconds >= step_seconds)
		{
			step(water, static_cast<float>(step_seconds));
			m_carry_seconds -= step_seconds;
		}
		advance_swim(static_cast<float>(elapsed));
		const double spent = std::chrono::duration<double, std::milli>(clock::now() - start).count();
		if (spent >= update_report_ms && !m_reported)
		{
			m_reported = true;
			hb::log::info("ambient fish: an update took {:.2f} ms ({} groups)", spent, m_live_groups);
		}
	}

	void water_fish::advance_swim(float seconds)
	{
		// the frame clock runs on real frame time, so frames keep their 100 ms on any display rate
		for (group& g : m_groups)
		{
			if (!g.live)
			{
				continue;
			}
			for (std::uint8_t i = 0; i < g.count; ++i)
			{
				g.members[i].anim_ms += seconds * ms_per_second * g.members[i].pace;
			}
		}
	}

	void water_fish::face(member& m, bool at_once)
	{
		const float facing = std::atan2(m.facing_x, -m.facing_y);
		const int rows = static_cast<int>(directions);
		const int want = ((static_cast<int>(std::lround(facing / direction_step)) % rows) + rows) % rows;
		const float from_row = facing - static_cast<float>(m.direction) * direction_step + angle_wrap_shift;
		const float off = std::fabs(std::fmod(from_row, two_pi) - pi);
		// hold the row until the heading is clearly past the next direction's edge, so fish do not flicker
		if (want != m.direction && (at_once || off > direction_step * facing_hold))
		{
			m.direction = static_cast<std::uint8_t>(want);
		}
	}

	void water_fish::step(const water_surface& water, float dt)
	{
		drop_far();
		if (m_hook.active)
		{
			// a group dropped from under it, or no bite for the interest's span: it is gone or it leaves
			if (!m_groups[m_hook.group].live || m_hook.member >= m_groups[m_hook.group].count)
			{
				m_hook = hook{};
			}
			else
			{
				m_hook.interest_left -= dt;
				if (m_hook.interest_left <= 0.0f)
				{
					lure_release();
				}
			}
		}
		if (m_misses < fill_rest_limit && m_live_groups < max_groups)
		{
			try_spawn(water);
		}
		for (group& g : m_groups)
		{
			if (g.live)
			{
				step_group(water, g, dt);
			}
		}
	}

	void water_fish::drop_far()
	{
		const float reach = m_area.radius + drop_hysteresis_px;
		for (group& g : m_groups)
		{
			if (!g.live)
			{
				continue;
			}
			const point mid = centroid(g);
			const bool far = std::hypot(mid.x - m_area.centre_x, mid.y - m_area.centre_y) > reach;
			if (far && !inside(m_area.view, mid.x, mid.y, drop_view_margin_px))
			{
				g.live = false;
				--m_live_groups;
				m_misses = 0; // room again
			}
		}
	}

	water_fish::spot water_fish::find_spot(const water_surface& water, const group* self, bool allow_in_view)
	{
		const living_area& area = m_area;
		spot out{};
		for (int attempt = 0; attempt < spawn_tries_per_step; ++attempt)
		{
			// uniform over the render distance's circle
			const float r = area.radius * std::sqrt(uniform(0.0f, 1.0f));
			const float angle = uniform(0.0f, two_pi);
			const float x = area.centre_x + std::cos(angle) * r;
			const float y = area.centre_y + std::sin(angle) * r;
			if (!allow_in_view && inside(area.view, x, y, spawn_view_clearance_px))
			{
				continue;
			}
			if (water.shore_px_at(x, y) < open_water_px || !water.hosts_fish(x, y))
			{
				continue;
			}
			const float spacing = uniform(spacing_min_px, spacing_max_px);
			bool clear = true;
			for (const group& other : m_groups)
			{
				if (!other.live || &other == self)
				{
					continue;
				}
				const float keep = std::max(spacing, other.spacing);
				const point mid = centroid(other);
				// the ruling's spawn points, and (a deviation) where the group is now, so none lands on a passing school
				if (std::hypot(x - other.spawn_x, y - other.spawn_y) < keep || std::hypot(x - mid.x, y - mid.y) < keep)
				{
					clear = false;
					break;
				}
			}
			if (clear)
			{
				out = spot{x, y, spacing, true};
				return out;
			}
		}
		return out;
	}

	void water_fish::pick_goal(const water_surface& water, float& x, float& y, float fallback_x, float fallback_y)
	{
		const living_area& area = m_area;
		for (const float want : {open_water_px, fallback_depth_px})
		{
			for (int attempt = 0; attempt < goal_tries; ++attempt)
			{
				const float r = area.radius * std::sqrt(uniform(0.0f, 1.0f));
				const float angle = uniform(0.0f, two_pi);
				const float gx = area.centre_x + std::cos(angle) * r;
				const float gy = area.centre_y + std::sin(angle) * r;
				if (water.shore_px_at(gx, gy) >= want && water.hosts_fish(gx, gy))
				{
					x = gx;
					y = gy;
					return;
				}
			}
		}
		x = fallback_x;
		y = fallback_y;
	}

	void water_fish::try_spawn(const water_surface& water)
	{
		// out of the view first (user, 2026-10-22); in it only once the ring outside is full
		const bool ring_full = m_misses >= fill_miss_limit;
		spot at = find_spot(water, nullptr, false);
		if (!at.found && ring_full)
		{
			at = find_spot(water, nullptr, true);
		}
		if (!at.found)
		{
			++m_misses;
			return;
		}
		if (!ring_full)
		{
			m_misses = 0;
		}
		for (group& g : m_groups)
		{
			if (g.live)
			{
				continue;
			}
			const int size = std::uniform_int_distribution<int>(group_size_min, group_size_max)(m_random);
			g.count = static_cast<std::uint8_t>(size);
			g.kind = size > group_size_min       ? group_kind::school
			         : uniform(0.0f, 1.0f) < loner_shore_share ? group_kind::shore_loner
			                                                    : group_kind::roam_loner;
			g.species = static_cast<std::uint8_t>(
				std::uniform_int_distribution<std::size_t>(0, stand_ins.size() - 1)(m_random));
			g.rate = (g.kind == group_kind::school ? school_rate_min : loner_rate_min) + uniform(0.0f, rate_spread);
			g.side = uniform(0.0f, 1.0f) < side_share ? 1.0f : -1.0f;
			g.live = true;
			++m_live_groups;
			place(water, g, at);
			return;
		}
	}

	void water_fish::place(const water_surface& water, group& g, const spot& at)
	{
		const species_look& look = stand_ins[g.species];
		// it starts at its deepest and out of sight, and rises while it swims: no pop-in (user, 2026-10-22)
		g.phase = deepest_phase;
		g.state = group_state::swimming;
		g.presence = 0.0f;
		g.spawn_x = at.x;
		g.spawn_y = at.y;
		g.spacing = at.spacing;
		for (std::uint8_t i = 0; i < g.count; ++i)
		{
			member& m = g.members[i];
			const float angle = uniform(0.0f, two_pi);
			const float scatter = std::floor(uniform(0.0f, spawn_scatter_px));
			m.x = at.x + std::cos(angle) * scatter;
			m.y = at.y + std::sin(angle) * scatter;
			m.last_x = m.x;
			m.last_y = m.y;
			m.vx = std::cos(angle) * look.speed * speed_start;
			m.vy = std::sin(angle) * look.speed * speed_start;
			m.glow = 0.0f;
			m.last_glow = 0.0f;
			m.anim_ms = uniform(0.0f, anim_start_spread_ms);
			m.depth_offset = uniform(-depth_offset_reach, depth_offset_reach);
			m.stray_left = 0.0f;
			m.pace = speed_start;
			m.facing_x = m.vx;
			m.facing_y = m.vy;
			m.direction = start_direction;
			face(m, true); // its row from the start heading at once, so no flip on its first step
			const std::size_t last_choice = static_cast<std::size_t>(look.size_choices) - 1;
			m.size = look.sizes[std::uniform_int_distribution<std::size_t>(0, last_choice)(m_random)];
		}
		pick_goal(water, g.target_x, g.target_y, at.x, at.y);
		g.retarget = first_retarget_min + uniform(0.0f, first_retarget_spread);
	}

	void water_fish::step_group(const water_surface& water, group& g, float dt)
	{
		const species_look& look = stand_ins[g.species];
		// the phase stays in [0, 2 pi) so a long session keeps its float precision; a step is far under a turn
		const float before = g.phase;
		g.phase += g.rate * dt;
		const bool passed_deepest = before < deepest_phase && g.phase >= deepest_phase;
		if (g.phase >= two_pi)
		{
			g.phase -= two_pi;
		}
		// the deepest point: unseen, so it fades out and moves (the preview's cycle test landed on the shallowest).
		// A group holding the lured fish stays (HB-0715): it would take the fish off the bobber.
		const bool holds_hook = m_hook.active && &m_groups[m_hook.group] == &g;
		if (passed_deepest && g.state == group_state::swimming && !holds_hook)
		{
			g.state = group_state::leaving;
		}
		if (g.state == group_state::leaving)
		{
			g.presence -= dt / leave_seconds;
			if (g.presence <= 0.0f)
			{
				g.presence = 0.0f;
				g.state = group_state::swimming;
				const spot at = find_spot(water, &g, true);
				if (at.found)
				{
					const float phase = g.phase;
					place(water, g, at);
					g.phase = phase; // just past its deepest: the cycle carries on from here
				}
			}
		}
		else
		{
			g.presence = std::min(1.0f, g.presence + dt / emerge_seconds);
		}

		g.retarget -= dt;
		const point mid = centroid(g);
		point heading{};
		for (std::uint8_t i = 0; i < g.count; ++i)
		{
			heading.x += g.members[i].vx;
			heading.y += g.members[i].vy;
		}
		const float n = static_cast<float>(g.count);
		heading = point{heading.x / n, heading.y / n};
		if (g.retarget <= 0.0f || std::hypot(g.target_x - mid.x, g.target_y - mid.y) < arrived_px)
		{
			pick_goal(water, g.target_x, g.target_y, g.target_x, g.target_y);
			g.retarget = retarget_min + uniform(0.0f, retarget_spread);
		}

		const float depth_base = depth_mid + depth_mid * std::sin(g.phase);
		for (std::uint8_t i = 0; i < g.count; ++i)
		{
			member& m = g.members[i];
			m.last_x = m.x;
			m.last_y = m.y;
			m.last_glow = m.glow;
			float fx = 0.0f;
			float fy = 0.0f;
			// now and then a school fish strays: it ignores the school and swims off to its own spot, then rejoins
			if (g.kind == group_kind::school && m.stray_left <= 0.0f && g.count >= stray_min_members
			    && uniform(0.0f, 1.0f) < stray_rate * dt)
			{
				m.stray_left = stray_min_seconds + uniform(0.0f, stray_spread_seconds);
				pick_goal(water, m.stray_x, m.stray_y, g.target_x, g.target_y);
			}
			const bool hooked = is_hooked(g, i);
			if (hooked)
			{
				// HB-0715: the lured fish strays to the bobber and hovers there
				m.stray_left = lure_hold_seconds;
				m.stray_x = m_hook.x;
				m.stray_y = m_hook.y;
			}
			else if (m.stray_left > 0.0f)
			{
				m.stray_left -= dt;
			}
			const bool straying = m.stray_left > 0.0f;
			if (g.kind == group_kind::shore_loner && !hooked)
			{
				// follow the bank: swim along the distance contour (across its slope), held shore_cruise_px out
				const float d0 = water.shore_px_at(m.x, m.y);
				const float gx = field_slope_x(water, m.x, m.y);
				const float gy = field_slope_y(water, m.x, m.y);
				const float slope = std::hypot(gx, gy);
				const float gl = slope > 0.0f ? slope : 1.0f;
				const float hold = (shore_cruise_px - d0) * cruise_hold;
				fx += (-gy / gl * g.side * look.speed - m.vx) * cruise_follow + gx / gl * hold;
				fy += (gx / gl * g.side * look.speed - m.vy) * cruise_follow + gy / gl * hold;
				if (slope < lost_bank_slope && uniform(0.0f, 1.0f) < dt * lost_bank_turn_rate)
				{
					g.side = -g.side; // lost the bank: turn round
				}
			}
			else
			{
				const float goal_x = straying ? m.stray_x : g.target_x;
				const float goal_y = straying ? m.stray_y : g.target_y;
				if (g.kind == group_kind::school && !straying)
				{
					for (std::uint8_t j = 0; j < g.count; ++j)
					{
						const member& other = g.members[j];
						if (j == i || other.stray_left > 0.0f)
						{
							continue;
						}
						const float dx = m.x - other.x;
						const float dy = m.y - other.y;
						const float d2 = dx * dx + dy * dy;
						if (d2 < separation_sq_px && d2 > separation_min_sq)
						{
							fx += dx / d2 * separation_weight;
							fy += dy / d2 * separation_weight;
						}
					}
					fx += (heading.x - m.vx) * alignment_weight + (mid.x - m.x) * cohesion_weight;
					fy += (heading.y - m.vy) * alignment_weight + (mid.y - m.y) * cohesion_weight;
				}
				const float tx = goal_x - m.x;
				const float ty = goal_y - m.y;
				const float length = std::hypot(tx, ty);
				const float tl = length > 0.0f ? length : 1.0f;
				const float pull = straying || g.kind != group_kind::school ? alone_pull : school_pull;
				fx += tx / tl * look.speed * pull;
				fy += ty / tl * look.speed * pull;
				if (straying && !hooked && tl < stray_arrived_px)
				{
					pick_goal(water, m.stray_x, m.stray_y, goal_x, goal_y);
				}
			}
			// look ahead; if that spot is near the shore, climb the distance field back into open water
			const float lx = m.x + m.vx * look_ahead_seconds;
			const float ly = m.y + m.vy * look_ahead_seconds;
			const float ahead = std::min(water.shore_px_at(lx, ly), water.shore_px_at(m.x, m.y));
			const float turn_at =
				g.kind == group_kind::shore_loner ? shore_cruise_px - cruise_floor_inset_px : shore_turn_px;
			if (ahead < turn_at)
			{
				const float gx = field_slope_x(water, lx, ly);
				const float gy = field_slope_y(water, lx, ly);
				const float slope = std::hypot(gx, gy);
				const float gl = slope > 0.0f ? slope : 1.0f;
				// capped: one step at a far-bank read could otherwise reverse the fish and flip its row
				const float push = std::min((turn_at - ahead) * (turn_at - ahead) * turn_push,
				                            look.speed * turn_push_cap_speeds);
				fx += gx / gl * push;
				fy += gy / gl * push;
			}
			fx += uniform(-jitter_reach, jitter_reach);
			fy += uniform(-jitter_reach, jitter_reach);
			m.vx += fx * dt;
			m.vy += fy * dt;
			const float v = std::hypot(m.vx, m.vy);
			const float low = look.speed * speed_low;
			const float high = look.speed * speed_high;
			const float k = v > high ? high / v : (v < low && v > 0.0f ? low / v : 1.0f);
			m.vx *= k;
			m.vy *= k;
			m.x += m.vx * dt;
			m.y += m.vy * dt;
			// the swim loop's pace, smoothed; the frame clock itself runs per drawn frame (advance_swim)
			const float pace_follow = 1.0f - std::exp(-dt / pace_smoothing_seconds);
			m.pace += (std::hypot(m.vx, m.vy) / look.speed - m.pace) * pace_follow;
			// the facing follows the velocity, smoothed apart from the steering so its noise never flips the row
			const float facing_follow = 1.0f - std::exp(-dt / facing_smoothing_seconds);
			m.facing_x += (m.vx - m.facing_x) * facing_follow;
			m.facing_y += (m.vy - m.facing_y) * facing_follow;
			face(m);
			// the draw alpha: deeper is fainter, shallow water caps the depth, the group's fade on top
			const float reach =
				std::clamp((water.shore_px_at(m.x, m.y) - shallow_px) / shallow_span_px, 0.0f, 1.0f);
			const float depth = std::clamp(depth_base + m.depth_offset, 0.0f, 1.0f) * reach;
			m.glow = glow_base * (1.0f - depth * depth_fade) * additive_share * g.presence;
		}
	}

	bool water_fish::draw(renderer& target, int origin_x, int origin_y, const rect& view_world)
	{
		const float between = static_cast<float>(m_carry_seconds / step_seconds);
		bool drew = false;
		for (const group& g : m_groups)
		{
			if (!g.live)
			{
				continue;
			}
			const color tint = stand_ins[g.species].tint;
			for (std::uint8_t i = 0; i < g.count; ++i)
			{
				const member& m = g.members[i];
				const float glow = m.last_glow + (m.glow - m.last_glow) * between;
				const float x = m.last_x + (m.x - m.last_x) * between;
				const float y = m.last_y + (m.y - m.last_y) * between;
				sprite* art = m_sizes[m.size].get();
				if (glow < glow_visible || art == nullptr || !inside(view_world, x, y, static_cast<float>(draw_cull_px)))
				{
					continue;
				}
				const std::size_t loop_step = static_cast<std::size_t>(m.anim_ms / frame_ms) % ping_pong.size();
				const std::size_t frame = static_cast<std::size_t>(m.direction) * source_frames + ping_pong[loop_step];
				// scale-ok: user 2026-10-22, sub-pixel fish motion (translation only, no scale)
				art->draw_additive_at(target, frame, static_cast<float>(origin_x) + x, static_cast<float>(origin_y) + y,
				                      color{tint.r, tint.g, tint.b, static_cast<std::uint8_t>(glow * channel_max)});
				drew = true;
			}
		}
		return drew;
	}
}
