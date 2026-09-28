#pragma once

#include "renderer.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/claude_testing.h"

#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	// A loaded sprite: one GPU texture (the sheet) plus its frame table. Draw positions
	// apply the frame pivot exactly like the original's PutSpriteFast (dest = x + pivot).
	//
	// A default-constructed sprite is the EMPTY sprite: every draw is a safe no-op and
	// frame queries return zeros - missing assets degrade to invisible, never to a crash.
	// Out-of-range frame indices report once per frame index, then no-op.
	class sprite
	{
	public:
		sprite() = default;
		sprite(std::string name, std::unique_ptr<texture> sheet,
		       std::vector<hb::shared::sprite_sheet::sprite_frame> frames);

		void draw(renderer& target, std::size_t frame_index, int x, int y);
		void draw_tinted(renderer& target, std::size_t frame_index, int x, int y, const color& tint);
		// additively blended (glow / motion trail, e.g. the dash afterimage); tint.a scales intensity
		void draw_tinted_additive(renderer& target, std::size_t frame_index, int x, int y, const color& tint);

		// Draws the frame scaled into a destination rectangle (the minimap's live-atlas tier). The pivot
		// is ignored - tiles have none.
		void draw_scaled(renderer& target, std::size_t frame_index, const rect& dest);

		// Draws the frame as a full-window backdrop with a "cover" fit: scaled to fill the WHOLE output
		// while preserving the frame's aspect, center-cropped via the SOURCE rect (no off-screen overdraw).
		// A 16:9 source shows whole on a 16:9 display, its central 4:3 region on a 4:3 display, and a central
		// horizontal band on an ultrawide display. Bypasses the 4:3 logical view (draws in output space), so
		// the screen's UI is drawn over it afterward in the 4:3 view. The pivot is ignored.
		void draw_screen_cover(renderer& target, std::size_t frame_index);

		// Draws the frame REPEATED (tiled) to fill a destination rectangle, clipping any partial tile at
		// the right/bottom edge to the rect. The pivot is ignored. Use for a stretchable strip whose
		// texture must keep its native scale (e.g. a panel header's parchment middle) rather than be
		// smeared by scaling.
		void draw_tiled(renderer& target, std::size_t frame_index, const rect& dest);

		// Draws the frame rotated `angle_degrees` clockwise about its center, placed so its center sits at
		// (center_x, center_y). The pivot is ignored. For small rotating markers (the minimap facing arrow).
		void draw_rotated(renderer& target, std::size_t frame_index, int center_x, int center_y,
		                  double angle_degrees);

		// Draws the frame scaled into `dest`, modulated by `tint` (rgb + alpha). The pivot is ignored. For
		// semi-transparent panel fills and tinted, stretchable glow slices.
		void draw_tinted_scaled(renderer& target, std::size_t frame_index, const rect& dest, const color& tint);

		// Same as draw_tinted_scaled but ADDITIVELY blended - a stretched glow of the frame's own art (e.g. a
		// pulsing button that brightens in its exact silhouette). tint.a scales intensity.
		void draw_tinted_scaled_additive(renderer& target, std::size_t frame_index, const rect& dest,
		                                 const color& tint);

		// Draws only the leftmost clip_width pixels of the frame (the original's
		// PutSpriteFastWidth - e.g. the loading progress bar).
		void draw_partial_width(renderer& target, std::size_t frame_index, int x, int y, int clip_width);

		// Draws a frame-local sub-rectangle of the frame onto an arbitrary 4-corner quad (TL, TR, BR, BL),
		// tinted. The pivot is ignored - the caller owns the corner placement. The projected-shadow renderer
		// lays its canonical band onto the ground with this (the light's shear lives in the corners).
		void draw_region_quad(renderer& target, std::size_t frame_index, const rect& region,
		                      const float (&corner_xs)[4], const float (&corner_ys)[4], const color& tint);

		// Draws a frame-local sub-rectangle 1:1 with its top-left at (x, y), tinted. The pivot is ignored.
		// The projected-shadow renderer draws its below-contact remainder (on-the-ground content) with this.
		//
		// `blend` picks alpha-over (the default, and what every caller before the additive status overlays
		// wanted) or ADDITIVE. It is a parameter rather than a second method because the one caller that
		// needs the choice - the status body overlay - is four layers up and would otherwise have to fork
		// every frame of that chain.
		void draw_region_tinted(renderer& target, std::size_t frame_index, const rect& region, int x, int y,
		                        const color& tint, tint_blend blend = tint_blend::alpha);

		[[nodiscard]] bool is_empty() const
		{
			return m_sheet == nullptr;
		}

		[[nodiscard]] std::size_t get_frame_count() const
		{
			return m_frames.size();
		}

		// Zero-sized frame when out of range.
		[[nodiscard]] hb::shared::sprite_sheet::sprite_frame get_frame(std::size_t frame_index) const;

#ifdef DEF_CLAUDE_TESTING
		// LIVE PIVOT RELOAD (pivot_reload.h, debug builds only): copy the pivots of `source` onto this
		// sheet's frames in place. Only pivot_x / pivot_y are taken - the atlas rects, the design sizes, the
		// pixels and the uploaded texture are all left exactly as they are, which is what makes this a poke
		// at 4 bytes per frame rather than a reload.
		//
		// The frame COUNT must already match; a sheet whose count or rects moved is a texture re-upload, not
		// this, and the caller is expected to have detected that and skipped the sheet. Returns false,
		// changing nothing, when the count disagrees - the last line of defence, not the check that matters.
		bool set_pivots(const std::vector<hb::shared::sprite_sheet::sprite_frame>& source);
#endif

	private:
		// Validates the frame index; reports (once per index) and returns nullptr when the
		// sprite is empty or the index is out of range.
		const hb::shared::sprite_sheet::sprite_frame* resolve_frame(std::size_t frame_index);

		std::string m_name = "(empty)";
		std::unique_ptr<texture> m_sheet;
		std::vector<hb::shared::sprite_sheet::sprite_frame> m_frames;
		std::unordered_set<std::size_t> m_reported_frames;
	};

} // namespace hb::client
