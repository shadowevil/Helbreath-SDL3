#pragma once

#include "grass_bake.h" // reach_up_px, the world layer's bottom overscan
#include "grass_gpu.h"  // grass_pass and its records
#include "model_gpu.h"  // the 3D player models' meshes and cells
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	struct graphics_settings; // graphics_settings.h - applied via apply_settings()

	// the 1999 640x480 game view, rendered 1:1 (see decisions/rendering.md)
	inline constexpr int native_width = 640;
	inline constexpr int native_height = 480;

	inline constexpr int rgba_bytes_per_pixel = 4; // create_texture takes tightly-packed RGBA8
	inline constexpr std::size_t quad_corner_count = 4; // draw_quad corners, TL, TR, BR, BL

	// One coordinate axis of a draw_quad's four corners.
	using quad_corners = std::array<float, quad_corner_count>;

	struct color
	{
		std::uint8_t r = 0;
		std::uint8_t g = 0;
		std::uint8_t b = 0;
		std::uint8_t a = 255;

		[[nodiscard]] constexpr bool operator==(const color&) const = default;
	};

	// One quad of a draw_quads_additive batch: its corners (TL, TR, BR, BL) and its tint.
	struct tinted_quad
	{
		quad_corners xs{};
		quad_corners ys{};
		color tint{};
	};

	inline constexpr color untinted_color{255, 255, 255, 255}; // white at full alpha: the identity modulation

	// How a tinted blit combines with the target - the vocabulary the status body treatments are built from.
	enum class tint_blend
	{
		alpha,       // the ordinary alpha-over blend
		additive,    // source added: the result can only get brighter
		subtractive, // source subtracted: darkens without colouring; a backend that cannot draws nothing
		// the tint laid over by the source's alpha while that alpha is TAKEN from the target's: the pixel is left with
		// more colour than coverage, which no alpha-over draw makes (the depth stamp's dropped-item mark, HB-0745); a
		// backend that cannot draws nothing
		mark
	};

	// How draw_at_pixels combines a pre-resampled UI frame with the target.
	enum class pixel_blend
	{
		alpha,
		additive,
		screen // the source must be PREMULTIPLIED, as for draw_tinted_scaled_screen
	};

	struct rect
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;

		// inclusive on all edges, matching the original's hit-box tests
		[[nodiscard]] constexpr bool contains(int point_x, int point_y) const
		{
			return point_x >= x && point_x <= x + width && point_y >= y && point_y <= y + height;
		}

		[[nodiscard]] constexpr bool operator==(const rect&) const = default;
	};

	// One piece of a draw_pixel_quads batch: a texel rect of the texture onto a rect of whole target pixels
	// (ui_rect_to_pixels' space). The source is fractional so a cut tile can crop proportionally.
	struct pixel_quad
	{
		rect pixels{};
		float source_x = 0.0f;
		float source_y = 0.0f;
		float source_width = 0.0f;
		float source_height = 0.0f;
	};

	// One glyph of a draw_text_quads batch: an atlas rect onto a float UI-logical rect (the dest draw_tinted_scaled
	// takes), in its own colour.
	struct text_quad
	{
		rect source{};
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		color tint{};
	};

	// The walk-behind column shader's row array (HB-0341): one row per 32-px tile column. The widest object art
	// measured 2026-10-04 is 36 columns (1134 px); wider art keeps the single anchor row.
	inline constexpr std::size_t column_depth_max_columns = 64;
	// An occluder-stamp pixel at least half covered belongs to the object; an anti-aliased fringe below it does not.
	inline constexpr float walk_behind_coverage_cut = 0.5f;

	// One large object's per-column stamp rows, in draw space: column 0 starts at origin_x.
	struct column_depth_rows
	{
		float origin_x = 0.0f;
		float column_width = 0.0f;
		std::span<const float> rows; // stamp units, left to right; at most column_depth_max_columns
	};

	// The see-through bubble (HB-0342), in draw space: an ellipse whose semi-axes are the core's + `margin` fades
	// fully, then eases to nothing over `feather` beyond it. Nearer art fades; amount 0 is no bubble.
	struct see_through_bubble
	{
		float centre_x = 0.0f;
		float centre_y = 0.0f;
		float core_x = 0.0f;  // the core ellipse's semi-axes (through the drawn box's corners)
		float core_y = 0.0f;
		float margin = 0.0f;  // the whole fade reaches this far past the core
		float feather = 0.0f; // then eases out (smoothstep) over this
		float amount = 0.0f;  // how much of the art fades where the fade is whole
	};

	// The most texels a bubble footprint mask spans on a side; the renderer's texture and the builder share it.
	inline constexpr int bubble_mask_max_texels = 256;

	// The bubble's footprint mask (HB-0681), in draw space: a quarter-resolution coverage map (255 = the faded art
	// stays whole there) that scales the bubble's fade by 1 - coverage. Empty `texels` = no mask, the bubble as before.
	struct bubble_mask
	{
		float origin_x = 0.0f;       // draw px of texel (0, 0)
		float origin_y = 0.0f;
		float texel_pixels = 0.0f;   // draw px per texel
		int width = 0;               // texels used, row-major in `texels`
		int height = 0;
		std::span<const std::uint8_t> texels; // width * height coverage values; valid for the set call only
	};

	// The teleport smoke's noise for one frame (HB-0348), in draw space: where it sits, how it drifts, its shape.
	struct smoke_noise
	{
		float origin_x = 0.0f;      // the world pixel at draw (0,0)
		float origin_y = 0.0f;
		float cell_pixels = 1.0f;   // world px per noise cell
		float period_cells = 1.0f;  // the noise repeats every this many cells
		float broad_drift_x = 0.0f; // the broad layer's drift in cells, wrapped to the period
		float broad_drift_y = 0.0f;
		float fine_drift_x = 0.0f;  // the fine layer's
		float fine_drift_y = 0.0f;
		float fine_scale = 1.0f;    // the fine layer's cells per broad cell
		float contrast = 0.0f;      // how far the noise mottles the body (0 = flat)
		float erosion = 0.0f;       // how much of the thin edge the noise may eat
	};

	// The water surface pass for one frame (HB-0714), in world-layer target pixels. The look is the caller's.
	struct water_pass
	{
		float origin_x = 0.0f;   // where world (0,0) lands in the target, so the waves stay put as the camera moves
		float origin_y = 0.0f;
		float time = 0.0f;       // shader time: seconds times the ripple speed
		float strength = 0.0f;   // ripple shift in map px
		float size = 1.0f;       // ripple wavelength scale
		float sparkle = 0.0f;
		float shimmer = 0.0f;
		float flow = 0.0f;       // river drift, signed
		float foam = 0.0f;       // shore foam opacity
		float reach = 1.0f;      // how far the foam bands reach
		float suds = 0.0f;       // open-water whitecaps
		float softness = 0.0f;   // bubble edge softness
		float room_cap = 1.0f;   // the mask alpha's full scale: px of room to the nearest edge
		float edge_clearance = 0.0f; // px a refracted sample keeps from an edge (sub-sample spread + texel reach)
		float fish_gain = 0.0f;  // HB-0721: the fish layer's weight; 0 = nothing was drawn into it this frame
		float rain = 0.0f;       // HB-0727: the share of the drop field's cells that drop (0 = dry, no drops)
		float rain_time = 0.0f;  // HB-0727: the drops' clock, real seconds
	};

	// Which pixels of a ground-level draw the occluder stamp lets through (HB-0355). The stamp only says which large
	// object owns a pixel; whether the ground draws in front of that object is decided per source tile by the caller.
	enum class ground_cover
	{
		open,     // only where no large object stands; each object then gets its own draw
		over_art, // only the owner's pixels: the draw made for one large object
	};

	// Which stamp a ground-level draw is masked by.
	enum class ground_stamp
	{
		occluder, // the large objects alone (HB-0355)
		depth,    // HB-0747: every body and object, for ground art drawn after the grass
	};

	// A ground-level draw's mask from a stamp (HB-0355), in draw space.
	struct ground_depth
	{
		ground_cover cover = ground_cover::open;
		ground_stamp stamp = ground_stamp::occluder;
		const column_depth_rows* owner = nullptr; // over_art: the object, its stamped rows per tile column
		rect owner_art{};                         // over_art: that object's art rect
	};

	// How a character hidden behind a nearer column shows inside the bubble.
	enum class bubble_reveal
	{
		none,  // not at all, as without a bubble (the depth stamp)
		faint, // drawn AFTER the art that hides it: shows at the bubble's own fade
		whole, // drawn BEFORE that art, which the bubble fades over it: drawn unfaded, so it never fades twice
	};

	// How UI anti-aliasing (HB-0396) treats a texture drawn as UI. World art and smooth (LINEAR) textures never.
	enum class ui_smoothing : std::uint8_t
	{
		never,
		allowed, // texel seams eased where drawn magnified: glyph atlases, the dolls, the equip sheet, the minimap
		paired,  // a pair texture: a UI frame's sharp resample (left half) and xBR (right half), blended by strength
	};

	// Opaque GPU texture handle owned by whoever created it (RAII).
	class texture
	{
	public:
		virtual ~texture() = default;
	};

	// One extra mesh on a body's skeleton, drawn after the body's own submeshes in the same cell: the 3D hair, or a worn
	// item. It is posed by the draw's palette: the body's joints first (the mesh's own joint count), then each
	// item's tail joints, this piece's starting at tail_base (a joint index into the palette).
	struct model_overlay
	{
		model_mesh_id mesh = no_model_mesh;
		std::uint32_t submesh_mask = 0; // bit i draws submesh i of the mesh
		color tint = untinted_color;    // multiplied over the texture (the hair colour)
		model_tint item_tint{};         // the item colour, over the submeshes in tint_mask
		std::uint32_t tint_mask = 0;    // the submeshes item_tint reaches (item_models.json tint_materials)
		// per submesh: tint_recolor::luma_exponent of its texture, for a luminance tint
		std::array<float, max_model_submeshes> tint_exponent{};
		std::uint32_t tail_base = 0;
		std::uint32_t tail_count = 0;   // joints the mesh holds past the body's
		std::uint32_t hidden_zones = 0; // cover zones whose vertices this piece drops (a worn item above it hides them)
		std::uint32_t rank = 0;         // item_models.json rank: higher draws nearer, 0 = body layer
		std::uint32_t item_display_id = 0; // the worn piece's display id + 1 (0: not an item, the hair)
	};

	// One posed model to draw into an atlas cell this frame (player_model_library::resolve builds them).
	struct model_draw
	{
		model_mesh_id mesh = no_model_mesh;
		std::span<const model_math::mat4> palette; // one skinning matrix per joint; borrowed for the call
		model_camera camera{};
		std::array<color, max_model_submeshes> tints{}; // per submesh, multiplied over its texture
		std::uint32_t visible_submeshes = all_model_submeshes; // bit i draws submesh i (gear hides what it covers)
		bool flat = false; // plain white: the footprint a silhouette or the depth stamp tints
		// the mesh's shape key weights, in its key order (player_model::morph_targets): the pose correctives the pose
		// drives, and model_morph_doll at 1 on the character sheet doll only; all 0 reads no offset
		model_morph_weights morph_weights{};
		std::array<model_light, max_model_lights> lights{}; // wave 7b: the nearby lights shading it (unused: no share)
		// cover zones whose body vertices are dropped (OR of `covers` of every worn item of a higher rank than the body)
		std::uint32_t hidden_zones = 0;
		// the hair, then the worn item meshes (3D items), each posed by this palette; the first overlay_count count
		std::array<model_overlay, max_model_overlays> overlays{};
		std::size_t overlay_count = 0;

		// appends an overlay; false (dropped) when the list is full
		bool add_overlay(const model_overlay& overlay)
		{
			if (overlay_count >= overlays.size())
			{
				return false;
			}
			overlays[overlay_count++] = overlay;
			return true;
		}
		[[nodiscard]] std::span<const model_overlay> overlay_span() const
		{
			return std::span<const model_overlay>(overlays).first(overlay_count);
		}
	};

	// Where a model_draw landed: its page of the model atlas, its rect there and the feet in that rect (texels), and how
	// many texels make one world px (the world layer's upscale), so the body draws as a sprite of model_cell_width x
	// model_cell_height world px with the feet at the entity's anchor, its texels landing 1:1 on the output.
	struct model_cell
	{
		std::size_t page = 0;
		rect source{};
		int anchor_x = 0;
		int anchor_y = 0;
		float texels_per_pixel = 1.0f;
	};

	// The order stamp's code for one drawer (model_order.hlsl): its draw index (15 bits, red's low 7 and green), whether
	// the bubble fades it (red's top bit) and how opaque it drew (blue).
	inline constexpr std::size_t order_stamp_max_index = 0x7FFF;
	[[nodiscard]] inline color order_stamp_tint(std::size_t draw_index, bool bubble_faded, std::uint8_t opacity)
	{
		constexpr std::size_t low_bits = 8;
		constexpr std::size_t low_mask = 0xFF;
		constexpr std::uint8_t faded_bit = 0x80;
		constexpr std::uint8_t opaque = 0xFF;
		const std::size_t index = std::min(draw_index, order_stamp_max_index);
		const auto high = static_cast<std::uint8_t>(index >> low_bits);
		return color{static_cast<std::uint8_t>(bubble_faded ? (high | faded_bit) : high),
		             static_cast<std::uint8_t>(index & low_mask), opacity, opaque};
	}

	// Abstract rendering interface; game code only ever talks to this, never to SDL directly.
	class renderer
	{
	public:
		// HB-0828: the world layer runs this far below the view, unshown, so a blade rooted under the bottom edge reads
		// its own ground and stamp there rather than the clamped bottom row (a different world row every frame)
		static constexpr int world_overscan_bottom_px = grass_bake::reach_up_px;

		virtual ~renderer() = default;

		virtual void clear(const color& clear_color) = 0;
		virtual void present() = 0;

		// --- display scaling (the 640x480 logical view presented to the window) ---
		// Applies vsync, the world magnify filter and the presentation mode for the current output size.
		virtual void apply_settings(const graphics_settings& settings) = 0;

		// Current output size in physical pixels (the window's drawable size).
		virtual void get_output_size(int& width, int& height) const = 0;

		// Current window size in POINTS; smaller than the output size under high-DPI. 0 with no window.
		virtual void get_window_size(int& width, int& height) const = 0;

		// Offered resolutions, deduped and ascending; always includes the 640x480 logical minimum.
		[[nodiscard]] virtual std::vector<std::pair<int, int>> supported_resolutions() const = 0;

		// Offered render rates as whole numbers, ascending (driver rates rounded and deduped).
		[[nodiscard]] virtual std::vector<int> supported_refresh_rates() const = 0;

		// Output pixels per logical pixel, vertically - the scale fonts bake at. 1.0 before presentation.
		[[nodiscard]] virtual float logical_scale() const = 0;

		// The active dialog push-scale and its pivot, so text can snap to the final presented pixel grid.
		// active_ui_scale() is 1.0 when no scope is active.
		[[nodiscard]] virtual float active_ui_scale() const = 0;
		[[nodiscard]] virtual float active_ui_pivot_x() const = 0;
		[[nodiscard]] virtual float active_ui_pivot_y() const = 0;

		// The UI logical width: 640 when letterboxed, the screen-aspect width when the UI fills the window.
		// Screens anchor their chrome against this, never a fixed 640.
		[[nodiscard]] virtual int ui_width() const = 0;

		// The UI logical height; constant, since the presentation only ever widens the view.
		[[nodiscard]] virtual int ui_height() const = 0;

		// Per-screen UI fill mode: true fills the window (in-game), false keeps the centred 4:3 view (menus).
		virtual void set_ui_fill(bool fill) = 0;

		// Maps a WINDOW-POINT position into UI logical space, clamped to the UI view.
		virtual void window_to_logical(int window_x, int window_y, int& logical_x, int& logical_y) const = 0;

		// Maps an OUTPUT-PIXEL position (a screenshot pixel) into UI logical space, clamped to the UI view.
		virtual void output_to_logical(int output_x, int output_y, int& logical_x, int& logical_y) const = 0;

		// Re-projects a UI-logical point into world-logical space; an identity unless the aspect is stretch.
		virtual void map_ui_to_world(int ui_x, int ui_y, int& world_x, int& world_y) const = 0;

		// Alpha-blends a solid color over the ENTIRE output, letterbox bars included (the teleport fade).
		virtual void fill_output(const color& fill) = 0;

		// Full-window overlay scope: draws land in physical OUTPUT pixels, unclipped by the 4:3 view.
		// Close with end_overlay before logical drawing resumes.
		virtual void begin_overlay() = 0;
		virtual void end_overlay() = 0;

		// The output-pixel rect for the mouse cursor at the live mouse position, sized like the 4:3 UI.
		// Draw it inside an overlay scope. False if the mouse or output cannot be queried.
		[[nodiscard]] virtual bool cursor_overlay_rect(int logical_w, int logical_h, float user_scale,
		                                               rect& out) const = 0;

		// --- world layer (sub-pixel smooth scrolling) ---
		// Captures the world off-screen for end_world_layer to composite; UI is drawn after it, never inside.
		virtual void begin_world_layer(int view_width, int view_height) = 0;
		// Composites the world layer shifted by (offset_x, offset_y), each in [0,1), and restores the window.
		virtual void end_world_layer(float offset_x, float offset_y) = 0;

		// Creates a static texture from tightly-packed RGBA8 pixels; NEAREST sampled unless smooth.
		[[nodiscard]] virtual std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels,
		                                                              int width, int height, bool smooth = false,
		                                                              ui_smoothing smoothing = ui_smoothing::never) = 0;

		// Blits a source rectangle of the texture 1:1 at the destination.
		virtual void draw(const texture& source_texture, const rect& source, int dest_x, int dest_y) = 0;

		// Blits a source rectangle scaled (nearest) into a destination rectangle.
		virtual void draw_scaled(const texture& source_texture, const rect& source, const rect& dest) = 0;

		// Blits a source rectangle rotated `angle_degrees` clockwise about the destination's center.
		virtual void draw_rotated(const texture& source_texture, const rect& source, const rect& dest,
		                          double angle_degrees) = 0;

		// Same, modulated by a tint color (including alpha) - used for text and fades.
		virtual void draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
		                         const color& tint) = 0;

		// Same as draw_tinted but ADDITIVELY blended; tint.a scales intensity.
		virtual void draw_tinted_additive(const texture& source_texture, const rect& source, int dest_x,
		                                  int dest_y, const color& tint) = 0;

		// Same as draw_tinted but SUBTRACTED (dst - src * src_alpha); draws nothing where unsupported.
		virtual void draw_tinted_subtractive(const texture& source_texture, const rect& source, int dest_x,
		                                     int dest_y, const color& tint) = 0;

		// Same as draw_tinted but as tint_blend::mark; draws nothing where unsupported.
		virtual void draw_tinted_mark(const texture& source_texture, const rect& source, int dest_x, int dest_y,
		                              const color& tint) = 0;

		// Blits into a float destination rect, tinted. snap=true edge-snaps to whole window pixels (sliced
		// chrome); the default keeps smooth sub-pixel placement (text, stretched fills).
		virtual void draw_tinted_scaled(const texture& source_texture, const rect& source, float dest_x,
		                                float dest_y, float dest_width, float dest_height,
		                                const color& tint, bool snap = false) = 0;

		// Same as draw_tinted_scaled but ADDITIVELY blended; tint.a scales intensity.
		virtual void draw_tinted_scaled_additive(const texture& source_texture, const rect& source, float dest_x,
		                                         float dest_y, float dest_width, float dest_height,
		                                         const color& tint, bool snap = false) = 0;

		// Same but LIGHTEN-blended (per-channel max); takes a premultiplied glow. Dormant: no caller, kept on
		// purpose as a light-merge model.
		virtual void draw_tinted_scaled_max(const texture& source_texture, const rect& source, float dest_x,
		                                    float dest_y, float dest_width, float dest_height,
		                                    const color& tint) = 0;

		// draw_tinted_scaled through any tint_blend (alpha, additive, subtractive, mark), as draw_tinted_blend does 1:1.
		virtual void draw_tinted_scaled_blend(const texture& source_texture, const rect& source, float dest_x,
		                                      float dest_y, float dest_width, float dest_height, const color& tint,
		                                      tint_blend blend) = 0;

		// Same but SCREEN-blended (a + b - a*b); the source MUST be premultiplied (a transparent texel is then 0 and
		// adds nothing). The HUD stance overlays draw through it.
		virtual void draw_tinted_scaled_screen(const texture& source_texture, const rect& source, float dest_x,
		                                       float dest_y, float dest_width, float dest_height,
		                                       const color& tint) = 0;

		// --- pixel-exact UI draws (the sharp resample path, HB-0295) ---
		// The whole TARGET pixels a UI-logical rect covers once the active UI scale and the presentation apply,
		// each edge snapped: the size a frame pre-resampled for it must have to land 1:1. False when the path
		// cannot be honoured right now (a debug render scale), so the caller draws the ordinary way.
		[[nodiscard]] virtual bool ui_rect_to_pixels(float x, float y, float width, float height,
		                                             rect& pixels) const = 0;

		// Blits `source` onto the target pixels `pixels` (ui_rect_to_pixels' space), rotated clockwise about
		// their centre by `angle_degrees`. Same-size source and pixels give a 1:1 copy.
		virtual void draw_at_pixels(const texture& source_texture, const rect& source, const rect& pixels,
		                            const color& tint, pixel_blend blend, double angle_degrees) = 0;

		// Many pixel_quads of ONE texture, blended (alpha or additive), in ONE draw (HB-0546: a nine-slice built whole, then
		// rendered at once). Positions are target pixels, so neighbouring pieces share edges exactly. The texture is
		// sampled with the pixel-art filter (sharp edges at any ratio, exact at 1:1) for this draw only.
		virtual void draw_pixel_quads(const texture& source_texture, std::span<const pixel_quad> quads,
		                              const color& tint, pixel_blend blend = pixel_blend::alpha) = 0;

		// A glyph run (shadow passes included, in order) of ONE atlas in ONE draw (HB-0685): each quad lands exactly
		// where draw_tinted_scaled (or, `additive`, draw_tinted_scaled_additive) would put it, unsnapped, sampled by
		// the atlas's own filter, so the pixels match one draw per glyph.
		virtual void draw_text_quads(const texture& atlas, std::span<const text_quad> quads, bool additive) = 0;

		// Counts presented frames, so a cache can drop what no recent frame has drawn.
		[[nodiscard]] virtual std::uint64_t frame_serial() const = 0;

		// Whether UI anti-aliasing is on and can blend pair textures (ui_smoothing::paired): when false a UI frame
		// draws its plain sharp resample, as with anti-aliasing at 0%.
		[[nodiscard]] virtual bool ui_pairs_wanted() const = 0;

		// Blits a source rectangle onto an arbitrary quad (corners TL, TR, BR, BL), tinted.
		virtual void draw_quad(const texture& source_texture, const rect& source, const quad_corners& corner_xs,
		                       const quad_corners& corner_ys, const color& tint) = 0;

		// The same quad blended ADDITIVELY, for a light-emitting shape at an arbitrary angle.
		virtual void draw_quad_additive(const texture& source_texture, const rect& source,
		                                const quad_corners& corner_xs, const quad_corners& corner_ys,
		                                const color& tint) = 0;
		// Many such quads, one texture and one source, in ONE draw: the same triangles in the same order as one
		// draw_quad_additive each, so the pixels match, for one call's overhead instead of one per quad.
		virtual void draw_quads_additive(const texture& source_texture, const rect& source,
		                                 std::span<const tinted_quad> quads) = 0;

		// The world's LIGHT LAYER (inside the world layer): starts BLACK and opaque, every source ADDS, and
		// end MULTIPLIES it over the world. The focus light is added after the cloud pass on purpose.
		virtual void begin_light_layer() = 0;
		virtual void end_light_layer() = 0;

		// Adds a uniform contribution (the sun, the moon) across the whole light buffer. fill.a is ignored.
		// Ignored outside a light layer and inside a light-merge scope.
		virtual void add_light_fill(const color& fill) = 0;

		// A merge scope inside the light layer: draws land in a BLACK scratch that end ADDS back in one blit.
		// Used for one lamp's pool plus its own shadow mask. Not nestable.
		virtual void begin_light_merge() = 0;
		virtual void end_light_merge() = 0;

		// The shadow mask: a WHITE scratch drawn into with shadow bands and MULTIPLIED onto whatever target
		// was live when it opened (the light layer, or a merge scope). Not nestable.
		virtual void begin_shadow_mask() = 0;
		virtual void end_shadow_mask() = 0;

		// --- the second light layer: over-exposure (a contributor's part above 1.0; fills never) ---
		// A BLACK buffer accumulated additively and ADDED after the multiply, so light can exceed the paint.
		virtual void begin_overexpose_layer() = 0;
		virtual void end_overexpose_layer() = 0;

		// --- the depth stamp: each sprite pixel's sort row, sampled by the light compare ---
		// True iff the depth buffer is now the target (stamp only then); end_depth_stamp is always safe.
		[[nodiscard]] virtual bool begin_depth_stamp() = 0;
		virtual void end_depth_stamp() = 0;

		// Whether this backend can deliver the depth compare at all. True means no driver KNOWN to drop the
		// draws is in the way; false means draw the light the pre-shader way.
		[[nodiscard]] virtual bool depth_lit_available() const = 0;

		// Scopes light draws that read the depth stamp; false (draw as before) when the backend or this frame
		// cannot. Must balance, and wraps light draws only.
		[[nodiscard]] virtual bool begin_depth_lit(float light_row, float row_softness) = 0;
		virtual void end_depth_lit() = 0;
		// Builds every depth-lit state the current depth stamp needs, so the first lit light of the night does not
		// pay for them mid-frame. A no-op once built, before the first stamp, or where depth-lit cannot run.
		virtual void prewarm_depth_lit() = 0;

		// --- walk-behind depth (HB-0341): large objects' per-column rows, characters tested against them ---
		// Whether both walk-behind shaders can run here; false = whole objects sort on their anchor row, as before.
		[[nodiscard]] virtual bool walk_behind_available() const = 0;

		// The occluder stamp: the depth-stamp encoding, written by large objects only. Same contract as
		// begin_depth_stamp: draw into it only on true; end_occluder_stamp is always safe.
		[[nodiscard]] virtual bool begin_occluder_stamp() = 0;
		virtual void end_occluder_stamp() = 0;

		// HB-0743: the player mask, read by the grass inside a live see-through bubble: red where the art in front was
		// really faded, green on the local player's body, blue on every other body. Opens only while the bubble is available and faded in; draw
		// into it only on true, end is always safe.
		[[nodiscard]] virtual bool begin_player_mask() = 0;
		virtual void end_player_mask() = 0;

		// Wraps ONE whole silhouette draw into a stamp: each pixel takes the row of the tile column under it,
		// looked up by x, so the art is never cut. False = stamp the single row as before.
		[[nodiscard]] virtual bool begin_column_depth(const column_depth_rows& columns) = 0;
		virtual void end_column_depth() = 0;

		// Wraps a character's draws: a pixel where the occluder stamp holds a NEARER row is not drawn, except inside
		// the bubble, where `reveal` says how it shows. False (draw as before) when unavailable or the occluder stamp
		// is not valid this frame.
		[[nodiscard]] virtual bool begin_walk_behind(float subject_row, bubble_reveal reveal) = 0;
		// HB-0747: the same test against the DEPTH stamp (every body and object), for art drawn after the grass that
		// sorted among the sprites: a pixel nearer art holds is not drawn, except inside the bubble as `reveal` says.
		// False (draw as before) when unavailable or the depth stamp is not valid this frame.
		[[nodiscard]] virtual bool begin_depth_cut(float subject_row, bubble_reveal reveal) = 0;
		// Closes either test above (one that returned true).
		virtual void end_stamp_test() = 0;

		// --- the see-through bubble (HB-0342) ---
		// Whether the fade shader can run here; false = every occluder draws opaque, as before.
		[[nodiscard]] virtual bool bubble_available() const = 0;
		// This frame's bubble, read by the fade and the walk-behind test; set before either opens.
		virtual void set_bubble(const see_through_bubble& bubble) = 0;
		// This frame's footprint mask (HB-0681), copied at once; an empty one clears it. Set after set_bubble.
		virtual void set_bubble_mask(const bubble_mask& mask) = 0;
		// Wraps one occluder's TEXTURED draws: its alpha fades inside the bubble. False = draw it as before.
		[[nodiscard]] virtual bool begin_bubble_fade() = 0;
		virtual void end_bubble_fade() = 0;

		// --- teleport smoke (HB-0348) ---
		// Whether the smoke shader can run here; false = the density field draws as a plain soft haze.
		[[nodiscard]] virtual bool smoke_available() const = 0;
		// Wraps the smoke field draws: each drawn texel's alpha is the field's density broken up by the drifting noise.
		// False = draw the field plainly. Must balance, and wraps the field draws only.
		[[nodiscard]] virtual bool begin_smoke(const smoke_noise& noise) = 0;
		virtual void end_smoke() = 0;
		// Whether ground draws can be masked by the occluder stamp (HB-0355); false = they draw unmasked.
		[[nodiscard]] virtual bool ground_depth_available() const = 0;
		// begin_smoke under the occluder mask; a null `noise` draws the texture plainly (sprite x tint). False =
		// nothing is masked (no stamp this frame, or no shader). Closed by end_smoke.
		[[nodiscard]] virtual bool begin_smoke_depth(const smoke_noise* noise, const ground_depth& depth) = 0;

		// --- the water surface (HB-0714) ---
		// Whether the water shader can run here; false = the water stays still, as before.
		[[nodiscard]] virtual bool water_available() const = 0;
		// Inside the world layer: draws now go to the view mask (world layer size, cleared to dry land) until
		// end_water. False = nothing opened; draw nothing into it and skip end_water.
		[[nodiscard]] virtual bool begin_water_mask() = 0;
		// Draws one baked chunk into the open mask, replacing what is there: its alpha is data (room), not opacity.
		// Only its top-left visible_width x visible_height px are drawn (a map-edge chunk is cropped to the map).
		virtual void draw_water_chunk(const texture& chunk, int dest_x, int dest_y, int visible_width,
		                              int visible_height) = 0;
		// Closes the mask and runs the pass over the world layer drawn so far, back on the world layer.
		virtual void end_water(const water_pass& pass) = 0;
		// HB-0721: inside the world layer, before begin_water_mask: draws now go to the fish layer (world layer size,
		// cleared to black) until end_water_fish; the pass adds it under the surface. False = nothing opened.
		[[nodiscard]] virtual bool begin_water_fish() = 0;
		virtual void end_water_fish() = 0;

		// --- the 3D player models (wave 5; the GPU renderer on Vulkan only) ---
		// Whether this backend can draw models at all; false = every body stays a sprite.
		[[nodiscard]] virtual bool models_available() = 0;
		// Uploads a whole mesh once; no_model_mesh when the backend cannot.
		[[nodiscard]] virtual model_mesh_id upload_model_mesh(const model_gpu_mesh& mesh) = 0;
		// The frame's ONE model pre-pass, before the world layer: draws[i] into its own atlas cell, at the resolution
		// the last world layer was shown at; the atlas adds pages until every draw has a cell. Returns how many were
		// drawn (cells[i] filled for each): fewer only when the GPU refuses a page.
		[[nodiscard]] virtual std::size_t render_model_cells(std::span<const model_draw> draws,
		                                                     std::span<model_cell> cells) = 0;
		// A page of the atlas the cells live in, drawn like any sprite sheet (straight alpha; the cells are opaque or
		// empty); nullptr for a page the pre-pass has not made.
		[[nodiscard]] virtual const texture* model_atlas(std::size_t page) const = 0;
		// The character sheet's 3D doll: `draw` rendered now into the doll target, one cell `cell_side` texels square
		// (the model_cell geometry), ahead of the frame's draws that sample it. False when it cannot (no model path,
		// the target refused); `cell` is filled on true. The target is drawn like an atlas page (straight alpha).
		[[nodiscard]] virtual bool render_model_doll(const model_draw& draw, int cell_side, model_cell& cell) = 0;
		[[nodiscard]] virtual const texture* model_doll_target() const = 0;

		// --- the output-space composite (the 3D bodies at the window's resolution) ---
		// Inside the world layer's sprite pass: every textured draw until end_output_capture is held back and drawn
		// at end_world_layer over the UPSCALED world, at the output resolution, each pixel hidden as the sprite pass
		// would have hidden it and lit by the light layer: under what the sprite pass drew after it (the order stamp,
		// below; `draw_index` is the drawer's place in the sorted list), and where a large object's nearer column
		// covers it (the walk-behind test at `subject_row`, depth_row_biased; `reveal` how that part shows in the
		// bubble). `walk_exempt` (a corpse, drawn before every object) skips the walk-behind test. `shift_x/y` (world
		// px, under one) move every held sprite draw (hair, gear) to the body's unrounded position, so at the output
		// resolution it glides rather than stepping a whole world px at a time; an atlas cell is drawn there already
		// and is not moved again. False (draw as before) when unavailable: no world layer, or the shader cannot run.
		// Must balance; not nestable.
		[[nodiscard]] virtual bool begin_output_capture(std::size_t draw_index, float subject_row, bubble_reveal reveal,
		                                                bool walk_exempt, float shift_x, float shift_y) = 0;
		// Inside a capture: the next held sprite draws move a further (dx, dy) world px, under one (the sprite hair
		// riding the 3D head's unrounded height); 0, 0 ends it. Reset by begin_output_capture; ignored outside one.
		virtual void nudge_output_capture(float dx, float dy) = 0;
		virtual void end_output_capture() = 0;
		// False once the output-space composite has failed here (latched): the bodies then draw in the sprite pass.
		[[nodiscard]] virtual bool output_composite_available() const = 0;
		// After the sprite pass: the order stamp the composite reads. Every item drawn after the first held body (and
		// not itself held) stamps its silhouette between begin and end in order_stamp_tint(...); a character sets
		// its walk-behind row first (set_order_subject), anything else clears it. Draw only on true; end is safe.
		[[nodiscard]] virtual bool begin_order_stamp() = 0;
		virtual void set_order_subject(bool walk_tested, float subject_row) = 0;
		virtual void end_order_stamp() = 0;
		// Inside the world layer, after the sprite pass: the rest of the world's draws go to the late layer, which is
		// composited over the output-space bodies (grass over their feet, effects over them). True when open.
		[[nodiscard]] virtual bool open_late_layer() = 0;
