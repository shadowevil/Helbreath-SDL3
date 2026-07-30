#pragma once

#include "renderer.h" // color

#include <algorithm>
#include <cstddef>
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
// arrived with its own compositing bug. One field, many emitters (design/plans/lighting-rework.md) is only
// a slogan until "an emitter" is a thing you can declare.
//
// The rule flags are the part that matters most. They exist because the exemptions were previously
// STRUCTURAL - the focus light casts no shadow because nobody added it to a list, and is never occluded
// because of where it happens to sit between two other draws. Both are invisible to a reader and both break
// silently when someone reorders a pass. Declared here, they survive a refactor.
enum class light_shape
{
	fill,  // covers the whole view: the sun and the moon, which light everything or nothing
	radial // a point with a falloff: lamps, the player's focus light, most effects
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
	color tint{255, 255, 255, 255};
	float intensity = 1.0f;

	// THE RULES. Declared rather than enforced by where the draw happens to sit.
	bool casts_shadow = true;  // false for anything artificial - it lights, but nothing should fall from it
	bool occludable = true;    // false = clouds, canopies and roofs never stand between this and the ground
	bool weather_dimmed = true; // false = an overcast does not touch it, because it is not in the sky

	// Whether this light lands on the ground with a BOUNDARY. True for anything modelling a real source,
	// which is what lets its falloff harden as it burns harder (glow_power_for, in_game_screen.cpp - the
	// edge is derived from intensity, never authored). False for an illumination that is a gradient by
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
	void begin_frame() { m_emitters.clear(); }

	void push(const light_emitter& emitter)
	{
		if (emitter.intensity > 0.0f)
		{
			m_emitters.push_back(emitter);
		}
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
};

} // namespace hb::client
