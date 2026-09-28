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

	// HOW A THING BECOMES A LIGHT.
	//
	// Before this existed there was no such contract: the sun, the moon, the player's focus light, the placed
	// lamps, the firefly glows, the bolt channel and every effect each drew their own illumination with their
	// own blend rules, in their own place in the frame. That is why they could not be reasoned about together,
	// why "a lamp punches through an overcast" was a convention held up by draw order, and why each new emitter
	// arrived with its own compositing bug. One field, many emitters (.claude/design/plans/partial/lighting-rework.md) is only
	// a slogan until "an emitter" is a thing you can declare.
	//
	// The rule flags are the part that matters most. They exist because the exemptions were previously
	// STRUCTURAL - the focus light casts no shadow because nobody added it to a list, and is never occluded
	// because of where it happens to sit between two other draws. Both are invisible to a reader and both break
	// silently when someone reorders a pass. Declared here, they survive a refactor.
	enum class light_shape
	{
		fill,   // covers the whole view: the sun and the moon, which light everything or nothing
		radial, // a point with a falloff: lamps, the player's focus light, most effects
		// A LINE with a falloff either side: a lightning channel, and anything else whose light is long and
		// thin rather than pooled. It exists because a radial cannot express one - a bolt is near-vertical, so
		// its horizontal span is almost nothing and a pool taken from that collapses to narrower than the bolt
		// itself. It lit a disc at the impact instead of its own length; the radius floor that patched the
		// symptom is what this replaces.
		//
		// The points live in the controller's own buffer rather than the emitter, so the emitter stays a
		// copyable POD that can be sorted: it carries an index and a count into that buffer.
		path
	};

	struct light_emitter
	{
		// WHERE. The ground point the light falls on, and how far above it the source actually sits - a lamp
		// head rides ~79 px up its post and a fireball can hang 87 px in the air, which changes both how its
		// pool lands and how anything it lights should read.
		double world_x = 0.0;
		double world_y = 0.0;
		double height = 0.0;

		// WHEN, in the depth-sorted draw. This is the row the emitter belongs at, in the same units the world
		// pass sorts by, so light can be laid down at its own depth: things drawn at or behind it receive it,
		// things in front of it do not. Without this the light layer can only wash a finished frame, which is
		// how a character standing between the camera and a lamp ends up lit from behind as though lit from
		// the front.
		int depth_tile_y = 0;
		int depth_tile_x = 0;

		// The row this light COMPARES at, when where it is drawn is not where it belongs in the sort. Almost
		// nothing needs this: a light standing on the ground compares at the row its own position gives, which
		// is why the row is derived rather than carried. A FIREFLY is the exception - it hangs up in a canopy,
		// so its glow has to draw among the branches while comparing at the tree's own row. Derived from its
		// drawn position instead, its height would read as distance and its own tree would bury it.
		//
		// EMPTY = unset, derive from world_y. Which is the right answer for everything on the ground.
		//
		// This was a NEGATIVE SENTINEL and the sentinel collided with legitimate values. The firefly writes
		// tile_y + depth_offset / tile_pixels, and depth_offset is sin(angle) * frame_height * 0.16 - NEGATIVE
		// across the far half of every orbit, about -0.55 of a row on a 110 px tree frame. So a tree anchored on
		// map tile row 0 wrote a negative override, the reader took it as "unset" and fell back to
		// world_y / tile_pixels, and the bug's drawn height up in the canopy was read as DISTANCE: its own tree
		// buried the glow. That is precisely the failure this field was added to prevent, and because it needed
		// row 0 it showed up on one map row out of hundreds - an unreproducible glitch rather than a bug report.
		//
		// An optional has no in-band value to collide with, so no writer can ever accidentally spell "unset"
		// again. It stays trivially copyable, so the emitter is still a POD the sort can move around freely.
		std::optional<double> depth_row_override;

		// WHAT SHAPE, and how much.
		//
		// A radial emitter is an ELLIPSE, not a circle, because it lies on the GROUND and the ground is seen at
		// an angle - a round pool of light foreshortens to half its height on screen. Both axes are carried
		// because the lamps AUTHOR both (15 x 7.5 tiles), and collapsing them to one radius drew every pool as a
		// circle at the wide axis: a 15-tile disc that washed the whole visible ground and left no pool you
		// could see the shape of. Anything that lights the ground sets both.
		light_shape shape = light_shape::radial;
		double radius = 0.0;   // world px on the WIDE (screen x) axis; ignored by a fill
		double radius_y = 0.0; // world px on the SHORT (screen y) axis - the foreshortened one
		// A PATH's points, as a window into the controller's shared buffer (see light_shape::path). `radius`
		// is the channel's half-width for a path, since a line's falloff has only one axis to fall along.
		std::size_t path_begin = 0;
		std::size_t path_count = 0;
		color tint{255, 255, 255, 255};
		// THE STEADY strength - what the fitting is SET to burn at. Everything that decides the light's SHAPE
		// reads this and not the flickered value: the beam's plateau is quantised into a texture ladder chosen
		// by intensity, so letting a flicker move it made the rung hop between steps and the lit area appear to
		// resize several times a second (user: "a slight radius decrease randomly which breaks the illusion").
		// Shadow arbitration reads it for the same reason - a flame must not re-aim the town's shadows as it
		// gutters.
		float intensity = 1.0f;
		// The flame's instantaneous multiplier on BRIGHTNESS only, 1.0 = not flickering. Kept separate from
		// `intensity` precisely so the two questions - how bright is it right now, and what shape is this
		// fitting - cannot be confused for one another again.
		float flicker_scale = 1.0f;

		// THE RULES. Declared rather than enforced by where the draw happens to sit.
		// Whether things standing in this light drop shadows FROM it. False for anything artificial - it
		// lights, but nothing should fall from it.
		//
		// NOT "casts_shadow", which it was called until it collided with effect_def::casts_shadow one file
		// away - and that one means the opposite kind of thing: the SPRITE is opaque and drops a shadow of
		// its own. One flag is about light going out, the other about light being blocked, and sharing a
		// name made every site that touched either of them ambiguous to read.
		bool produces_shadows = true;
		bool occludable = true;    // false = clouds, canopies and roofs never stand between this and the ground
		bool weather_dimmed = true; // false = an overcast does not touch it, because it is not in the sky

		// Whether this light lands on the ground with a BOUNDARY. True for anything modelling a real source,
		// which is what lets its falloff harden as it burns harder (beam_plateau_for_rung, in_game_screen.cpp -
		// the edge is derived from intensity, never authored). False for an illumination that is a gradient by
		// design and has no edge to find: the player's focus light spans 840 px specifically to read as "you
		// see better close to you", and giving that a rim would draw a hard disc around the player.
		bool hard_edged = true;

		// Whether there is something at `height` you can SEE burning - a flame in a glass head, as opposed to
		// an illumination with no visible source (the sun, the moon, the player's focus light).
		//
		// This earns a flag rather than being inferred because it is what makes a lamp read as a LAMP. The
		// light layer only ever MULTIPLIES the world, so it can darken the art but never push the glass head
		// past its own painted brightness - the pool alone lights a wide area while the lamp itself stays as
		// dim as the sprite, which reads as ambient glow from nowhere. A small over-exposed bloom drawn on
		// top of the composited frame is the only thing that can say "the source is HERE", and without it a
		// lamp lights the street but stops looking lit (user, 2026-07-29: "we don't get the same light source
		// intensity at it's point, showing that there is something bright enough there to show through").
		bool visible_source = false;

		// --- THE FITTING'S OWN SHAPE. All optional; the defaults are what a bare flame did before they
		// --- existed, so an emitter that sets none of them behaves exactly as it always has.

		// THE PROJECTION CONE. 360 = throws everywhere, which is a flame. Narrower and `cone_facing_degrees`
		// says which way, measured in SCREEN degrees (0 = right, 90 = down) because that is the space the
		// ground pool is drawn in - a world-space angle would need converting at every draw and would read
		// wrong on an isometric floor. `cone_softness` is how defined the edge is: 0 washes, 1 has a rim.
		float cone_degrees = 360.0f;
		float cone_facing_degrees = 90.0f;
		float cone_softness = 0.45f;

		// THE HALO in the air around the source, as distinct from the pool on the ground. Zero radius takes
		// the built-in size; the tint falls back to `tint` unless the fitting authored its own, which is what
		// lets a lamp glow near-white while casting warm.
		float halo_radius = 0.0f;
		color halo_tint{0, 0, 0, 0}; // alpha 0 = not authored, follow `tint`
	};

	// The frame's emitters, in one place, in draw order.
	//
	// Deliberately a per-FRAME collection rather than a registry of persistent lights: almost every emitter is
	// transient (an effect lives for a few hundred ms) or derived from something that moves, so ownership
	// elsewhere and a push each frame is both simpler and impossible to leave stale. The vector's capacity
	// survives between frames, so the steady state allocates nothing.
	class light_controller
	{
	public:
		// Drops the previous frame's emitters, keeping the capacity.
		void begin_frame()
		{
			m_emitters.clear();
			m_path_points.clear();
		}

		void push(const light_emitter& emitter)
		{
			if (emitter.intensity > 0.0f)
			{
				m_emitters.push_back(emitter);
			}
		}

		// Copies a path's points into the shared buffer and fills in the emitter's window onto them. Call
		// BEFORE push - the emitter is copied by value, so the indices have to be set first.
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

		// Orders the emitters the way the world pass orders its sprites, so the two can be walked together.
		// STABLE, because emitters pushed at the same depth were pushed in a meaningful order (an object's
		// lamp heads, a spell's layers) and re-ordering them would change which one lands on top.
		void finish()
		{
			std::ranges::stable_sort(m_emitters, [](const light_emitter& a, const light_emitter& b)
			{
				if (a.depth_tile_y != b.depth_tile_y) { return a.depth_tile_y < b.depth_tile_y; }
				return a.depth_tile_x < b.depth_tile_x;
			});
		}

		[[nodiscard]] std::span<const light_emitter> emitters() const { return m_emitters; }
		[[nodiscard]] std::size_t count() const { return m_emitters.size(); }
		[[nodiscard]] bool empty() const { return m_emitters.empty(); }

	private:
		std::vector<light_emitter> m_emitters;
		// Every path emitter's points, back to back. Held here rather than on the emitter so the emitter stays
		// a trivially copyable value the sort can move around freely.
		std::vector<world_point> m_path_points;
	};

} // namespace hb::client