#ifdef DEF_CLAUDE_TESTING
		// The bridge's model_atlas dump: `draws` rendered as a pre-pass into a private showcase target (the live atlas
		// is never touched), written as a PNG (waits on the GPU). `drawn` = how many cells were filled.
		[[nodiscard]] virtual bool save_model_showcase(std::span<const model_draw> draws, std::span<model_cell> cells,
		                                               const std::filesystem::path& output_path,
		                                               std::size_t& drawn) = 0;
#endif

		// --- the grass blades (HB-0742) ---
		// Whether the grass shader can run here (it needs the depth stamp's shader too); false = no grass at all.
		[[nodiscard]] virtual bool grass_available() const = 0;
		// The world layer's size in target px (the view plus its margin and world_overscan_bottom_px), as
		// begin_world_layer made it; 0 before.
		virtual void world_layer_size(int& width, int& height) const = 0;
		// Inside the world layer: copies what is drawn so far (the ground) for the blades' colour. False = no copy.
		[[nodiscard]] virtual bool capture_grass_ground() = 0;
		// The baked blades the GPU holds, by the field's chunk key (HB-0745): an upload is sent with the next
		// draw_grass, and a chunk may be dropped to make room for another. hold says whether it is still held, and keeps
		// a held one for the next draw_grass: hold every chunk the frame draws before uploading any.
		[[nodiscard]] virtual bool hold_grass_chunk(int chunk) = 0;
		virtual void upload_grass_chunk(int chunk, std::span<const grass_gpu_blade> blades) = 0;
		virtual void forget_grass_chunks() = 0;
		// Grass turned off: every GPU buffer and texture the blades use is let go (made again by the next draw_grass).
		virtual void release_grass() = 0;
		// High turned to Standard: the late layer only High draws into is let go.
		virtual void release_grass_late_layer() = 0;
		// After the sprites: lays this frame's blades out on the GPU and draws them, coloured from the captured ground
		// and dropped behind nearer art in this frame's depth stamp. No stamp, no draw. Standard draws onto the world
		// layer now; High draws over the composited world at end_world_layer, so every world draw from here on goes to
		// a late layer composited over the blades (lit by the light layer as the world is). False = nothing drawn.
		virtual bool draw_grass(const grass_pass& pass) = 0;
		// HB-0884: the grass_pass::press_stamp of the last pass whose press jobs ran over an intact press map; 0 when
		// none has, or the map was lost since. Any other stamp than the one sent means every page must be made again.
		[[nodiscard]] virtual std::uint64_t grass_press_stamp() const = 0;
