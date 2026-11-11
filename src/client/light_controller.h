#pragma once

#include "camera.h"   // world_point (a path emitter's points)
#include "renderer.h" // color

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace hb::client
{

	// HOW A THING BECOMES A LIGHT: one field, many emitters (.claude/design/plans/partial/lighting-rework.md),
	// each declaring its rule flags rather than relying on draw order.
	enum class light_shape
	{
		fill,   // covers the whole view: the sun and the moon, which light everything or nothing
		radial, // a point with a falloff: lamps, the player's focus light, most effects
		// A LINE with a falloff either side (a lightning channel), which a radial cannot express. Its points
		// live in the controller's buffer, so the emitter stays a copyable POD with an index and a count.
		path
	};

	struct light_emitter
	{
		// WHERE: the ground point the light falls on, and how far above it the source sits.
		double world_x = 0.0;
		double world_y = 0.0;
		double height = 0.0;
		// The VISIBLE SOURCE's signed x offset from the ground point, in world px: an authored flame need not hang
		// straight over its pool (a wall lamp throwing out over steps).
		double source_offset_x = 0.0;

		// WHEN, in the depth-sorted draw: things at or behind this row receive the light, things in front do not.
		int depth_tile_y = 0;
		int depth_tile_x = 0;

		// The row this light COMPARES at when that is not where it draws (a firefly up in its tree's canopy).
		// Empty = derive from world_y. An optional, because a negative-sentinel version collided with real values.
		std::optional<double> depth_row_override;
		// The row the VISIBLE SOURCE (halo and core) compares at, when not the pool's: a lamp's flame sits in its own
		// art, so it never compares nearer than that art's stamped row. Empty = the pool's row.
		std::optional<double> source_depth_row;

		// WHAT SHAPE, and how much. A radial is an ELLIPSE because the ground is seen at an angle; the lamps
		// author both axes.
		light_shape shape = light_shape::radial;
		double radius = 0.0;   // world px on the WIDE (screen x) axis; ignored by a fill
		double radius_y = 0.0; // world px on the SHORT (screen y) axis - the foreshortened one
		// A PATH's window into the controller's shared buffer; `radius` is then the channel's half-width.
		std::size_t path_begin = 0;
		std::size_t path_count = 0;
		color tint{255, 255, 255, 255};
		// The STEADY strength, which decides the light's shape and its shadow claim - a flicker must move
		// neither.
		float intensity = 1.0f;
		// The POOL's own steady strength when authored apart from the flame (pool_brightness): it then owns the pool,
		// the beam rung and the shadow claim, and `intensity` keeps the halo and core. Empty = `intensity`.
		std::optional<float> pool_scale;
		// The flame's instantaneous multiplier on BRIGHTNESS only (1.0 = not flickering).
		float flicker_scale = 1.0f;

		// THE RULES, declared rather than enforced by where the draw sits.
		// Whether things in this light drop shadows FROM it (not effect_def::casts_shadow, which is the opposite).
		bool produces_shadows = true;
		bool occludable = true;     // false = clouds, canopies and roofs never stand between this and the ground
		bool weather_dimmed = true; // false = an overcast does not touch it, because it is not in the sky

		// Whether its falloff hardens into a rim as it burns harder; false for a pure gradient like the focus light.
		bool hard_edged = true;

		// Whether it shades a 3D body from its own side (wave 7b); false for a light that only lifts what it covers:
		// the player's focus light, a body's own glow.
		bool directional = true;

		// Whether a burning source is SEEN at `height`: the over-exposed bloom that makes a lamp read as lit.
		bool visible_source = false;

		// --- the fitting's own shape; the defaults are a bare flame, so an emitter that sets none is unchanged.

		// THE PROJECTION CONE in SCREEN degrees (0 = right, 90 = down); 360 throws everywhere. `cone_softness`:
		// 0 washes, 1 has a rim.
		float cone_degrees = 360.0f;
		float cone_facing_degrees = 90.0f;
		float cone_softness = 0.45f;

		// THE HALO around the source. Zero radius takes the built-in size; an unauthored tint follows `tint`.
		float halo_radius = 0.0f;
		color halo_tint{0, 0, 0, 0}; // alpha 0 = not authored, follow `tint`
	};

	// The frame's emitters, in draw order: a per-FRAME collection (most emitters are transient or move), so
	// nothing can go stale. The capacity survives between frames, so the steady state allocates nothing.
	class light_controller
	{
	public:
		// Drops the previous frame's emitters, keeping the capacity.
		void begin_frame()
		{
			m_emitters.clear();
			m_path_points.clear();
		}

		// The pool's steady strength (see light_emitter::pool_scale).
		[[nodiscard]] static float pool_strength(const light_emitter& emitter)
		{
			return emitter.pool_scale.value_or(emitter.intensity);
		}

		// Kept while either its source or its pool gives light: a fixture at brightness 0 still lays its pool.
		void push(const light_emitter& emitter)
		{
			if (emitter.intensity > 0.0f || pool_strength(emitter) > 0.0f)
			{
				m_emitters.push_back(emitter);
			}
		}

		// Copies a path's points into the shared buffer and sets the emitter's window. Call BEFORE push.
		void set_path(light_emitter& emitter, std::span<const world_point> points)
		{
			emitter.shape = light_shape::path;
			emitter.path_begin = m_path_points.size();
			emitter.path_count = points.size();
			m_path_points.insert(m_path_points.end(), points.begin(), points.end());
		}

		// One path emitter's points. Empty for any other shape.
		[[nodiscard]] std::span<const world_point> path_of(const light_emitter& emitter) const
		{
			if (emitter.shape != light_shape::path || emitter.path_count == 0)
			{
				return {};
			}
			return std::span{m_path_points}.subspan(emitter.path_begin, emitter.path_count);
		}

		// Orders the emitters the way the world pass orders its sprites. STABLE: same-depth push order matters.
		void finish()
		{
			std::ranges::stable_sort(m_emitters, [](const light_emitter& a, const light_emitter& b)
			{
				if (a.depth_tile_y != b.depth_tile_y)
				{
					return a.depth_tile_y < b.depth_tile_y;
				}
				return a.depth_tile_x < b.depth_tile_x;
			});
		}

		[[nodiscard]] std::span<const light_emitter> emitters() const { return m_emitters; }
		[[nodiscard]] std::size_t count() const { return m_emitters.size(); }
		[[nodiscard]] bool empty() const { return m_emitters.empty(); }

	private:
		std::vector<light_emitter> m_emitters;
		// Every path emitter's points, back to back, so the emitter stays trivially copyable.
		std::vector<world_point> m_path_points;
	};

} // namespace hb::client
