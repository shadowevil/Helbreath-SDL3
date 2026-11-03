#pragma once

#include "renderer.h"
#include "tint_recolor.h"
#include "sharp_resampler.h"

#include "shared/game/sprite_sheet.h"
#include "shared/util/claude_testing.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	// One GPU sheet plus its frame table; draws apply the frame pivot (dest = x + pivot). A default-constructed
	// sprite is EMPTY: every draw is a no-op, and an out-of-range frame reports once, then no-ops.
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
		// The same at a fractional anchor: the frame at its own size, its pivot added unrounded. Sub-pixel motion
		// needs a linear-filtered sheet (the ambient fish, HB-0721); a nearest one lands on whole pixels.
		void draw_additive_at(renderer& target, std::size_t frame_index, float x, float y, const color& tint);

		// Draws the frame scaled into a destination rectangle. The pivot is ignored.
		void draw_scaled(renderer& target, std::size_t frame_index, const rect& dest);

		// Draws the frame as a full-window "cover" backdrop in output space (cover_fit.h). The pivot is ignored.
		void draw_screen_cover(renderer& target, std::size_t frame_index);

		// Draws the frame tiled at its native scale to fill `dest`, clipping the partial tiles, modulated by `tint`.
		// The pivot is ignored.
		void draw_tiled(renderer& target, std::size_t frame_index, const rect& dest,
		                const color& tint = untinted_color);

		// Draws the frame rotated `angle_degrees` clockwise, centred on (center_x, center_y). The pivot is ignored.
		void draw_rotated(renderer& target, std::size_t frame_index, int center_x, int center_y,
		                  double angle_degrees);

		// The WORLD form of draw_rotated (HB-0375): the frame resampled sharp to width x height, then turned
		// `angle_degrees` clockwise about (center_x, center_y) in the bound target's own pixels, sampled NEAREST.
		// Needs sharp mode; false (nothing drawn) without it. The pivot is ignored.
		bool draw_resized_rotated(renderer& target, std::size_t frame_index, int center_x, int center_y, int width,
		                          int height, double angle_degrees);

		// Draws the frame scaled into `dest`, modulated by `tint`. The pivot is ignored.
		void draw_tinted_scaled(renderer& target, std::size_t frame_index, const rect& dest, const color& tint);

		// Same as draw_tinted_scaled but ADDITIVELY blended; tint.a scales intensity.
		void draw_tinted_scaled_additive(renderer& target, std::size_t frame_index, const rect& dest,
		                                 const color& tint);

		// Same as draw_tinted_scaled but SCREEN-blended (1 - (1 - s)(1 - d)). The frame must be stored PREMULTIPLIED,
		// so a transparent pixel adds nothing; tint scales the overlay's strength.
		void draw_tinted_scaled_screen(renderer& target, std::size_t frame_index, const rect& dest, const color& tint);

		// Draws only the leftmost clip_width pixels of the frame (the original's PutSpriteFastWidth).
		void draw_partial_width(renderer& target, std::size_t frame_index, int x, int y, int clip_width);

		// Draws a frame-local sub-rectangle onto a quad (TL, TR, BR, BL), tinted. The pivot is ignored.
		void draw_region_quad(renderer& target, std::size_t frame_index, const rect& region,
		                      const quad_corners& corner_xs, const quad_corners& corner_ys, const color& tint);

		// Draws a frame-local sub-rectangle 1:1 at (x, y), tinted and blended as `blend` says. The pivot is
		// ignored.
		void draw_region_tinted(renderer& target, std::size_t frame_index, const rect& region, int x, int y,
		                        const color& tint, tint_blend blend = tint_blend::alpha);

		// Sharp mode (the UI sheets, HB-0295): keeps the atlas on the CPU and draws every frame pre-resampled to its
		// exact on-screen pixel size, cached until the size changes; draws fall back to the GPU path otherwise.
		// `enlarge` picks the non-whole-number enlargement: smooth for painted art, sharp bilinear for pixel art.
		void enable_sharp(std::vector<std::uint8_t> atlas_rgba, int atlas_width, int atlas_height,
		                  sharp_resampler& resampler, enlarge_filter enlarge = enlarge_filter::catmull_rom);

		// HB-0441: keeps the atlas on the CPU without sharp mode, so frames can be recolored (a sharp sprite already
		// keeps it). `smoothing` is what the sheet's own texture was made with, for the recolored copies.
		// Drops every recolored copy (a tint palette changed); they re-bake on next use.
		void drop_recolored();

		void keep_atlas_pixels(std::vector<std::uint8_t> atlas_rgba, int atlas_width, int atlas_height,
		                       ui_smoothing smoothing);

		// HB-0441: the frame recolored toward `tint` through `mask_frame` of the mask atlas `masks` (no_mask = every
		// opaque pixel), as a cached one-frame sprite drawn as frame 0 with the same pivot and logical size; nullptr
		// when either atlas is not kept on the CPU or the frames do not fit (the caller then draws the plain frame).
		[[nodiscard]] sprite* recolored(renderer& target, std::size_t frame_index, const sprite& masks, int mask_frame,
		                                const tint_recolor::tint_spec& tint);
		static constexpr int no_mask = -1;