#ifdef DEF_CLAUDE_TESTING
		// What the GPU side of the last draw_grass did, for the bridge's frame read-out.
		struct grass_gpu_stats
		{
			std::size_t resident_chunks = 0;
			std::size_t pool_blades = 0;     // the blade pool's capacity
			std::size_t pool_used = 0;
			std::size_t upload_bytes = 0;    // chunks and per-frame data sent by the last draw
			double record_ms = 0.0;          // CPU: building and submitting the compute passes
			int layer_width = 0;             // the blades' layer (High: output px)
			int layer_height = 0;
		};
		[[nodiscard]] virtual grass_gpu_stats last_grass_gpu_stats() const = 0;
		// The model atlas and composite, for the bridge: pages made, cells a page holds at the cell size in texels, the
		// texels per world px, and the last frame's output-space draws and their capture scopes.
		struct model_output_stats
		{
			std::size_t pages = 0;
			std::size_t cells_per_page = 0;
			int cell_side = 0;
			float texels_per_pixel = 1.0f;
			std::size_t composited_draws = 0;
			std::size_t capture_scopes = 0;
			double composite_ms = 0.0; // the last world layer's output composite, CPU (steady clock)
		};
		[[nodiscard]] virtual model_output_stats last_model_output_stats() const = 0;
		// HB-0884's press map overlay: ask the next draw_grass to copy the map back, and the newest copy that has arrived
		// (`serial` changes with each): page after page of grass_press_page_px float4s (strength, body strength, push)
		virtual void want_grass_press_map() = 0;
		[[nodiscard]] virtual std::span<const float> grass_press_map(std::uint64_t& serial) = 0;
