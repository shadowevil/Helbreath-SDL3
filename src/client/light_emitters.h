#pragma once

#include "renderer.h" // color

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client::light_emitters
{

	// Data-driven fixture lights (data/light_emitters.json, plans/completed/tile_lighting.md sect. 3). An entry is keyed by
	// an object display id ("object_id"), a ground-tile id on every map ("tile_id"), or one spot on one map ("map" +
	// "tile_x"/"tile_y"); the map spot wins over a tile light at its cell. The pool radii are authored in TILES;
	// `halo_radius` is in world px.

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
	// The highest animation frame a `frames` override may name: a cost bound on the resolved table.
	inline constexpr int frame_override_max = 255;
	// How a load from the archive's own copy names its source in the log and the bridge reply.
	inline constexpr std::string_view archive_source_label = "light_emitters.json (archive)";
	// Every ground-tile id fits 16 bits, so one flag per id is the scan's whole lookup table.
	inline constexpr std::size_t tile_id_count = 65536;

	// One light. Positions are px from the art's top-left (an object's frame, a tile's cell): (x, y) is the flame,
	// (ambient_x, ambient_y) the pool's authored centre. The pool is an ellipse in world px (x wide).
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

		// THE HALO around the source, apart from the ground pool: `halo_radius` is in world px (not tiles); zero takes
		// the built-in 46 px, and an unauthored tint follows `tint`.
		float halo_radius = 0.0f;
		bool halo_tint_authored = false;
		color halo_tint = flame_tint_default;

		// THE FLAME'S RESTLESSNESS: the fittings never swing (user); the aim drifts `flicker_sway_degrees`
		// either side of the cone facing, over a period of `flicker_seconds` (slow reads as fire, fast as strobe).
		float flicker_sway_degrees = 0.0f;
		float flicker_seconds = 0.55f;

		// --- the ground pool and the rules (decisions 12-13); every default is what shipped before.

		// The pool's own strength (`pool_brightness`): it owns the beam rung and the shadow claim. Default brightness.
		float pool_brightness = 1.0f;
		bool pool_rim = true;          // false = one soft tier, no beam rim (light_emitter::hard_edged)
		bool casts_shadows = true;     // light_emitter::produces_shadows
		bool hidden_by_sprites = true; // the pool's depth compare (light_emitter::occludable)
		// Tile and map lights: the row, in tiles from the anchor tile, a sprite must stand south of to be in front.
		std::optional<int> depth_row;
	};

	// One authored light and its per-frame overrides, resolved at load: `frames[n]` is the whole light for
	// animation frame n (counted from the animation's first cell); past the table, the light as written.
	struct authored_light
	{
		light_source_def light;
		std::vector<light_source_def> frames;

		[[nodiscard]] const light_source_def& at_frame(std::size_t frame) const
		{
			return frame < frames.size() ? frames[frame] : light;
		}
	};

	// All lights on one object, tile or map spot (the triple lamp post carries three; an empty map spot is "off").
	struct object_lights
	{
		std::uint16_t display_id = 0; // the object or tile id; 0 for a map spot
		std::vector<authored_light> sources;
	};

	// One `map` entry: a cell on a named map, and what it lights there.
	struct map_spot
	{
		int tile_x = 0;
		int tile_y = 0;
		object_lights lights;
	};

	// The process-wide store a load swaps in whole.
	struct emitter_store
	{
		std::unordered_map<std::uint16_t, object_lights> by_display_id;
		std::unordered_map<std::uint16_t, object_lights> by_tile_id;
		std::unordered_map<std::string, std::vector<map_spot>> by_map;
		// one flag per tile id (1 = has lights), so the map scan never hashes; empty when no tile carries lights
		std::vector<std::uint8_t> lit_tiles;
	};

	// What a load did: the counts, and every entry or key it skipped or warned about (also logged).
	struct load_report
	{
		bool ok = false;
		std::string source;
		std::size_t objects = 0;
		std::size_t tiles = 0;
		std::size_t map_spots = 0;
		std::size_t lights = 0;
		std::size_t skipped = 0;
		std::vector<std::string> warnings;
		std::string error; // non-empty when the document itself could not be read; the previous store is kept
	};

	// Parse light_emitters.json bytes into a fresh store and swap it in only on success; a malformed entry or light
	// is skipped with a warning, never failing the file. On failure the previous store stays.
	load_report load(std::span<const std::uint8_t> bytes, std::string_view source_label);

	// The lights of an object display, or nullptr when it carries none.
	[[nodiscard]] const object_lights* find(std::uint16_t display_id);

	// The lights of a ground-tile id, or nullptr.
	[[nodiscard]] const object_lights* find_tile(std::uint16_t tile_id);

	// True when at least one tile id carries lights - lets the map loader skip its grid scan entirely.
	[[nodiscard]] bool any_tile_lights();

	// The flag table behind find_tile (index = tile id); empty when any_tile_lights() is false.
	[[nodiscard]] std::span<const std::uint8_t> lit_tile_flags();

	// The `map` entries naming this map (empty when none).
	[[nodiscard]] std::span<const map_spot> spots_on(std::string_view map_name);

	// Bumped by every successful load, so a holder of store pointers knows to rebuild (the live reload).
	[[nodiscard]] std::uint32_t generation();

} // namespace hb::client::light_emitters