#ifdef DEF_CLAUDE_TESTING
		// The Debug tab's item-upscaler switch (HB-0396): a new enlarge filter drops every cached size, so the next
		// draw of each frame resamples it the new way.
		void set_enlarge_filter(enlarge_filter enlarge);
#endif

		[[nodiscard]] bool is_empty() const
		{
			return m_sheet == nullptr;
		}

		// The sheet's GPU texture (nullptr when empty): for a batch that draws many frames of it in one call
		[[nodiscard]] const texture* sheet_texture() const
		{
			return m_sheet.get();
		}

		[[nodiscard]] std::size_t get_frame_count() const
		{
			return m_frames.size();
		}

		// Zero-sized frame when out of range.
		[[nodiscard]] hb::shared::sprite_sheet::sprite_frame get_frame(std::size_t frame_index) const;

		// The whole frame resampled to width x height as straight RGBA rows (the same bake a sharp draw uses), for a
		// consumer outside the renderer such as the OS cursor; empty when sharp mode is off or the size is empty.
		[[nodiscard]] std::vector<std::uint8_t> resampled_rgba(std::size_t frame_index, int width, int height);
		// why resampled_rgba can come back empty: sharp mode off, or the atlas pixels no longer kept
		[[nodiscard]] bool is_sharp() const
		{
			return m_resampler != nullptr;
		}
		[[nodiscard]] bool has_atlas_pixels() const
		{
			return !m_atlas_pixels.empty();
		}

#ifdef DEF_CLAUDE_TESTING
		// Live pivot reload (pivot_reload.h): copies only pivot_x / pivot_y from `source` in place. Returns
		// false, changing nothing, when the frame counts differ.
		bool set_pivots(const std::vector<hb::shared::sprite_sheet::sprite_frame>& source);