#endif

		// Collects the union of every textured draw's destination rect (draw space) until the end; false when
		// nothing was drawn. The bubble measures the local player's layers with it. Not nestable.
		virtual void begin_draw_bounds() = 0;
		[[nodiscard]] virtual bool end_draw_bounds(rect& bounds) = 0;

#ifdef DEF_CLAUDE_TESTING
		// Blits the depth stamp over the current target: red = whole tile row, green = fraction of a row, transparent = ground.
		virtual void debug_blit_depth() = 0;

		// Reads one pixel of the occluder stamp (world-target pixels) back to the CPU; false when it holds nothing.
		[[nodiscard]] virtual bool debug_read_occluder(int x, int y, color& out) = 0;
#endif

		// Alpha-blended filled rectangle - screen fades, dialog shading.
		virtual void fill_rect(const rect& area, const color& fill) = 0;

		// Scissor stack; nested clips intersect. Push/pop must balance within a frame.
		virtual void push_clip(const rect& area) = 0;
		virtual void pop_clip() = 0;

		// Circular clip scope: draws are clipped to the disc inscribed in `bounds` (UI-logical). Not nestable;
		// falls back to a rectangular clip if the off-screen target cannot be created.
		virtual void push_circle_clip(const rect& bounds) = 0;
		virtual void pop_circle_clip() = 0;

		// --- UI scale scope ---
		// Scales every draw and clip rect about (pivot_x, pivot_y) until pop_scale. Not nestable.
		virtual void push_scale_about(float scale, int pivot_x, int pivot_y) = 0;
		virtual void pop_scale() = 0;

		// --- UI translation scope ---
		// Shifts every draw and clip rect by a fractional UI-logical amount until pop_translation, so a whole-pixel
		// layout can follow a world anchor between UI pixels (say bubbles, HB-0452). Not nestable.
		virtual void push_translation(float offset_x, float offset_y) = 0;
		virtual void pop_translation() = 0;

