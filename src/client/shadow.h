#pragma once

#include "graphics_settings.h" // shadow_mode
#include "sprite.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class asset_archives;
	class renderer;

	// Per-caster ground projection of an upright sprite under the world light: the screen displacement of
	// a caster pixel per unit of its HEIGHT above the contact line (+x right, +y down; the shadow lays away
	// from the light), plus a strength scale. Derived per caster from the map-anchored light_source (each
	// caster's own position relative to the light), applied at DRAW time as a sheared quad over the cached
	// light-invariant bake - so a moving/wobbling light costs no texture rebuild.
	struct shadow_projection
	{
		float x_per_height = 0.0f;
		float y_per_height = 0.0f;
		float strength = 1.0f; // 0..1 opacity scale (fades as the light sinks / the cast stretches out)
	};

	// The historical fixed look (light at the lower-right): geometry measured from the original's baked
	// shadows (0.42x height foreshorten) with the user-tuned extra left lean (0.42 * tan(55.8deg) = 0.617).
	//
	// It has NO caller today and it stays anyway: it is the CALIBRATION REFERENCE the live sun projection is
	// judged against - the numbers are measurements of the 1999 art, not a default anyone picked, and they are
	// not recoverable from anything else in the tree. (It also served the standalone dev screens, which drew
	// with no world or light; those are retired, which is why the last call site went.)
	inline constexpr shadow_projection default_shadow_projection{-0.617f, -0.42f, 1.0f};

	// Ground darkening at full coverage (0..1; 0.75 reproduces the 1999 ~25% darken).
	inline constexpr float shadow_darkness = 0.75f;

	// Bake density of the canonical band: the light-invariant bake vertically collapses the silhouette by
	// this factor (the measured 1999 foreshorten), and draw() rescales the band to the projection's actual
	// length. Keeping the bake near the common on-screen density means the draw-time stretch stays close to
	// 1:1 where it matters (linear filtering only has to work hard at extreme dawn/dusk stretches).
	inline constexpr float shadow_canonical_squash = 0.42f;

	// Builds and caches the LIGHT-INVARIANT canonical shadow band for a set of source sprite sheets
	// (objects.pak, a body pak), descended from the original client's PutShadowSprite. The bake collapses
	// the silhouette above the contact row into a vertical band (shadow_canonical_squash, sampling EVERY
	// source row and max-combining collisions so sparse objects read solid, unlike the original's dashed
	// every-third-row shortcut), keeps below-contact pixels (canopy droop, the feet's bottom edge) at their
	// natural position, and bakes the per-mode contact-hardening tip blur. The band carries NO light
	// direction: draw() lays it onto the ground as a sheared quad from the caller's shadow_projection, with
	// the contact edge pinned at the caster's anchor - so the base connects to the base for ANY light, and
	// a moving light re-uses the same cached texture. The shadow is a pure-black sprite whose per-pixel
	// alpha is coverage scaled to ~0.75, so the standard over-blend darkens the ground to ~0.25 - bit-for-
	// intent identical to the 1999 `(dst & mask) >> 2`.
	//
	// The per-mode "contact-hardening" blur softens only the far tip: the blur radius ramps from 0 at the
	// base (the contact point at the feet stays sharp) up to the mode's maximum at the tip. crisp = no blur.
	//
	// Lazy + cached: a band is built on the first draw of a (sheet, frame) and memoized. A mode change is
	// noticed on the next draw and drops the cache so it rebuilds for the new mode - only the shadows
	// actually on screen pay the rebuild, so the live toggle stays smooth.

	// Where a caster's draw anchor sits relative to the ground it stands on, which decides the column band
	// build() scans for the CONTACT row (the hinge of the projection). Map objects anchor at their tile's
	// LEFT edge (in_game_screen draws them at the tile pixel), so the object meets the ground somewhere over
	// the tile-wide band right of the anchor column. Entities anchor at their foot CENTER (the interpolated
	// render center), so the band straddles the anchor column.
	enum class shadow_anchor
	{
		foot_center,
		tile_left,
	};

	class shadow_caster
	{
	public:
		explicit shadow_caster(shadow_anchor anchor = shadow_anchor::foot_center) : m_anchor(anchor) {}

		// Builds the resident CPU alpha masks (one per group sprite) from a mounted archive group
		// ("<prefix>/NN"). The sheet index is the group's sprite index (gaps preserved as empty sheets) -
		// the same index the matching sprite_collection draws by - so the caller asks for a shadow by the
		// same (sheet, frame) it draws the sprite by. Returns false (logged) on an empty/absent group,
		// leaving the caster unloaded (every draw then a safe no-op).
		[[nodiscard]] bool load(const asset_archives& archives, std::string_view prefix);

		// Draws the shadow for source (sheet, frame) at the caster's foot anchor (sx, sy) - the SAME (x, y)
		// the sprite is drawn at - laying the cached canonical band onto the ground along `projection`
		// (building and caching the band for the current mode on first use). A no-op when the mode is off,
		// the projection strength is zero, the sheet/frame is out of range, or the silhouette is empty.
		void draw(renderer& target, shadow_mode mode, std::size_t sheet, std::size_t frame, int sx, int sy,
		          const shadow_projection& projection);

		// THE UPRIGHT SILHOUETTE of (sheet, frame), drawn at the same (sx, sy) the sprite itself is drawn at,
		// in `tint`. Unlike the shadow band this is neither squashed nor sheared - it is the sprite's own
		// footprint on screen, at its own size and pivot.
		//
		// It exists because a shadow now lives in the LIGHT buffer, which multiplies over everything a pixel
		// might contain, so a caster's own shadow band - anchored at its own contact row - darkened the caster
		// standing on it. Punching the sprites out of the shadow field needs a mask of where the sprites are,
		// and nothing else can produce one: every draw the renderer offers TINTS, and a tint multiplies, so
		// stamping the real sprite writes dark wherever its art is dark. Only a flat bake gives flat coverage.
		//
		// Baked WHITE so the caller decides what it means - white to punch a hole in the shadow field, and
		// anything else if a later pass wants the same footprint for a different purpose (the depth stamp
		// wants exactly this geometry, carrying a depth value instead of a mask).
		//
		// `blend` is how that colour meets the pixels already there. The masks and the depth stamp want
		// alpha-over (the default). An ADDITIVE status overlay - Berserk, Invisibility - wants the same
		// geometry to only ever brighten, so the armour under it keeps its own shading instead of being
		// flattened toward a flat cutout the way a strong alpha tint does.
		void draw_silhouette(renderer& target, std::size_t sheet, std::size_t frame, int sx, int sy,
		                     const color& tint, tint_blend blend = tint_blend::alpha);

		[[nodiscard]] bool is_loaded() const
		{
			return !m_sheets.empty();
		}

#ifdef DEF_CLAUDE_TESTING
		// LIVE PIVOT RELOAD (pivot_reload.h, debug builds only): adopt fresh pivots for ONE source sheet and
		// drop every bake derived from it. Both halves are required. The alpha masks are untouched, but a
		// band and a silhouette are both measured in ANCHOR space (contact row = pivot_y + the row the art
		// meets the ground on), so a cached one built around the old pivot would leave the shadow standing
		// where the art used to be. Frame count must match; false, changing nothing, when it does not.
		bool set_pivots(std::size_t sheet_index,
		                const std::vector<hb::shared::sprite_sheet::sprite_frame>& source);
#endif

	private:
		// One source sheet's resident alpha (its colorkey already baked to alpha 0) plus its frame table.
		struct alpha_sheet
		{
			int width = 0;
			int height = 0;
			std::vector<std::uint8_t> alpha; // width*height, the sheet's alpha channel (0 = clear, 255 = solid)
			std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		};

		// The cached light-invariant bake: the band texture (its frame pivot = the image origin in anchor
		// space) plus where the CONTACT line sits inside the image - rows above it are the band draw() lays
		// along the projection; rows below it are on-the-ground content drawn 1:1 at natural position.
		struct baked_shadow
		{
			sprite image;
			int contact_image_row = 0;
		};

		// Builds the canonical band for (sheet, frame) under m_cache_mode, inserts it into m_cache, and
		// returns a pointer to it. Returns nullptr (nothing inserted) when the silhouette is empty.
		baked_shadow* build(renderer& target, std::size_t sheet, std::size_t frame);

		// Builds the upright white silhouette for (sheet, frame) and memoizes it. Returns nullptr when the
		// frame is empty. Independent of shadow_mode - a footprint is a footprint, so unlike m_cache this one
		// survives a mode change.
		sprite* build_silhouette(renderer& target, std::size_t sheet, std::size_t frame);

		std::vector<alpha_sheet> m_sheets;
		std::unordered_map<std::uint64_t, baked_shadow> m_cache; // key = (sheet << 32) | frame
		std::unordered_map<std::uint64_t, sprite> m_silhouettes; // same key; see build_silhouette
		shadow_mode m_cache_mode = shadow_mode::off;             // the mode m_cache holds; a change drops it
		shadow_anchor m_anchor = shadow_anchor::foot_center;
	};

	// Whether a streamed map object casts a projected shadow at all - a per-object property baked from the
	// object registry CATEGORY into a generated table (object_shadow_table.h). Only upright things cast:
	// category 'object' or 'tree'. Flat / structural art casts none: 'decal' (grass/flowers/ground detail)
	// and 'building' (wall/roof/floor parts), plus a flat walk-on override list (bridges/platforms) the
	// generator drops. Indexed by display_id, shared by the in-world draw and the inspector so both agree.
	// Regenerate the table (gen_object_shadow_table.ps1) whenever the object registry changes.
	[[nodiscard]] bool object_casts_shadow(std::uint16_t display_id);

} // namespace hb::client
