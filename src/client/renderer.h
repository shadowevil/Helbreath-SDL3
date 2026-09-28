#pragma once

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	struct graphics_settings; // graphics_settings.h - applied via apply_settings()

	struct color
	{
		std::uint8_t r = 0;
		std::uint8_t g = 0;
		std::uint8_t b = 0;
		std::uint8_t a = 255;
	};

	// HOW A TINTED BLIT COMBINES with what is already on the target, carried as a value so a caller several
	// layers up can make the choice without every intermediate having to grow another entry point.
	//
	// It exists for the status body treatments (status_overlays.h, status_tint_model), and the three values
	// are the vocabulary every draw model in that catalogue is built out of: a flat wash is one `alpha`
	// pass; Berserk's self-composite is one `additive` pass over the entity's own art; and a `replace`
	// model's signed per-channel offset is one `additive` pass for the channels it pushes UP plus one
	// `subtractive` pass for the ones it pulls DOWN.
	enum class tint_blend
	{
		alpha,    // the ordinary alpha-over blend every tinted draw has always used
		additive, // source added to the framebuffer: the result can only get brighter, never darker
		// Source SUBTRACTED from the framebuffer - the only blend here that can make a pixel darker WITHOUT
		// also colouring it, which is exactly what 1999's frozen body needs (its red is pulled down some 50
		// steps and nothing is added anywhere). It needs a custom blend mode composed at run time and a
		// backend may refuse to compose one; a renderer that cannot draws NOTHING for that pass and says so
		// once, rather than falling back to alpha-over - a dark colour laid ON the sprite is a different look
		// from light taken OUT of it, not a degraded version of it.
		subtractive
	};

	struct rect
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;

		// inclusive on all edges - matching the original's hit-box tests, which the
		// screen hit rects are calibrated against
		[[nodiscard]] constexpr bool contains(int point_x, int point_y) const
		{
			return point_x >= x && point_x <= x + width && point_y >= y && point_y <= y + height;
		}
	};

	// Opaque GPU texture handle owned by whoever created it (RAII).
	class texture
	{
	public:
		virtual ~texture() = default;
	};

	// Abstract rendering interface. The draw vocabulary grows as the rendering analysis
	// (working/reference/analysis/refined/rendering.md) maps original draw operations to SDL3
	// equivalents; game code only ever talks to this interface, never to SDL directly.
	class renderer
	{
	public:
		virtual ~renderer() = default;

		virtual void clear(const color& clear_color) = 0;
		virtual void present() = 0;

		// --- display scaling (upscale the 640x480 logical view to the window) ---
		// Applies the graphics settings that affect presentation: vsync, the world magnify filter,
		// and the logical-presentation mode/scale derived from the current output size. Call at
		// startup and whenever the output size or these settings change. All game drawing stays in
		// 640x480 logical coordinates; the renderer scales it to fill the window.
		virtual void apply_settings(const graphics_settings& settings) = 0;

		// Current output size in physical pixels (the window's drawable size). Changes on a
		// fullscreen toggle or resolution change; the loop polls it to re-apply settings.
		virtual void get_output_size(int& width, int& height) const = 0;

		// Current window size in POINTS (screen coordinates). Under high-DPI this is smaller than the output
		// (pixel) size by the display's pixel density; equal on a 1:1 display. Exposed for the agent bridge's
		// coordinate diagnostic so the output-vs-window relationship is observable. (0 if there is no window.)
		virtual void get_window_size(int& width, int& height) const = 0;

		// The display's supported resolutions (deduped by width x height, ascending), for the resolution
		// chooser - always includes the 640x480 logical minimum. Empty only if the platform query fails.
		[[nodiscard]] virtual std::vector<std::pair<int, int>> supported_resolutions() const = 0;

		// Refresh rates the DISPLAY reports for one resolution, as whole numbers, ascending. The driver
		// reports fractional rates (59.951 for a nominal 60), so each is rounded and deduped - two modes
		// that differ only past the decimal point are one choice to a player. Empty when the display
		// enumerates nothing for that size, which the caller should treat as "leave it to the driver".
		[[nodiscard]] virtual std::vector<int> supported_refresh_rates() const = 0;

		// Output pixels per logical pixel on the vertical axis - the scale fonts bake at to stay
		// crisp. 1.0 before any presentation is applied.
		[[nodiscard]] virtual float logical_scale() const = 0;

		// The active dialog push-scale (push_scale_about) and its pivot. Text needs these to snap glyphs to whole
		// pixels in the FINAL presented space (presentation x this scale), so a scaled dialog does not smear text
		// off the pixel grid. active_ui_scale() is 1.0 (pivot unused) when no push-scale scope is active.
		[[nodiscard]] virtual float active_ui_scale() const = 0;
		[[nodiscard]] virtual float active_ui_pivot_x() const = 0;
		[[nodiscard]] virtual float active_ui_pivot_y() const = 0;

		// The UI logical width for the current window. The UI logical view is 480 tall always, and this wide:
		// the fixed 640 when the world is letterboxed (Borderless-letterbox), or the screen-aspect width (e.g.
		// ~853 at 16:9) when the world fills - so the UI fills the window, anchored to its edges, scaled
		// uniformly (never stretched). Screens position their chrome against this width instead of a fixed 640.
		[[nodiscard]] virtual int ui_width() const = 0;

		// The UI logical HEIGHT - the other half of the view ui_width names, so a caller that has to report or
		// clamp against the whole view does not have to restate the 480 that width comment mentions. It does
		// not vary with the window: the presentation always scales the view to fit and widens it, never
		// heightens it.
		[[nodiscard]] virtual int ui_height() const = 0;

		// Sets the per-screen UI fill mode: true = an in-game screen, the UI fills the window (ui_width spans the
		// screen aspect); false = a menu/front-end screen, the UI keeps the classic 640 (4:3) centred view. The
		// screen manager sets this from the active screen each frame; it is cheap when unchanged.
		virtual void set_ui_fill(bool fill) = 0;

		// Maps a WINDOW-POINT position into the UI logical space (real mouse hit-testing under scaling).
		// Clamped to the UI view (ui_width() x 480).
		virtual void window_to_logical(int window_x, int window_y, int& logical_x, int& logical_y) const = 0;

		// Maps an OUTPUT-PIXEL position into the UI logical space. A screenshot is captured at the render OUTPUT
		// resolution, so a pixel read off a screenshot is an output pixel - NOT a window point. window_to_logical
		// takes window points and is therefore wrong whenever output pixels != window points (high-DPI, display
		// scaling, some fullscreen paths); this maps through the output size + logical presentation rect (both in
		// output pixels), so it is correct in those cases and under letterboxing. Clamped to the UI view. The
		// external agent bridge routes screenshot-derived clicks through this so they land where expected.
		virtual void output_to_logical(int output_x, int output_y, int& logical_x, int& logical_y) const = 0;

		// Re-projects a UI-logical point (640x480, as delivered to screens) into the WORLD-logical space,
		// accounting for the world's own presentation. It is an identity unless the aspect is stretch - then the
		// world fills the whole output while the UI stays letterboxed, so a world click has to be re-projected
		// to land on the right tile. The world coordinate system itself is unchanged; only the mouse->world
		// mapping adapts to the aspect.
		virtual void map_ui_to_world(int ui_x, int ui_y, int& world_x, int& world_y) const = 0;

		// Fills the ENTIRE output (including any letterbox bars) with a solid color, bypassing the
		// logical view - for full-window overlays like the teleport fade. Alpha-blended.
		virtual void fill_output(const color& fill) = 0;

		// Full-window overlay scope: disables the logical presentation so draws between begin/end land in
		// physical OUTPUT pixels and are never clipped to the 4:3 view. For the mouse cursor, which must
		// track the mouse across the whole window - including widescreen's world-fill side strips that lie
		// outside the 4:3 letterbox. Restore with end_overlay before any normal (logical) drawing resumes.
		virtual void begin_overlay() = 0;
		virtual void end_overlay() = 0;

		// The output-pixel rect for the mouse cursor: the live mouse position (unclamped, so it reaches the
		// side strips) with a logical_w x logical_h sprite scaled by user_scale and the UI's logical->output
		// scale, so it keeps the same on-screen size as it has over the 4:3 view. Draw the cursor into this
		// rect inside a begin_overlay/end_overlay scope. False if the mouse/output cannot be queried.
		[[nodiscard]] virtual bool cursor_overlay_rect(int logical_w, int logical_h, float user_scale,
		                                               rect& out) const = 0;

		// --- world layer (sub-pixel smooth scrolling) ---
		// Begins an off-screen world layer: subsequent draws are captured to an internal target sized to the
		// view (plus a small margin). The world draws on the crisp integer grid; end_world_layer then
		// composites it to the window shifted by a sub-pixel fraction, so ground/objects/entities scroll
		// smoothly BETWEEN whole pixels at ANY refresh rate while staying pixel-perfect at a standstill. UI
		// must be drawn AFTER end_world_layer, straight to the window (never inside the layer, or it softens).
		virtual void begin_world_layer(int view_width, int view_height) = 0;
		// Ends the world layer and composites it to the window shifted by (offset_x, offset_y) sub-pixels
		// (each in [0,1), the camera's floored-away remainder); restores drawing to the window.
		virtual void end_world_layer(float offset_x, float offset_y) = 0;

		// Creates a static texture from tightly-packed RGBA8 pixels (alpha-blended). Nearest-neighbor sampled
		// by default - this is a pixel-art game - but smooth=true selects LINEAR, for full-screen UI
		// backgrounds drawn scale-to-fill so a higher-res source up/downscales smoothly instead of aliasing.
		[[nodiscard]] virtual std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels,
		                                                              int width, int height,
		                                                              bool smooth = false) = 0;

		// Blits a source rectangle of the texture 1:1 at the destination.
		virtual void draw(const texture& source_texture, const rect& source, int dest_x, int dest_y) = 0;

		// Blits a source rectangle into a destination rectangle, scaling (nearest-neighbor) to fit -
		// the minimap draws its baked map this way at the current zoom.
		virtual void draw_scaled(const texture& source_texture, const rect& source, const rect& dest) = 0;

		// Blits a source rectangle into a destination rectangle, rotated `angle_degrees` CLOCKWISE about the
		// destination's center (nearest-neighbor). For small rotating UI markers (the minimap facing arrow).
		virtual void draw_rotated(const texture& source_texture, const rect& source, const rect& dest,
		                          double angle_degrees) = 0;

		// Same, modulated by a tint color (including alpha) - used for text and fades.
		virtual void draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
		                         const color& tint) = 0;

		// Same as draw_tinted but ADDITIVELY blended (source added to the framebuffer) - for glow / motion
		// effects like the dash afterimage trail, where overlapping copies brighten. tint.a scales intensity.
		virtual void draw_tinted_additive(const texture& source_texture, const rect& source, int dest_x,
		                                  int dest_y, const color& tint) = 0;

		// Same as draw_tinted but SUBTRACTED from the framebuffer (dst - src * src_alpha), so a pixel can only
		// get darker. The `replace` status model pulls a channel down with it - 1999's frozen body takes some
		// 50 steps out of red and adds nothing anywhere, which neither alpha-over nor additive can express.
		// A backend that cannot compose the blend mode draws NOTHING and warns once (see tint_blend).
		virtual void draw_tinted_subtractive(const texture& source_texture, const rect& source, int dest_x,
		                                     int dest_y, const color& tint) = 0;

		// Blits a source rectangle into a float destination rectangle (its own size), tinted. The
		// font uses this to draw a native-resolution glyph atlas into a logical-sized rect so text
		// stays 1:1 crisp under the logical-presentation magnify instead of being bitmap-upscaled.
		// snap=true edge-snaps the destination to whole WINDOW pixels (the same seam-free rounding the 1:1
		// blitters use) - for HD-baked sliced chrome whose dense atlas pieces sample into design-sized dests;
		// default false keeps the smooth sub-pixel placement that text and stretched fills want.
		virtual void draw_tinted_scaled(const texture& source_texture, const rect& source, float dest_x,
		                                float dest_y, float dest_width, float dest_height,
		                                const color& tint, bool snap = false) = 0;

		// Same as draw_tinted_scaled but ADDITIVELY blended - for glowing scaled text (e.g. the vital-bar
		// numbers drawn over the coloured bar). tint.a scales intensity.
		virtual void draw_tinted_scaled_additive(const texture& source_texture, const rect& source, float dest_x,
		                                         float dest_y, float dest_width, float dest_height,
		                                         const color& tint, bool snap = false) = 0;

		// Same but LIGHTEN-blended: each channel keeps the BRIGHTER of source and destination, so
		// overlapping light pools in the light layer merge like bubbles instead of stacking hotter where
		// they cross. The max operation ignores blend factors, so intensity rides the tint's RGB (the caller
		// pre-scales it; tint.a is ignored) and the texture must carry its radial falloff in RGB, not alpha -
		// draw the PREMULTIPLIED glow (make_glow_premultiplied) with this, never the additive one.
		//
		// NO CALLER TODAY, and neither has draw_tinted_scaled_screen below. Every live light pool draws with
		// draw_tinted_scaled_additive. The Graphics toggle that was meant to choose between this and screen
		// ("light_screen_blend") read nothing on the draw path and was removed (.claude/design/plans/spells.md 4.79).
		// Both blends are kept DORMANT on purpose, as the accumulation model the lighting field may
		// yet merge with (in_game_screen.cpp render(), the note where the light layer ends) - a missing caller
		// here is not a licence to delete them.
		virtual void draw_tinted_scaled_max(const texture& source_texture, const rect& source, float dest_x,
		                                    float dest_y, float dest_width, float dest_height,
		                                    const color& tint) = 0;

		// Same but SCREEN-blended: dst + src * (1 - dst), i.e. a + b - a*b. Where max merges shapes but
		// throws intensity away (two overlapping pools are no brighter than one) and additive keeps
		// intensity but blows past white, screen does both - it is bounded at full by construction, so a
		// merge point brightens without ever clipping. Equal sources at half intensity read 1.5x for two,
		// 1.75x for three, 1.88x for four: overlaps TRANSFORM into one shape rather than stack. It is also
		// commutative AND associative, so that result does not depend on the order the pools are drawn in.
		// Like the max blend it has NO source-alpha term, so the source must arrive fully formed: falloff in
		// the texture's RGB, intensity pre-scaled into the tint's RGB (tint.a is ignored) - draw the
		// PREMULTIPLIED glow (make_glow_premultiplied) with this, never the alpha-falloff one.
		virtual void draw_tinted_scaled_screen(const texture& source_texture, const rect& source, float dest_x,
		                                       float dest_y, float dest_width, float dest_height,
		                                       const color& tint) = 0;

		// Blits a source rectangle onto an arbitrary 4-corner quad (corners in TL, TR, BR, BL order), tinted.
		// The projected-shadow renderer draws its light-invariant baked silhouette as a sheared parallelogram
		// with this - the light direction/length live in the corner positions, so a moving light source costs
		// no texture rebuild. Corners are in the same logical space as every other primitive.
		virtual void draw_quad(const texture& source_texture, const rect& source, const float (&corner_xs)[4],
		                       const float (&corner_ys)[4], const color& tint) = 0;

		// The same quad blended ADDITIVELY - what a light-emitting shape at an arbitrary angle needs (a
		// lightning channel). Alpha-blending such a shape can never out-run the background, so at night it
		// reads as washed-out grey; adding lets overlapping passes accumulate and blow the core to white.
		virtual void draw_quad_additive(const texture& source_texture, const rect& source,
		                                const float (&corner_xs)[4], const float (&corner_ys)[4],
		                                const color& tint) = 0;

		// The world's LIGHT LAYER (must nest inside begin/end_world_layer): begin redirects drawing to an
		// offscreen light buffer cleared to BLACK - "no light at all" - and end composites that buffer
		// MULTIPLICATIVELY over the world layer (world * light), so darkness scales the scene's own colours
		// and can never wash the art out. Between the two calls every source ADDS its contribution: the sun
		// and the moon as full-view fills (add_light_fill), the player's artificial focus pool next, then
		// lamps and effects as pools through the merge scope below. Additive contributions commute, so that
		// order is free EXCEPT against the cloud pass: the focus light is deliberately added AFTER it and is
		// never routed through a celestial fill, because it is artificial and must not dim under an overcast.
		// Moving it earlier would lose the player behind every cloud.
		// NOTHING IS LIT FOR FREE - an emitterless frame composites
		// to black, and daylight is the sun's fill reaching the top of the range rather than the absence of
		// a light pass. That is what makes the sun occludable: you cannot occlude a clear colour. The UI
		// draws after end_world_layer, unaffected.
		//
		// The clear is BLACK AND OPAQUE, and the alpha matters as much as the colour: end's MUL takes
		// (1 - srcA) as its destination factor and end_light_merge's ADD carries srcRGB * srcA, so both
		// composites are a pure multiply only while this buffer's alpha stays full. Every blend that writes
		// here is chosen to leave dstA alone for exactly that reason.
		virtual void begin_light_layer() = 0;
		virtual void end_light_layer() = 0;

		// Adds a UNIFORM contribution across the whole light buffer - the shape a celestial emitter has,
		// being far enough away to have neither a centre nor a falloff. This is the sun's and the moon's
		// entire draw, and it is what the layer's old `ambient` clear parameter became: the one contributor
		// that used to arrive as a clear instead of a draw, which is precisely why it could never be
		// occluded, masked or ordered against anything else.
		//
		// The contribution is the fill's RGB at face value: fill.a is IGNORED and the draw is made fully
		// opaque, because the additive blend carries srcRGB * srcA and an exact 8-bit add needs srcA at
		// full - intensity must be pre-scaled into the RGB (light_source's fill accessors do that). dstA is
		// left untouched so the buffer stays opaque for the MUL composite.
		//
		// Ignored outside an active light layer, and that guard is mandatory rather than defensive: the
		// ambient used to be begin's own clear and could not be misdirected, whereas after a failed begin an
		// unguarded fill would land on the WORLD target and additively wash the entire scene. It is ignored
		// inside a begin/end_light_merge scope as well - a full-view fill belongs to the layer, never to the
		// pool scratch, where end_light_merge's single ADD would then smear it over every pixel it merges.
		//
		// It covers the buffer rather than taking a rect on purpose: the buffer is the world layer's view
		// size PLUS its smooth-scroll margin, which the caller does not know, so a rect-shaped call would
		// invite passing the view and leaving an unlit fringe that only shows once the composite shifts it
		// into frame. Unlike the clear it replaces, though, a fill IS bounded by the viewport and scissored
		// by any clip - it covers everything only because a render target's own view carries no logical
		// presentation and nothing inside the light layer sets either. Keep it that way.
		virtual void add_light_fill(const color& fill) = 0;

		// A MERGE SCOPE inside the light layer: draws between the two calls land in a scratch buffer
		// cleared to BLACK, and end composites the whole buffer back onto the light layer with ONE
		// additive blit.
		//
		// WHAT IT IS FOR TODAY IS ONE LAMP'S SHADOWS (in_game_screen.cpp, the pool loop). A lamp with a shadow
		// caster in its pool draws that pool into the scratch ALONE - additively, draw_tinted_scaled_additive,
		// like every live pool - then opens begin/end_shadow_mask inside the scope, whose multiply lands on the
		// scratch it opened over, and end ADDs the masked pool back. So the lamp's shadow removes that lamp's
		// light and nothing else; the same mask drawn straight into the layer would darken the sky term and every
		// other pool beneath it. Pools do NOT screen- or max-merge on any live path - both blends are dormant
		// (see draw_tinted_scaled_max above) - which this comment claimed they did until 2026-09-10.
		//
		// THE BLACK START IS LOAD-BEARING, for the mask's sake: a multiply removes only what is in the buffer it
		// lands on, so the scratch must hold this pool and nothing else. With additive pools it is not a hue
		// question - adding into black and then adding the result is the same sum as adding directly.
		//
		// IF A MERGE BLEND COMES BACK, the black start becomes load-bearing a second way, and that analysis is
		// kept because it is the trap. Screening n pools straight onto a COLORED destination D gives, per channel,
		//     L_c = D_c + (1 - D_c) * (1 - prod_i(1 - p_ic))
		// - a per-channel GAIN of (1 - D_c) on the whole merged field. Against the moon's full fill
		// light_moon_fill {56, 68, 100} those gains are 0.780 / 0.733 / 0.608, so every pool would come out dimmer
		// AND warm-biased, where screening against black is the identity. A per-channel max against a colored
		// destination hue-shifts the falloff ring the same way. And the layer's own black start does not rescue
		// either: by the time the pools draw, the layer already holds the celestial fills and the cloud shadows.
		// Removing the scratch is a behaviour change, not a cleanup.
		// Not nestable; must balance inside begin/end_light_layer.
		virtual void begin_light_merge() = 0;
		virtual void end_light_merge() = 0;

		// THE SHADOW MASK scratch: cleared to WHITE (= nothing blocked), drawn into with dark shadow bands,
		// and MULTIPLIED over the light layer at end. White is an exact no-op, so only what is actually drawn
		// removes light.
		//
		// It exists because a shadow drawn straight into the light layer darkens whatever a pixel happens to
		// contain - and that includes the CASTER, whose own band is anchored at its own contact row and so
		// necessarily overlaps its feet (user report: "an entity or object's own shadow overlays itself").
		// A shadow lies on the GROUND; it must not dim the thing standing on it. Collecting the bands here
		// first means the sprites can be stamped back to white (shadow_caster::draw_silhouette) before the
		// mask lands, which is the only way to say "not here" without a depth buffer.
		//
		// It composites back onto whatever was the target when it opened, and that choice carries the meaning:
		// opened directly inside the light layer it removes SKY light; opened inside a light-merge scope it
		// removes only the pool being merged, which is what makes a lamp's shadow subtract that lamp's own
		// contribution rather than everything underneath it.
		// Not nestable; must balance inside begin/end_light_layer (or inside a light-merge scope).
		virtual void begin_shadow_mask() = 0;
		virtual void end_shadow_mask() = 0;

		// --- THE SECOND LIGHT LAYER: over-exposure ---
		//
		// The light layer above is a MULTIPLY, so light there is bounded by construction: `world * light` with
		// light in [0,1] can only ever bring a pixel UP TO its own painted colour, never past it. Accumulating
		// harder does not help - the buffer clamps at white and white is the identity. That ceiling is why a
		// lightning strike could not flash, why a fireball could not blow out, and why a glowing effect had to
		// be blitted into the light buffer just to stop the night dimming it.
		//
		// This layer removes the ceiling. It is a second full-size buffer cleared to BLACK, accumulated
		// additively, and composited with ADD onto the world AFTER the multiply has landed - so what it carries
		// is added on top of a finished, already-lit frame and can drive any pixel past its painted value.
		//
		// THE SPLIT IS DERIVED, NEVER AUTHORED. A contributor computes one scalar `amount` (its tint
		// multiplier); the part at or below 1.0 belongs to the multiply layer, and only the EXCESS comes here.
		// So nothing gains a bloom knob: an emitter authored below 1.0 never touches this layer at all, and one
		// authored above it blooms by exactly how far it overshoots.
		//
		// FILLS MUST NEVER COME HERE. The sun and the moon cover the whole view, so an over-exposed fill is a
		// white frame; celestial contributions cap at the multiply layer.
		//
		// It draws INSIDE the world layer (before end_world_layer), so the UI above is untouched - and unlike
		// the multiply layer it is NOT shadow-masked: a bright burst fills the shadows it crosses instead of
		// showing them as dark bands inside its own glow.
		//
		// Cleared BLACK and opaque: the ADD composite carries srcRGB * srcA, so an empty buffer contributes
		// exactly zero only while its alpha stays full. Same rule as the light layer - leave dstA alone.
		virtual void begin_overexpose_layer() = 0;
		virtual void end_overexpose_layer() = 0;

		// --- THE DEPTH STAMP: what is in front of what, without a depth buffer ---
		//
		// The light layer composites ONCE over a finished frame, so it cannot know whether a pixel belongs to
		// something standing in front of a light or behind it - which is why a character between the camera and
		// a lamp is lit as though lit from the front. Fixing that needs the one thing a 2D sprite does not
		// carry: depth.
		//
		// It is DERIVED, never authored. The world pass already sorts by (tile_y, tile_x), so this buffer holds
		// that same sort row per pixel: every sprite stamps its own footprint carrying its own row, and a light
		// then compares against it. Nothing new is placed, measured or authored - the key already exists and is
		// already the rule the scene is drawn by.
		//
		// GROUND IS NOT STAMPED, deliberately. The tile under a screen pixel is a pure function of that pixel
		// and the camera origin, so the ground's row is computed rather than drawn - which keeps this pass to
		// the sprites and off the thousands of tiles behind them. The buffer therefore clears to ALPHA ZERO
		// meaning "no sprite here, use the ground", and a stamp writes opaque.
		//
		// Unlike the light layers this one is never composited - it is SAMPLED, by the shader that does the
		// comparison. end_depth_stamp only restores the previous target.
		//
		// TRUE IF AND ONLY IF THE DEPTH BUFFER IS NOW THE RENDER TARGET, and the caller must stamp ONLY then.
		// That is not a defensive habit, it is the whole reason this reports at all: every failure exit (no
		// world layer, a target that cannot be created, a bind that fails) leaves the PREVIOUS target live, so a
		// caller that stamps anyway paints the encoded row silhouettes straight onto the VISIBLE FRAME. The
		// sprite pass that follows hides only what it paints OPAQUE over them, so what a failed allocation
		// actually shows the player is row-coded colour bleeding around and through the scene's own sprites -
		// instead of light that quietly stops being occluded. A void return could not express that difference,
		// and the caller took the corruption; hence [[nodiscard]].
		//
		// end_depth_stamp is SAFE TO CALL UNCONDITIONALLY - it does nothing unless a scope is open - so the
		// bool governs the DRAWS between the two calls, not whether the pair has to balance. Both shapes are
		// therefore legal: gate only the stamp, or gate stamp and end together.
		[[nodiscard]] virtual bool begin_depth_stamp() = 0;
		virtual void end_depth_stamp() = 0;

		// CAN this backend actually deliver the depth compare? This is a separate question from "did
		// begin_depth_lit succeed", and it cannot be folded into that call, because on SDL_GPU's D3D12 backend
		// that call SUCCEEDS AND STILL DELIVERS NOTHING: the shader, the sampler and the render state all create
		// cleanly, and SDL only fails at PIPELINE creation - per draw, deep inside the renderer, where it drops
		// the draw and returns success from every function a caller can check. The symptom is not an error
		// message but a night with no lamp pools, no effect glow and no fireflies, with nothing in the log to
		// say why. So the capability has to be reported from what is knowable UP FRONT (whether a GPU device
		// exists at all, and which driver is behind it) rather than from a call that reports success either way.
		//
		// WHAT A TRUE ANSWER IS AND IS NOT WORTH. The driver half of it is a NAME MATCH: the implementation
		// tests the backend name for the one driver measured to behave this way, because that string is the
		// only thing that differs before a draw is attempted - the shader, the sampler, the render state and
		// the uniform upload all report success there. So true means "nothing KNOWN to swallow the draws is in
		// the way", never "the compare is guaranteed to land"; a second driver with the same bug would answer
		// true until someone is bitten by it and names it. The only signal that could promise more is a test
		// draw whose result is read back, and paying a readback stall at startup to pre-empt a bug in one
		// driver is a worse trade than a name.
		//
		// This is a BACKEND question, deliberately not a per-frame one: it does not report whether this frame's
		// depth stamp has been produced yet. A caller that skipped stamping on a false answer would then never
		// produce a stamp, and the path could never come up again - so per-frame readiness stays with
		// begin_depth_lit, and this answers only "is the feature available on this machine at all".
		//
		// A false answer means the caller should take the pre-shader path: draw the light exactly as it drew
		// before this feature existed. That is the correct degradation for a feature that only ever REMOVES
		// light - the frame is over-lit rather than unlit.
		[[nodiscard]] virtual bool depth_lit_available() const = 0;

		// Scopes a run of light draws so they READ that stamp: a fragment shader multiplies each one down
		// wherever a sprite standing in front of this light occupies the pixel. `light_row` is the light's own
		// tile row in the stamp's view-relative units; `row_softness` is how many rows the cut ramps over, so
		// an occluder's edge is a falloff rather than a cliff.
		//
		// Returns FALSE when the backend cannot take a fragment shader - every backend but the GPU-backed one,
		// today - when the GPU driver is one known to drop the draws instead (see depth_lit_available), and when
		// this frame has no successfully cleared depth stamp to compare against. That is a capability report,
		// not an error: the caller draws exactly as it always did and the light washes the frame as it did
		// before, which is the correct degradation for a feature that only ever removes light.
		//
		// Must balance, and must not wrap anything but light draws: the state stays bound until end.
		[[nodiscard]] virtual bool begin_depth_lit(float light_row, float row_softness) = 0;
		virtual void end_depth_lit() = 0;