#ifdef DEF_CLAUDE_TESTING
		// Textured draws and texture changes (a draw whose texture differs from the previous draw's) in the last
		// presented frame, split at the world composite: world = inside the world layer, ui = everything else.
		struct draw_stats
		{
			std::uint32_t world_draws = 0;
			std::uint32_t world_texture_changes = 0;
			std::uint32_t ui_draws = 0;
			std::uint32_t ui_texture_changes = 0;
			// HB-0691: the solid fills (not textured, so outside the draw counts) and the multi-quad batches
			// (draw_text_quads, draw_pixel_quads, additive quads; each is also one textured draw above)
			std::uint32_t fills = 0;
			std::uint32_t quad_batches = 0;
		};
		[[nodiscard]] virtual draw_stats last_draw_stats() const = 0;
		// The counts of the frame still being drawn, so a caller can difference them around its own draws.
		[[nodiscard]] virtual draw_stats building_draw_stats() const = 0;

		// Saves the current frame to a PNG (the agent bridge's hb_screenshot command). A non-empty `region` (output
		// pixels) reads back and encodes only that rect; an empty one is the whole output. The PNG is encoded and
		// written off the main thread and renamed into place. With `return_early` the file appears shortly AFTER
		// this returns true (a `.failed` marker appears instead on failure); otherwise the call waits for it.
		virtual bool save_screenshot(const std::filesystem::path& output_path, const rect& region,
		                             bool return_early) = 0;

		// Scales all subsequent drawing by (scale_x, scale_y) until reset to 1,1 (the debug map overview).
		virtual void set_render_scale(float scale_x, float scale_y) = 0;

		// Applies or clears the green probe fragment shader; a no-op on a backend with no GPU device.
		virtual void set_shader_probe(bool enabled) = 0;

		// The bridge's injected mouse (UI-logical): the drawn cursor sits there until the real mouse moves.
		virtual void agent_set_cursor(int logical_x, int logical_y) = 0;

		// The bridge's inverse projections: the OUTPUT pixel (a screenshot pixel) output_to_logical maps onto a
		// UI-logical point, and map_ui_to_world undone (world-logical back to UI-logical).
		virtual void logical_to_output(int logical_x, int logical_y, int& output_x, int& output_y) const = 0;
		virtual void map_world_to_ui(int world_x, int world_y, int& ui_x, int& ui_y) const = 0;
		// HB-0838: the GPU frames-in-flight cap last applied; 0 = no GPU device, so no cap
		[[nodiscard]] virtual int agent_frames_in_flight() const = 0;
