#pragma once

#include "graphics_settings.h" // shadow_mode
#include "sprite.h"

#include "shared/game/sprite_sheet.h"
#include "shared/game/tile_geometry.h"
#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class asset_archives;
	struct loaded_sprite;
	class renderer;

	// Per-caster ground projection: the screen displacement of a caster pixel per unit of its HEIGHT above the
	// contact line (+y down), plus a strength. Applied at draw time, so a moving light costs no rebuild.
	struct shadow_projection
	{
		float x_per_height = 0.0f;
		float y_per_height = 0.0f;
		float strength = 1.0f; // 0..1 opacity scale (fades as the light sinks / the cast stretches out)
	};

	// The 1999 fixed look, measured from the original's baked shadows (0.42 foreshorten, user-tuned lean
	// 0.42 * tan(55.8deg) = 0.617). No caller: kept as the CALIBRATION REFERENCE for the live sun.
	inline constexpr shadow_projection default_shadow_projection{-0.617f, -0.42f, 1.0f};

	// Ground darkening at full coverage (0..1; 0.75 reproduces the 1999 ~25% darken).
	inline constexpr float shadow_darkness = 0.75f;

	// The bake's vertical collapse (the measured 1999 foreshorten); draw() rescales the band to the live
	// projection, which stays near 1:1 except at extreme dawn/dusk stretches.
	inline constexpr float shadow_canonical_squash = 0.42f;

	// Where a caster's draw anchor sits on its ground, which decides the column band build() scans for the
	// CONTACT row: map objects anchor at their tile's LEFT edge, entities at their foot CENTER.
	enum class shadow_anchor
	{
		foot_center,
		tile_left,
	};

	// Per-caster overrides of the BAKED band, in the frame's own rows (data/object_shadows.json): each changes the
	// bake, so each is part of its cache key. Empty = the auto-detected look.
	struct shadow_bake_knobs
	{
		std::optional<int> contact_row; // the ground line; rows above it are the band
		std::optional<int> crop_top;    // rows above this leave the silhouette
	};

	// The LIGHT-INVARIANT shadow band (after PutShadowSprite), laid as a sheared quad at draw time. Built
	// lazily per (sheet, frame); a mode change drops the cache.
	class shadow_caster
	{
	public:
		explicit shadow_caster(shadow_anchor anchor = shadow_anchor::foot_center) : m_anchor(anchor) {}

		// Builds the resident alpha masks from an archive group, indexed as the matching sprite_collection
		// draws. False (logged) on an empty/absent group, leaving every draw a safe no-op.
		[[nodiscard]] bool load(const asset_archives& archives, std::string_view prefix);
		// The same from an already-decoded group, so a caller that holds the pixels decodes them once (HB-0173).
		[[nodiscard]] bool load_decoded(const std::vector<loaded_sprite>& sprites, std::string_view prefix);

		// The shadow of (sheet, frame) at the sprite's own (sx, sy), laid along `projection`. A no-op when the
		// mode is off, the strength is zero, the index is out of range, or the silhouette is empty. `sink_px` > 0: the
		// caster stands that deep in snow, so the band pivots at the snow surface and drops the rows below it.
		void draw(renderer& target, shadow_mode mode, std::size_t sheet, std::size_t frame, int sx, int sy,
		          const shadow_projection& projection, const shadow_bake_knobs& knobs = {}, int sink_px = 0);

		// THE UPRIGHT SILHOUETTE of (sheet, frame) at the sprite's own (sx, sy): a flat WHITE footprint the
		// caller tints (a shadow-mask hole, a depth stamp). Additive status overlays pass `blend` additive.
		void draw_silhouette(renderer& target, std::size_t sheet, std::size_t frame, int sx, int sy,
		                     const color& tint, tint_blend blend = tint_blend::alpha);
		// Silhouettes built from here on are hard-edged: a pixel is fully in (alpha at least half) or out. The depth
		// stamp's dropped-item mark needs it, so every marked pixel is marked whole (HB-0745).
		void use_hard_edges() { m_hard_edges = true; }

		[[nodiscard]] bool is_loaded() const
		{
			return !m_sheets.empty();
		}

		// The resident alpha of one pixel of (sheet, frame), in the frame's own coordinates; 0 outside it or when
		// the sheet is not loaded. The see-through bubble asks whether an object's art covers a point.
		[[nodiscard]] std::uint8_t alpha_at(std::size_t sheet, std::size_t frame, int frame_x, int frame_y) const;
		// The frame record of (sheet, frame): its size and its pivot from the draw anchor; nullptr when out of range.
		[[nodiscard]] const hb::shared::sprite_sheet::sprite_frame* frame_at(std::size_t sheet, std::size_t frame) const;
		// How many frames a sheet holds (0 out of range).
		[[nodiscard]] std::size_t frame_count(std::size_t sheet) const
		{
			return sheet < m_sheets.size() ? m_sheets[sheet].frames.size() : 0;
		}

		// HB-0742: where the art touches the ground, as a mask in ANCHOR space (the grass bends away from it). The feet
		// are the solid pixels just above the contact row; a body lying down touches with all of it.
		enum class contact_extent : std::uint8_t
		{
			feet,
			whole_body,
		};
		struct contact_shape
		{
			int left = 0; // the mask's top-left, relative to the draw anchor
			int top = 0;
			int width = 0;
			int height = 0;
			int centre_x = 0;                 // the anchor's centre column, relative to the draw anchor
			std::vector<std::uint8_t> mask;   // width x height, 1 = solid
		};
		// Measured once per (sheet, frame, extent); nullptr for an empty frame. The pointer stays valid while this
		// caster lives (a test build's pivot reload drops the sheet's entries).
		[[nodiscard]] const contact_shape* contact_shape_of(std::size_t sheet, std::size_t frame,
		                                                    contact_extent extent) const;
		// Bumped whenever any caster drops contact shapes, so a holder of their pointers (grass_presses) lets go.
		[[nodiscard]] static std::uint64_t contact_generation() { return s_contact_generation; }

#ifdef DEF_CLAUDE_TESTING
		// LIVE PIVOT RELOAD (pivot_reload.h): adopt fresh pivots for ONE sheet and drop its anchor-space bakes.
		// False, changing nothing, when the frame count differs.
		bool set_pivots(std::size_t sheet_index,
		                const std::vector<hb::shared::sprite_sheet::sprite_frame>& source);

		// Drops every built band (the shadow editor changed the knobs, so the old bakes are orphaned); they
		// rebuild lazily.
		void drop_bakes();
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

		// The cached bake (its frame pivot = the image origin in anchor space) and its CONTACT row: rows above
		// are the band draw() lays along the projection, rows below draw 1:1.
		struct baked_shadow
		{
			sprite image;
			int contact_image_row = 0;
		};

		// Alpha at or above this is ground CONTACT - a solid midpoint no anti-aliased fringe can move.
		static constexpr std::uint8_t contact_alpha_threshold = 128;
		// HB-0884 (user, 2026-11-06): a standing body presses the grass with the bottom share of its silhouette's box, by
		// which side is longer: a tall one (height >= width) its bottom half, a wide one (slimes, crawlers) its bottom third
		static constexpr int tall_contact_divisor = 2;
		static constexpr int wide_contact_divisor = 3;
		// A pixel above this joins the silhouette with its own alpha as coverage, so thin edges cast part-
		// shadows (16 matches the hitmask opacity threshold).
		static constexpr std::uint8_t silhouette_min_alpha = 16;
		// Black at this alpha leaves dst * 0.252 - the 1999 `(dst & mask) >> 2`.
		static constexpr int shadow_darkness_alpha = static_cast<int>(shadow_darkness * 255.0f);
		// Maximum TIP blur radius (shadow px) per mode; it ramps from 0 at the contact point.
		static constexpr int crisp_tip_blur = 0;
		static constexpr int crisp_soft_tip_blur = 2;
		static constexpr int soft_tip_blur = 5;

		// The bakes are RGBA8.
		static constexpr std::size_t rgba_alpha_offset = 3;
		static constexpr std::uint8_t white_channel = 255;
		static constexpr std::uint8_t hard_edge_alpha = 128; // use_hard_edges: from here up a pixel is in
		static constexpr std::uint8_t hard_edge_in = 255;
		static constexpr int channel_max = 255;
		static constexpr float channel_max_f = 255.0f;
		// A cell key is (sheet << 32) | frame.
		static constexpr int cache_key_sheet_shift = 32;
		// A band key's knob field when the knob is unset (a real row is never negative).
		static constexpr int unset_knob_row = -1;
		static constexpr std::string_view band_sprite_name = "shadow";
		static constexpr std::string_view silhouette_sprite_name = "silhouette";

		[[nodiscard]] static int tip_blur_for(shadow_mode mode);
		[[nodiscard]] static std::uint64_t cache_key(std::size_t sheet, std::size_t frame);

		// A band is keyed by its cell AND the knobs that shaped its bake.
		struct band_key
		{
			std::uint64_t cell = 0;
			int contact_row = unset_knob_row;
			int crop_top = unset_knob_row;
			bool operator==(const band_key&) const = default;
		};
		struct band_key_hash
		{
			[[nodiscard]] std::size_t operator()(const band_key& key) const;
		};
		[[nodiscard]] static band_key band_key_of(std::size_t sheet, std::size_t frame,
		                                          const shadow_bake_knobs& knobs);

		// the first column of the anchor's tile-wide band, in frame space (entities centre on it, objects start at it)
		[[nodiscard]] int anchor_band_left(const hb::shared::sprite_sheet::sprite_frame& frame) const;
		// the lowest row with a solid pixel in columns [col_lo, col_hi); -1 when there is none
		[[nodiscard]] static int lowest_contact_row(const alpha_sheet& sheet,
		                                            const hb::shared::sprite_sheet::sprite_frame& frame, int col_lo,
		                                            int col_hi);
		// where the art meets its own tile: the anchor band's lowest solid row, else the whole frame's; -1 when empty
		[[nodiscard]] int detected_contact_row(const alpha_sheet& sheet,
		                                       const hb::shared::sprite_sheet::sprite_frame& frame) const;
		// a standing body's first pressing row: the bottom share of its solid silhouette at or above `contact_row`
		[[nodiscard]] static int standing_contact_top(const alpha_sheet& sheet,
		                                              const hb::shared::sprite_sheet::sprite_frame& frame, int contact_row);

		// Builds and caches the band for (sheet, frame, knobs) under m_cache_mode; nullptr when the silhouette is
		// empty.
		baked_shadow* build(renderer& target, std::size_t sheet, std::size_t frame, const shadow_bake_knobs& knobs);

		// Builds and memoizes the white silhouette; nullptr when empty. Survives a mode change, unlike m_cache.
		sprite* build_silhouette(renderer& target, std::size_t sheet, std::size_t frame);

		std::vector<alpha_sheet> m_sheets;
		std::unordered_map<band_key, baked_shadow, band_key_hash> m_cache;
		std::unordered_map<std::uint64_t, sprite> m_silhouettes; // same key; see build_silhouette
		bool m_hard_edges = false;
		struct contact_key
		{
			std::uint64_t cell = 0;
			contact_extent extent = contact_extent::feet;
			bool operator==(const contact_key&) const = default;
		};
		struct contact_key_hash
		{
			[[nodiscard]] std::size_t operator()(const contact_key& key) const;
		};
		mutable std::unordered_map<contact_key, contact_shape, contact_key_hash> m_contact_shapes; // contact_shape_of
		static inline std::uint64_t s_contact_generation = 0; // main thread only, like the shapes
		shadow_mode m_cache_mode = shadow_mode::off;             // the mode m_cache holds; a change drops it
		shadow_anchor m_anchor = shadow_anchor::foot_center;
	};

} // namespace hb::client
