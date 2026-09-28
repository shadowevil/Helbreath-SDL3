#pragma once

#include "renderer.h" // color

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace hb::client::light_emitters
{

	// Data-driven object-mounted light sources (stage/client/data/light_emitters.json). Entries are
	// keyed by object display id ("object_id") OR by ground-tile id ("tile_id") - some wall/torch art is
	// baked into blocking map TILES rather than streamed objects, and those glow through the same table.
	// The glass lamp posts were the first; lights are authored in data so new ones never need code.
	// Radii arrive in TILES in the file and are converted to world pixels at load.

	// Every flame light shares these unless its JSON entry overrides them.
	// A flame's colour, still warmer than a flame photographs, because it is not competing on its own: at night
	// the moon lays a flat blue floor (~47,56,83) over everything, and a lamp's warmth has to out-argue that
	// before any hue reaches the eye.
	// It was pushed a good deal further once - 255,150,55 - and that was right for the ground light of the
	// time, ONE wide soft pool whose tint had to survive being spread across 15 tiles. The beam tier now lands
	// the same light in a fraction of that area, and a hue tuned for the thin version came out far too strong
	// concentrated (user, 2026-07-29: "the tint is a bit much now"), so it comes back a quarter of the way to
	// neutral. The lesson is worth keeping: tint strength is not independent of how tightly the light is
	// focused, and retuning one without the other will overshoot again.
	inline constexpr color flame_tint_default{255, 176, 105, 255};
	inline constexpr float flame_flicker_default = 0.10f;
	// THE FLICKER CEILING, and it is a real ceiling rather than tidiness. `flicker` scales flame_noise (in
	// in_game_screen.cpp), whose three weights are 0.64 + 0.25 + 0.11 = 1.0 exactly, so |noise| can never
	// exceed 1.0 and its measured trough is -0.997936. The renderer builds flicker_scale as
	// 1.0 + flicker * noise. An authored 1.0, which is the natural reading of "the fraction of intensity the
	// flame wobbles either way", therefore drives that scale to ~0 at the trough (0.0021 measured): the
	// ground pool and the beam go OUT instead of dimming, and the reach collapses with them because
	// pool_reach_scale is the root of that same scale. The shadow pass meanwhile goes on reading the
	// UNFLICKERED intensity (local_shadow_claim), so the lamp keeps casting full-strength shadows from a
	// pool that is not there.
	//
	// IT DOES NOT INVERT - not at 1.0, and not above it either. An earlier version of this comment said the
	// scale went "NEGATIVE just past" the trough, and that was asserted rather than checked, so it is worth
	// being exact about both halves. At exactly 1.0 the scale cannot reach a negative number at all: the
	// weights summing to 1.0 is precisely what makes 1.0 + 1.0 * noise non-negative for every t, and past the
	// trough the value RISES again rather than crossing over. Above 1.0 the scale does go negative, and still
	// nothing inverts, because every consumer floors at zero - overdriven returns no passes for a scale <= 0,
	// the core loop never runs, the halo alpha clamps to 0, and pool_reach_scale takes sqrt of max(0, ...).
	// So the price of going past 1.0 is that the lamp is fully OFF across a widening slice of every cycle,
	// not that it burns backwards.
	//
	// The bound is 0.75 rather than "a hair under 1.0" because the ceiling has to leave a flame that still
	// reads as a flame: at 0.75 the trough sits at 0.2515 of the authored brightness, which is a lamp
	// guttering hard, where anything approaching 1.0 reads as a lamp being switched on and off.
	//
	// On the parse side this key had no bound at all, which is how an out-of-range value reached the
	// renderer. The other optional keys are each clamped or floored (cone_degrees, cone_softness,
	// halo_radius, flicker_sway_degrees, flicker_seconds); the one that is deliberately left open is
	// cone_facing_degrees, and it is left open because it is a BEARING - every value names a real direction,
	// so there is nothing to clamp it to.
	inline constexpr float flame_flicker_max = 0.75f;

	// THE BRIGHTNESS CEILING. Unlike the flicker bound above, this one is not about how the light LOOKS -
	// any value here is a legible lamp - it is about what the light COSTS, which is why it is easy to miss.
	// Brightness lands on the emitter as `intensity`, and its consumers spend it as repeated ADDITIVE DRAWS
	// rather than as a number: the visible-source core spends source_core_alpha * source_core_overdrive *
	// intensity in whole 255-sized passes (the `core_total` loop in in_game_screen.cpp), and the pool's field
	// and beam tiers each ceil their own share of it into passes (overdriven, same file). Counted over those
	// sites, one lit head costs 5 draws at the reference lamp and 7 at the flicker peak; at this ceiling it
	// costs 12 and 18. The relationship is LINEAR with no term that saturates - about 2.2 more draws per unit
	// of brightness, 3.9 at the flicker peak - so an authored 100 is 226 draws for one head, 396 at the peak,
	// and the three-headed plaza post carries three heads.
	//
	// 4.0 is headroom rather than a look. 1.0 is the reference lamp - the struct default below and the data
	// file's own schema note both define it that way - and every fitting in the last copy of
	// light_emitters.json committed loose (before it moved inside tiles.hba) ran 0.7 to 1.0. Four times the
	// reference therefore leaves room for something genuinely meant to burn harder - a bonfire, a forge -
	// without re-authoring anything that exists, while a typo'd 100 or 1e9 cannot cost the frame. Raise it if
	// a real fitting ever needs more; the price above is the whole argument, so raise it knowingly.
	//
	// It also pins an infinity, and that is the part worth keeping rather than the tidiness: `core_total`
	// counts down by subtracting 255.0, which never lowers an infinity, so an infinite brightness would spin
	// that loop forever rather than merely drawing too much.
	inline constexpr float flame_brightness_max = 4.0f;

	// One light on an object. Both positions are ART-LOCAL, in pixels from the drawn frame's top-left:
	// the emitter (x, y) sits inside the glass head; the ambient pool centers at (ambient_x, ambient_y) -
	// authored data, usually the ground at the post's base, never inferred from the art. The pool is an
	// ellipse, radii in world pixels (x is the wide axis).
	struct light_source_def
	{
		int x = 0;
		int y = 0;
		int ambient_x = 0;
		int ambient_y = 0;
		float ambient_radius_x = 0.0f;
		float ambient_radius_y = 0.0f;
		// intensity multiplier; 1.0 = the reference lamp look. Bounded ABOVE at load (flame_brightness_max)
		// and deliberately NOT below: a negative value does not invert a lamp, because light_controller::push
		// only stores an emitter whose intensity is > 0 and the visible-source pass tests it again before
		// drawing. A negative authored brightness therefore yields no light at all, exactly as 0.0 does, so a
		// floor here would clamp one way of writing "unlit" into another and change nothing on screen.
		float brightness = 1.0f;
		color tint = flame_tint_default;
		// fraction of intensity the flame wobbles (+/-). Authored values are clamped to flame_flicker_max at
		// load - see that constant: 1.0 does not mean "wobbles the whole way", it means "goes out".
		float flicker = flame_flicker_default;

		// --- THE FITTING, not just the flame. Everything below is OPTIONAL and defaults to the behaviour
		// --- that shipped before it existed, so an entry authored without any of it loads unchanged.

		// THE PROJECTION CONE. A real fitting throws light somewhere: a wall torch throws out from its wall, a
		// hooded lamp throws down. `cone_degrees` at the default 360 means "throws everywhere", which is the
		// bare flame every entry was authored as. Narrower than that and `cone_facing_degrees` says which way -
		// measured on screen, 0 = right, 90 = down, so it reads off the isometric view rather than world axes.
		float cone_degrees = 360.0f;
		float cone_facing_degrees = 90.0f;
		// How sharply the cone stops at its edge, 0 = a soft wash that merely favours one direction, 1 = a
		// defined beam with a visible edge. A cone with no softness at all reads as a drawn wedge.
		float cone_softness = 0.45f;

		// THE HALO: the glow hanging in the air AROUND the source, as opposed to the pool it throws on the
		// ground. They are different things and were sharing one tint - a flame's own glow is hotter and
		// tighter than the light it casts, and tying them meant warming the halo also warmed the whole street.
		// Radius is in world px; zero takes the built-in size the lamp cores already use.
		float halo_radius = 0.0f;
		// Null tint = follow `tint`. Authored, it wins - which is what lets a lamp cast warm while its glass
		// head glows near-white.
		bool halo_tint_authored = false;
		color halo_tint = flame_tint_default;

		// THE FLAME'S OWN RESTLESSNESS. Nothing here moves the EMITTER: these fittings are bolted to posts and
		// walls and none of them swing (user). What moves is the light a flame throws - it gutters, so its
		// brightness varies slightly and the direction it favours drifts a little around where it is aimed.
		//
		// `flicker` above is the intensity half, as a fraction (0.1 = +/-10%). This is the AIM half, in
		// degrees of drift either side of cone_facing_degrees. It does nothing on a light with no cone, since
		// a light thrown in every direction has no aim to shift.
		float flicker_sway_degrees = 0.0f;
		// The flame's period - how long one full cycle of its slowest wave takes. Slower than a first guess
		// suggests: driven fast it reads as a lamp being strobed rather than as fire, and the eye wants the
		// light to DRIFT between levels rather than snap between them.
		float flicker_seconds = 0.55f;
	};

	// All lights mounted on one object or tile (the triple lamp post carries three).
	struct object_lights
	{
		std::uint16_t display_id = 0;
		std::vector<light_source_def> sources;
	};

	// Parse light_emitters.json into the process-wide store. Returns false when the file is missing or
	// unparseable - callers may treat that as non-fatal (the world simply has no object lights).
	[[nodiscard]] bool load(const std::filesystem::path& emitters_file);

	// Same, from already-read bytes (the .hba data entry). Empty bytes are treated as a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The lights of an object display, or nullptr when it carries none.
	[[nodiscard]] const object_lights* find(std::uint16_t display_id);

	// The lights of a ground-tile id (wall/torch art baked into blocking tiles), or nullptr.
	[[nodiscard]] const object_lights* find_tile(std::uint16_t tile_id);

	// True when at least one tile id carries lights - lets the map loader skip its grid scan entirely.
	[[nodiscard]] bool any_tile_lights();

	[[nodiscard]] std::size_t size();

} // namespace hb::client::light_emitters