#endif

		[[nodiscard]] virtual std::string_view get_backend_name() const = 0;
	};

	// One tinted blit in `blend`: the one tint_blend dispatch every sheet draw shares (sprites, the model cells).
	inline void draw_tinted_blend(renderer& target, const texture& sheet, const rect& source, int x, int y,
	                              const color& tint, tint_blend blend)
	{
		if (blend == tint_blend::additive)
		{
			target.draw_tinted_additive(sheet, source, x, y, tint);
		}
		else if (blend == tint_blend::subtractive)
		{
			target.draw_tinted_subtractive(sheet, source, x, y, tint);
		}
		else if (blend == tint_blend::mark)
		{
			target.draw_tinted_mark(sheet, source, x, y, tint);
		}
		else
		{
			target.draw_tinted(sheet, source, x, y, tint);
		}
	}

	// RAII for the UI translation scope: the shift holds for the guard's lifetime, so no return path leaks it.
	class translation_scope
	{
	public:
		translation_scope(renderer& target, float offset_x, float offset_y)
			: m_target(target)
		{
			m_target.push_translation(offset_x, offset_y);
		}
		~translation_scope()
		{
			m_target.pop_translation();
		}
		translation_scope(const translation_scope&) = delete;
		translation_scope& operator=(const translation_scope&) = delete;

	private:
		renderer& m_target;
	};

} // namespace hb::client
