#pragma once

#include "renderer.h" // color

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <unordered_map>
#include <vector>

namespace hb::client::light_emitters
{

	// Data-driven object-mounted lights (data/light_emitters.json), keyed by object display id ("object_id")
	// or by ground-tile id ("tile_id") for torch art baked into map tiles. Radii are authored in TILES.

	// A flame's default colour, warm enough to out-argue the moon's blue floor; pulled a quarter back to
	// neutral once the beam tier concentrated it (user 2026-07-29: "the tint is a bit much now").
	inline constexpr color flame_tint_default{255, 176, 105, 255};
	inline constexpr float flame_flicker_default = 0.10f;
	// THE FLICKER CEILING: at 1.0 the noise trough puts the lamp OUT (it does not invert) while the shadow pass
	// still casts from it; 0.75 leaves a flame guttering at 0.25 of its brightness.
	inline constexpr float flame_flicker_max = 0.75f;
	// THE BRIGHTNESS CEILING, a COST bound: brightness is spent as additive draws, linearly (12 draws per head
	// here, 18 at the flicker peak). 4x the 1.0 reference leaves headroom and also pins an infinity.
	inline constexpr float flame_brightness_max = 4.0f;

	// The cone's authored range: a sliver at least, and 360 = throws everywhere (the bare flame).
	inline constexpr float cone_degrees_min = 1.0f;
	inline constexpr float cone_degrees_full = 360.0f;
	// The shortest flame period a fitting may author, seconds.
	inline constexpr float flicker_seconds_min = 0.02f;
	// An authored tint carries rgb only; it is always opaque.
	inline constexpr std::uint8_t authored_tint_alpha = 255;

	// One light on an object. Positions are ART-LOCAL px from the frame's top-left: (x, y) inside the glass
	// head, (ambient_x, ambient_y) the pool's authored centre. The pool is an ellipse in world px (x wide).
	struct light_source_def
	{
		int x = 0;
		int y = 0;
		int ambient_x = 0;
		int ambient_y = 0;
		float ambient_radius_x = 0.0f;
		float ambient_radius_y = 0.0f;
		// 1.0 = the reference lamp. Bounded above at load, not below: a negative value is simply unlit.
		float brightness = 1.0f;
		color tint = flame_tint_default;
		// fraction of intensity the flame wobbles (+/-), clamped to flame_flicker_max at load
		float flicker = flame_flicker_default;

		// --- the fitting; all optional, defaulting to the bare flame that shipped before it existed.

		// THE PROJECTION CONE, on screen (0 = right, 90 = down); 360 throws everywhere. `cone_softness`:
		// 0 a soft wash, 1 a defined beam.
		float cone_degrees = cone_degrees_full;
		float cone_facing_degrees = 90.0f;
		float cone_softness = 0.45f;

		// THE HALO around the source, apart from the ground pool: zero radius takes the built-in size, and an
		// unauthored tint follows `tint`.
		float halo_radius = 0.0f;
		bool halo_tint_authored = false;
		color halo_tint = flame_tint_default;

		// THE FLAME'S RESTLESSNESS: the fittings never swing (user); the aim drifts `flicker_sway_degrees`
		// either side of the cone facing, over a period of `flicker_seconds` (slow reads as fire, fast as strobe).
		float flicker_sway_degrees = 0.0f;
		float flicker_seconds = 0.55f;
	};

	// All lights mounted on one object or tile (the triple lamp post carries three).
	struct object_lights
	{
		std::uint16_t display_id = 0;
		std::vector<light_source_def> sources;
	};

	// The process-wide store the loaders fill.
	struct emitter_store
	{
		std::unordered_map<std::uint16_t, object_lights> by_display_id;
		std::unordered_map<std::uint16_t, object_lights> by_tile_id;
	};

	// Parse light_emitters.json into the process-wide store. Returns false when the file is missing or
	// unparseable - callers may treat that as non-fatal (the world simply has no object lights).
	[[nodiscard]] bool load(const std::filesystem::path& emitters_file);

	// Same, from already-read bytes (the .hba data entry). Empty bytes are treated as a load failure.
	[[nodiscard]] bool load(std::span<const std::uint8_t> bytes);

	// The lights of an object display, or nullptr when it carries none.
	[[nodiscard]] const object_lights* find(std::uint16_t display_id);

	// The lights of a ground-tile id (wall/torch art baked into blocking tiles), or nullptr. No caller yet: the
	// tile entries are authored and loaded, but the map loader does not query them (tile lights are not wired).
	[[nodiscard]] const object_lights* find_tile(std::uint16_t tile_id);

	// True when at least one tile id carries lights - lets the map loader skip its grid scan entirely. No caller
	// yet, for the same reason as find_tile.
	[[nodiscard]] bool any_tile_lights();

	[[nodiscard]] std::size_t size();

} // namespace hb::client::light_emitters