#endif

	private:
		// nullptr (reported once per index) when the sprite is empty or the index is out of range
		const hb::shared::sprite_sheet::sprite_frame* resolve_frame(std::size_t frame_index);
		// the whole-frame source rect for a draw into `dest`; false (draw nothing) when unresolved or dest is empty
		bool scaled_source(std::size_t frame_index, const rect& dest, rect& source);

		// One frame resampled to one pixel size, as a NEAREST texture drawn 1:1.
		struct sharp_entry
		{
			std::unique_ptr<texture> pixels;
			std::size_t bytes = 0;
			std::uint64_t first_frame = 0; // renderer::frame_serial() when made
			std::uint64_t last_frame = 0;  // renderer::frame_serial() when last drawn
			std::uint8_t uniform = 0;      // the uniform_columns / uniform_rows these pixels were checked to have
		};

		// which way a frame's (or a resample's) pixels repeat unchanged; a tiled axis that does is drawn stretched
		static constexpr std::uint8_t uniform_columns = 1; // every column identical: one draw spans its width
		static constexpr std::uint8_t uniform_rows = 2;    // every row identical: one draw spans its height
		static constexpr std::uint8_t uniform_known = 4;   // m_frame_uniform: this frame has been checked

		// cache-key flags: how a frame was resampled besides its size
		static constexpr std::uint8_t sharp_premultiplied = 1; // the screen overlays' premultiplied art
		static constexpr std::uint8_t sharp_wrap_x = 2;        // a tile repeating horizontally
		static constexpr std::uint8_t sharp_wrap_y = 4;        // a tile repeating vertically
		static constexpr std::uint8_t sharp_rotated = 8;       // sampled LINEAR by a rotated blit (the marker)
		static constexpr std::uint8_t sharp_cover = 16;        // a cover-fit crop of the frame (the backdrops)
		static constexpr std::uint8_t sharp_paired = 32;       // a UI anti-aliasing pair: plain and xBR side by side
		static constexpr std::uint8_t sharp_nearest_turn = 0;  // no flag: a rotated blit samples NEAREST (the arrow)

		// The frame's frame-local `region` resampled to `width` x `height` (cached), or nullptr when sharp mode is
		// off or it is empty. Only a sharp_cover draw passes less than the whole frame.
		// `check_uniform` asks a NEW resample to test those uniform_* axes; `uniform`, when given, receives the axes
		// the cached resample was found to have (0 for one made without the check).
		const texture* sharp_texture(renderer& target, std::size_t frame_index,
		                             const hb::shared::sprite_sheet::sprite_frame& frame, const rect& region, int width,
		                             int height, std::uint8_t flags, std::uint8_t check_uniform = 0,
		                             std::uint8_t* uniform = nullptr);
		// The frame's uniform_* axes in the atlas, checked on first use and cached (m_frame_uniform).
		[[nodiscard]] std::uint8_t frame_uniform(std::size_t frame_index,
		                                         const hb::shared::sprite_sheet::sprite_frame& frame);
		// The uniform_* axes of `region` in tightly packed RGBA rows `row_pixels` wide; 0 when it lies outside.
		[[nodiscard]] static std::uint8_t uniform_axes(std::span<const std::uint8_t> rgba, int row_pixels,
		                                               const rect& region);
		// The frame's UI anti-aliasing pair at `width` x `height` (HB-0396), or nullptr while it is not baked yet: a
		// size drawn for pair_settle_frames asks the pair worker for it, and later draws collect it.
		const texture* paired_texture(renderer& target, std::size_t frame_index,
		                              const hb::shared::sprite_sheet::sprite_frame& frame, int width, int height);
		// Draws the frame into the UI-logical rect through the sharp path; false = not available, draw normally.
		bool draw_sharp(renderer& target, std::size_t frame_index, float x, float y, float width, float height,
		                const color& tint, pixel_blend blend, std::uint8_t flags = 0, double angle_degrees = 0.0);
		// Tiles the frame at its pixel pitch across the UI-logical `dest`; false = not available.
		bool draw_sharp_tiled(renderer& target, std::size_t frame_index, const rect& dest, int step_x, int step_y,
		                       const color& tint);
		// Drops cached sizes nothing drew lately once the cache outgrows its budget.
		void trim_sharp_cache(std::uint64_t now);

		static constexpr std::string_view empty_sprite_name = "(empty)";
		// the cache's bound per sprite: under it every resampled size is kept, past it everything not drawn this
		// frame or the last is dropped (a resize or scale change leaves its old sizes to this)
		static constexpr std::size_t sharp_cache_budget_bytes = 32u * 1024u * 1024u;
		// "this frame or the last": a size drawn this recently is in use and never dropped
		static constexpr std::uint64_t sharp_recent_frames = 1;
		static constexpr int sharp_key_size_bits = 16; // each cached width / height fits in 16 bits
		static constexpr int sharp_key_flag_shift = 32;
		static constexpr int sharp_key_frame_shift = 40;
		// a pair texture holds the plain bake (left) and the xBR bake (right) at the same size
		static constexpr int pair_halves = 2;
		// a size drawn this many frames running is settled: a resize or a scale drag never queues a pair bake for
		// each size it passes through
		static constexpr std::uint64_t pair_settle_frames = 30;

		[[nodiscard]] static std::uint64_t sharp_key(std::size_t frame_index, std::uint8_t flags, int width,
		                                             int height);

		std::string m_name{empty_sprite_name};
		std::unique_ptr<texture> m_sheet;
		std::vector<hb::shared::sprite_sheet::sprite_frame> m_frames;
		std::unordered_set<std::size_t> m_reported_frames;

		// sharp mode: the atlas pixels, the resampler, and the per-size cache keyed by (frame, flags, width, height)
		std::vector<std::uint8_t> m_atlas_pixels;
		int m_atlas_width = 0;
		int m_atlas_height = 0;
		sharp_resampler* m_resampler = nullptr; // non-owning; the game owns it for the process
		enlarge_filter m_enlarge = enlarge_filter::catmull_rom;
		std::vector<std::uint8_t> m_frame_uniform; // per frame: uniform_known plus its uniform_* axes in the atlas
		std::unordered_map<std::uint64_t, sharp_entry> m_sharp_cache;
		std::size_t m_sharp_cache_bytes = 0;
		std::unordered_map<std::uint64_t, std::uint64_t> m_pair_tickets; // pair cache key -> the resampler's ticket

		// HB-0441 recolors, keyed by (frame, mask, tint rgb); a bad request is cached as nullptr so it is tried once
		std::unordered_map<std::uint64_t, std::unique_ptr<sprite>> m_recolored;
		ui_smoothing m_smoothing = ui_smoothing::never;
		// key bits: 63..44 frame, 43..28 mask, 27 mode, 26..18 red, 17..9 green, 8..0 blue (channels biased by 255)
		static constexpr int recolor_key_frame_shift = 44;
		static constexpr int recolor_key_mask_shift = 28;
		static constexpr std::uint64_t recolor_key_frame_mask = (std::uint64_t{1} << 20) - 1; // 20-bit frame ids
		static constexpr std::uint64_t recolor_key_mask_mask = (std::uint64_t{1} << 16) - 1;  // 16-bit mask ids
		static constexpr int recolor_key_mode_shift = 27;
		static constexpr int recolor_key_channel_bits = 9;
		static constexpr int recolor_key_channel_bias = 255; // signed offsets -255..255 -> 0..510
		static_assert(20 + 16 + 1 + 3 * recolor_key_channel_bits == 64, "recolor key fields must fill the 64-bit key");
		// a recolor bake slower than this is reported (a derived bake reports its cost only when costly)
		static constexpr double recolor_report_ms = 2.0;
	};

} // namespace hb::client