#ifdef DEF_CLAUDE_TESTING
		// Blits the depth stamp over the current target so it can be LOOKED AT. A buffer whose whole job is to
		// hold a number nobody ever sees is exactly the kind of thing that can be wrong for a week, so the
		// cheapest possible way to check it belongs here rather than in a memory of what it should contain.
		// Red is the tile row, green the column; transparent means no sprite stamped, i.e. ground.
		virtual void debug_blit_depth() = 0;
#endif

		// Alpha-blended filled rectangle - screen fades, dialog shading.
		virtual void fill_rect(const rect& area, const color& fill) = 0;

		// Scissor stack: drawing is clipped to the intersection-free top rect until popped
		// (textbox overflow control). Push/pop must balance within a frame.
		virtual void push_clip(const rect& area) = 0;
		virtual void pop_clip() = 0;

		// Circular clip scope: SDL has only a rectangular scissor, so to clip a round avatar (the HUD portrait
		// ring, future party frames) to its disc this captures the draws between push/pop to an off-screen
		// target, trims everything outside the circle inscribed in `bounds` (multiplying the captured alpha by a
		// circle mask), then composites the rounded result back in place. `bounds` is in UI-logical coordinates,
		// like push_clip. Not nestable; must balance within a frame. Falls back to a plain rectangular clip if
		// the off-screen target cannot be created (the corners then show, but nothing is lost).
		virtual void push_circle_clip(const rect& bounds) = 0;
		virtual void pop_circle_clip() = 0;

		// --- UI scale scope (scale a group of draws about a pivot) ---
		// Scales every subsequent draw (position AND size) and clip rect about (pivot_x, pivot_y) by `scale`
		// until the matching pop_scale. Used to render an in-game dialog window at the user's UI scale while it
		// stays anchored on the pivot (its centre). Pivot is in 640x480 logical coordinates. Not nestable - one
		// scope at a time; push/pop must balance within a frame like push_clip/pop_clip.
		virtual void push_scale_about(float scale, int pivot_x, int pivot_y) = 0;
		virtual void pop_scale() = 0;

#ifdef DEF_CLAUDE_TESTING
		// Saves the current frame to a PNG (the agent bridge's hb_screenshot command).
		virtual bool save_screenshot(const std::filesystem::path& output_path) = 0;

		// Scales all subsequent drawing coordinates and sizes by (scale_x, scale_y) until reset to
		// 1,1. Used by the debug whole-map overview to zoom the ground out to fit the window. Reset
		// to 1,1 before drawing anything that must stay at native size (UI, cursor).
		virtual void set_render_scale(float scale_x, float scale_y) = 0;

		// Applies (true) or clears (false) the in-code probe fragment shader over subsequent draws. Exists to
		// answer "does the custom-shader chain work end to end" by LOOKING - the probe tints hard green - so
		// that the per-pixel lighting built on top of it starts from a proven pipeline rather than a hopeful
		// one. Silently does nothing on a backend that exposes no GPU device (only the `gpu` renderer does).
		virtual void set_shader_probe(bool enabled) = 0;
#endif

		[[nodiscard]] virtual std::string_view get_backend_name() const = 0;
	};

} // namespace hb::client
