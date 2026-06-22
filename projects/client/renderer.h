#pragma once

#include "shared/util/claude_testing.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>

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
// (docs/analysis/refined/rendering.md) maps original draw operations to SDL3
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

	// Output pixels per logical pixel on the vertical axis - the scale fonts bake at to stay
	// crisp. 1.0 before any presentation is applied.
	[[nodiscard]] virtual float logical_scale() const = 0;

	// Maps a point in window/output pixels into 640x480 logical space (mouse hit-testing under
	// scaling). Clamped to the logical view.
	virtual void window_to_logical(int window_x, int window_y, int& logical_x, int& logical_y) const = 0;

	// Fills the ENTIRE output (including any letterbox bars) with a solid color, bypassing the
	// logical view - for full-window overlays like the teleport fade. Alpha-blended.
	virtual void fill_output(const color& fill) = 0;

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

	// Creates a static texture from tightly-packed RGBA8 pixels (alpha-blended,
	// nearest-neighbor sampled - this is a pixel-art game).
	[[nodiscard]] virtual std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels,
	                                                              int width, int height) = 0;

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

	// Blits a source rectangle into a float destination rectangle (its own size), tinted. The
	// font uses this to draw a native-resolution glyph atlas into a logical-sized rect so text
	// stays 1:1 crisp under the logical-presentation magnify instead of being bitmap-upscaled.
	virtual void draw_tinted_scaled(const texture& source_texture, const rect& source, float dest_x,
	                                float dest_y, float dest_width, float dest_height,
	                                const color& tint) = 0;

	// Same as draw_tinted_scaled but ADDITIVELY blended - for glowing scaled text (e.g. the vital-bar
	// numbers drawn over the coloured bar). tint.a scales intensity.
	virtual void draw_tinted_scaled_additive(const texture& source_texture, const rect& source, float dest_x,
	                                         float dest_y, float dest_width, float dest_height,
	                                         const color& tint) = 0;

	// Alpha-blended filled rectangle - screen fades, dialog shading.
	virtual void fill_rect(const rect& area, const color& fill) = 0;

	// Scissor stack: drawing is clipped to the intersection-free top rect until popped
	// (textbox overflow control). Push/pop must balance within a frame.
	virtual void push_clip(const rect& area) = 0;
	virtual void pop_clip() = 0;

	// --- UI scale scope (scale a group of draws about a pivot) ---
	// Scales every subsequent draw (position AND size) and clip rect about (pivot_x, pivot_y) by `scale`
	// until the matching pop_scale. Used to render an in-game dialog window at the user's UI scale while it
	// stays anchored on the pivot (its centre). Pivot is in 640x480 logical coordinates. Not nestable - one
	// scope at a time; push/pop must balance within a frame like push_clip/pop_clip.
	virtual void push_scale_about(float scale, int pivot_x, int pivot_y) = 0;
	virtual void pop_scale() = 0;

#ifdef DEF_CLAUDE_TESTING
	// Saves the current frame to a PNG (agent/test tooling; see --screenshot).
	virtual bool save_screenshot(const std::filesystem::path& output_path) = 0;

	// Scales all subsequent drawing coordinates and sizes by (scale_x, scale_y) until reset to
	// 1,1. Used by the debug whole-map overview to zoom the ground out to fit the window. Reset
	// to 1,1 before drawing anything that must stay at native size (UI, cursor).
	virtual void set_render_scale(float scale_x, float scale_y) = 0;
#endif

	[[nodiscard]] virtual std::string_view get_backend_name() const = 0;
};

} // namespace hb::client
