#pragma once

#include "graphics_settings.h" // shadow_mode
#include "sprite.h"

#include "shared/game/pak.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <vector>

namespace hb::client
{

class renderer;

// Tunable geometry of the projected ground shadow (the "lay-down" of the upright sprite onto the
// isometric ground). Per unit of pixel HEIGHT above the contact line:
//   shear  - how far LEFT the shadow leans (the light's horizontal direction).
//   squash - how far UP it compresses (the band height; the vertical foreshortening).
// And independent of height:
//   skew   - the ISOMETRIC tilt of the contact line: a pixel's horizontal offset from the foot also
//            shifts it vertically, so the base follows the iso ground's diagonal instead of a flat
//            horizontal line. ~0.5 matches a 2:1 iso ground.
//   darkness - ground darkening at full coverage (0..1; 0.75 reproduces the 1999 ~25% darken).
// The defaults are the current in-world look; the shadow tuner overrides them per object to find the
// right values empirically.
struct shadow_params
{
	// Base geometry measured from the original's baked shadows (tree object overlaid on its TreeShadows
	// pair, centroid-matched): 0.42x height foreshorten + 0.25 left shear = a 30.8-degree lay-down off
	// vertical. User asked for 25 degrees MORE to the left, keeping the measured foreshorten, so the lean
	// is 55.8 degrees off vertical: shear = 0.42 * tan(55.8deg) = 0.617.
	float shear = 0.617f;
	float squash = 0.42f;
	float skew = 0.0f;
	float darkness = 0.75f;
};

inline constexpr shadow_params default_shadow_params{};

// Builds and caches projected shadows for a set of source sprite sheets (objects.pak, a body pak),
// reproducing the original client's PutShadowSprite. Each opaque source pixel (ix, iy) of a frame of
// height szy is placed at the screen offset (relative to the draw anchor, where the sprite's own pivot
// already lands its foot):
//
//     x += pivot_x + ix + (iy - szy)/3   // a left-lean shear: the top rows lean left, the foot does not
//     y  = pivot_y + (iy + 2*szy)/3      // a 3:1 vertical squash: the silhouette collapses into a band
//                                        // sitting directly under the feet
//
// so the shadow's BASE coincides with the caster's foot anchor by construction (base connects to base).
// The geometry is identical to the original; the one deliberate difference is sampling density: the
// original darkened only every third source row (`iy += 3`) as a fill-rate shortcut, which subsamples
// thin features into dashed, scribbly shadows for sparse/skeletal objects. Because we pre-bake we sample
// EVERY source row and OR each group of three into one squashed shadow row (the true 3:1 downsample),
// so sparse objects read as solid shadows, not dashes. The shadow is drawn as a pure-black sprite whose per-pixel alpha is the
// silhouette coverage scaled to ~0.75, so the standard over-blend darkens the ground to ~0.25 - bit-for
// -intent identical to the 1999 `(dst & mask) >> 2`.
//
// The per-mode "contact-hardening" blur softens only the far tip: the blur radius ramps from 0 at the
// base (the contact point at the feet stays sharp) up to the mode's maximum at the tip. crisp = no blur.
//
// Lazy + cached: a shadow texture is built on the first draw of a (sheet, frame) and memoized. A mode
// change is noticed on the next draw and drops the cache so it rebuilds for the new mode - only the
// shadows actually on screen pay the rebuild, so the live toggle stays smooth.
class shadow_caster
{
public:
	// Decodes pak_path's sprites into resident CPU alpha masks (one per pak sprite). The sheet index here
	// IS the pak sprite index - the same index the matching sprite_collection draws by - so the caller
	// asks for a shadow by the same (sheet, frame) it draws the sprite by. Returns false (logged) on
	// failure, leaving the caster unloaded (every draw then a safe no-op).
	[[nodiscard]] bool load(const std::filesystem::path& pak_path);

	// Draws the shadow for source (sheet, frame) at the caster's foot anchor (sx, sy) - the SAME (x, y)
	// the sprite is drawn at - building and caching it for the current mode on first use. A no-op when the
	// mode is off, the sheet/frame is out of range, or the projected silhouette is empty.
	void draw(renderer& target, shadow_mode mode, std::size_t sheet, std::size_t frame, int sx, int sy);

	[[nodiscard]] bool is_loaded() const
	{
		return !m_sheets.empty();
	}

private:
	// One source sheet's resident alpha (its colorkey already baked to alpha 0) plus its frame table.
	struct alpha_sheet
	{
		int width = 0;
		int height = 0;
		std::vector<std::uint8_t> alpha; // width*height, the sheet's alpha channel (0 = clear, 255 = solid)
		std::vector<hb::shared::pak::sprite_frame> frames;
	};

	// Builds the shadow sprite for (sheet, frame) under m_cache_mode, inserts it into m_cache, and returns
	// a pointer to it. Returns nullptr (nothing inserted) when the projected silhouette is empty.
	sprite* build(renderer& target, std::size_t sheet, std::size_t frame);

	std::vector<alpha_sheet> m_sheets;
	std::unordered_map<std::uint64_t, sprite> m_cache; // key = (sheet << 32) | frame
	shadow_mode m_cache_mode = shadow_mode::off;       // the mode m_cache holds; a change drops the cache
};

// Whether a streamed map object casts a projected shadow at all - a per-object property baked from the
// object registry CATEGORY into a generated table (object_shadow_table.h). Only upright things cast:
// category 'object' or 'tree'. Flat / structural art casts none: 'decal' (grass/flowers/ground detail)
// and 'building' (wall/roof/floor parts), plus a flat walk-on override list (bridges/platforms) the
// generator drops. Indexed by display_id, shared by the in-world draw and the inspector so both agree.
// Regenerate the table (gen_object_shadow_table.ps1) whenever the object registry changes.
[[nodiscard]] bool object_casts_shadow(std::uint16_t display_id);

} // namespace hb::client
