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
	float brightness = 1.0f; // intensity multiplier; 1.0 = the reference lamp look
	color tint = flame_tint_default;
	float flicker = flame_flicker_default; // fraction of intensity the flame wobbles (+/-)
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
