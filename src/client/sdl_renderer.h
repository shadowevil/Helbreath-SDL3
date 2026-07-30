#pragma once

#include "renderer.h"
#include "window.h"

#include <vector>

struct SDL_Renderer;
struct SDL_Texture;
// The GPU-backend types a custom fragment shader needs. Forward-declared rather than including SDL_gpu.h,
// because this header is included widely and pulling SDL's GPU API in behind it would put a large header
// in front of every translation unit that merely wants to draw something.
struct SDL_GPUShader;
struct SDL_GPURenderState;

namespace hb::client
{

struct graphics_settings;

class sdl_renderer final : public renderer
{
public:
	// logical_width/height: the fixed game view (640x480) the renderer presents and scales to fill
	// the window. settings drive vsync, the magnify filter, and the presentation mode.
	sdl_renderer(window& target, const graphics_settings& settings, int logical_width, int logical_height);
	~sdl_renderer() override;

	sdl_renderer(const sdl_renderer&) = delete;
	sdl_renderer& operator=(const sdl_renderer&) = delete;

	void clear(const color& clear_color) override;
	void present() override;

	void apply_settings(const graphics_settings& settings) override;
	void set_ui_fill(bool fill) override;
	void get_output_size(int& width, int& height) const override;
	void get_window_size(int& width, int& height) const override;
	[[nodiscard]] std::vector<std::pair<int, int>> supported_resolutions() const override;
	[[nodiscard]] float logical_scale() const override;
	[[nodiscard]] float active_ui_scale() const override { return m_ui_scale_active ? m_ui_scale : 1.0f; }
	[[nodiscard]] float active_ui_pivot_x() const override { return m_ui_pivot_x; }
	[[nodiscard]] float active_ui_pivot_y() const override { return m_ui_pivot_y; }
	[[nodiscard]] int ui_width() const override { return m_ui_width; }
	void window_to_logical(int window_x, int window_y, int& logical_x, int& logical_y) const override;
	void output_to_logical(int output_x, int output_y, int& logical_x, int& logical_y) const override;
	void map_ui_to_world(int ui_x, int ui_y, int& world_x, int& world_y) const override;
	void fill_output(const color& fill) override;
	void begin_overlay() override;
	void end_overlay() override;
	[[nodiscard]] bool cursor_overlay_rect(int logical_w, int logical_h, float user_scale,
	                                       rect& out) const override;

	void begin_world_layer(int view_width, int view_height) override;
	void end_world_layer(float offset_x, float offset_y) override;
	void begin_light_layer() override;
	void end_light_layer() override;
	void add_light_fill(const color& fill) override;
	void begin_light_merge() override;
	void end_light_merge() override;
	void begin_shadow_mask() override;
	void end_shadow_mask() override;

	[[nodiscard]] std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels,
	                                                      int width, int height, bool smooth = false) override;
	void draw(const texture& source_texture, const rect& source, int dest_x, int dest_y) override;
	void draw_scaled(const texture& source_texture, const rect& source, const rect& dest) override;
	void draw_rotated(const texture& source_texture, const rect& source, const rect& dest,
	                  double angle_degrees) override;
	void draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
	                 const color& tint) override;
	void draw_tinted_additive(const texture& source_texture, const rect& source, int dest_x, int dest_y,
	                          const color& tint) override;
	void draw_tinted_scaled(const texture& source_texture, const rect& source, float dest_x,
	                        float dest_y, float dest_width, float dest_height,
	                        const color& tint, bool snap = false) override;
	void draw_tinted_scaled_additive(const texture& source_texture, const rect& source, float dest_x,
	                                 float dest_y, float dest_width, float dest_height,
	                                 const color& tint, bool snap = false) override;
	void draw_tinted_scaled_max(const texture& source_texture, const rect& source, float dest_x,
	                            float dest_y, float dest_width, float dest_height,
	                            const color& tint) override;
	void draw_tinted_scaled_screen(const texture& source_texture, const rect& source, float dest_x,
	                               float dest_y, float dest_width, float dest_height,
	                               const color& tint) override;
	void draw_quad(const texture& source_texture, const rect& source, const float (&corner_xs)[4],
	               const float (&corner_ys)[4], const color& tint) override;
	void draw_quad_additive(const texture& source_texture, const rect& source, const float (&corner_xs)[4],
	                        const float (&corner_ys)[4], const color& tint) override;
	void fill_rect(const rect& area, const color& fill) override;
	void push_clip(const rect& area) override;
	void pop_clip() override;
	void push_circle_clip(const rect& bounds) override;
	void pop_circle_clip() override;
	void push_scale_about(float scale, int pivot_x, int pivot_y) override;
	void pop_scale() override;

#ifdef DEF_CLAUDE_TESTING
	bool save_screenshot(const std::filesystem::path& output_path) override;
	void set_render_scale(float scale_x, float scale_y) override;
	void set_shader_probe(bool enabled) override;
#endif

	[[nodiscard]] std::string_view get_backend_name() const override;

private:
	// Recomputes the magnify filter (world-target scale mode) for the current scale + filter setting:
	// NEAREST at exact integer scales (perfect, backend-independent) and for integer-perfect mode,
	// PIXELART (SDL sharp-bilinear) at fractional scales. Applied to the world target on (re)create.
	void update_world_scale_mode();

	// Drop to / restore from PHYSICAL output pixels, for a full-window overlay that must cover the
	// letterbox bars. Each flushes first: a batching backend applies the presentation live at SUBMIT
	// time, so queued draws would otherwise be re-mapped by a change made after they were issued.
	void enter_output_space();
	void leave_output_space();

#ifdef DEF_CLAUDE_TESTING
	// Probes and logs what the SELECTED backend can actually do - render targets, the three custom blend
	// modes, and whether it exposes a GPU device (the prerequisite for attaching a fragment shader).
	// Backends differ in exactly the capabilities this client leans on, and the offscreen video driver
	// quietly selects the SOFTWARE renderer, so "it worked in a headless capture" proves little.
	void log_backend_capabilities();
#endif

	// Transforms a destination x/y/w/h by the active UI-scale scope (scale about the pivot); a no-op when no
	// scope is active. snap=true edge-snaps to whole pixels so adjacent sliced chrome tiles seam-free;
	// snap=false scales smoothly (text + the panel fill - per-element snapping would wobble glyph baselines
	// and advances). Applied by every draw primitive and the clip rect so a whole dialog renders scaled.
	void apply_ui_scale(float& x, float& y, float& w, float& h, bool snap = true) const;

	// Shared body of both quad draws; `additive` picks the blend for this draw only. A member (not a
	// free function) because it needs apply_ui_scale.
	void render_quad(const texture& source_texture, const rect& source, const float (&corner_xs)[4],
	                 const float (&corner_ys)[4], const color& tint, bool additive);

	// (re)computes m_ui_width for the current output, aspect, and fill mode, and applies the UI presentation
	void apply_ui_present();

	SDL_Renderer* m_renderer = nullptr;
	// "gpu (direct3d12)" - the backend AND the API under it, built once on first ask. Mutable because
	// get_backend_name() is const and the readout calls it every frame.
	mutable std::string m_backend_name;
#ifdef DEF_CLAUDE_TESTING
	// The probe shader and the render state that carries it, both built once on first use and owned for
	// the renderer's life. Null on any backend that publishes no GPU device.
	SDL_GPUShader* m_probe_shader = nullptr;
	SDL_GPURenderState* m_probe_state = nullptr;
	bool m_probe_failed = false; // tried once and could not; do not retry every frame
#endif
	std::vector<rect> m_clip_stack;
	// off-screen world layer for sub-pixel smooth scrolling: lazily created at the view size + margin,
	// recreated if the view size changes. begin_world_layer redirects drawing here; end_world_layer
	// composites it to the window shifted by the sub-pixel remainder.
	SDL_Texture* m_world_target = nullptr;
	int m_world_target_w = 0;
	int m_world_target_h = 0;
	// off-screen light buffer (the world's ambient illumination + future local light pools), sized to the
	// world target and MULTIPLIED over it by end_light_layer.
	SDL_Texture* m_light_target = nullptr;
	int m_light_target_w = 0;
	int m_light_target_h = 0;
	// scratch buffer for the light-merge scope: pools screen-merge here against black (black makes the
	// screen an identity, so the merge is ambient-independent), then the whole buffer ADDS onto the
	// light target once. Sized to the light target; lazily (re)created.
	SDL_Texture* m_light_merge_target = nullptr;
	int m_light_merge_w = 0;
	int m_light_merge_h = 0;
	bool m_light_merge_active = false;
	// scratch for the shadow-mask scope: cleared WHITE (nothing blocked), shadow bands drawn dark, the
	// sprites stamped back to white, then the whole buffer MULTIPLIES onto the light target. A separate
	// buffer from the merge scratch because the two clear to opposite ends and composite by opposite
	// operations - sharing one would make every future edit to either a hazard for the other.
	SDL_Texture* m_shadow_mask_target = nullptr;
	int m_shadow_mask_w = 0;
	int m_shadow_mask_h = 0;
	bool m_shadow_mask_active = false;
	// what the mask composites BACK onto - whatever was the target when the scope opened. The sky's
	// shadows mask the light layer itself; a lamp's mask its own pool inside the merge scratch, which is
	// what makes a lamp's shadow remove only that lamp's light.
	SDL_Texture* m_shadow_mask_return = nullptr;
	// the requested world VIEW size (before the margin). When it differs from the 640x480 logical view
	// the world is zoomed out, so end_world_layer composites it at its OWN presentation size (it cannot
	// route through the smaller 640x480 logical view without a lossy downscale).
	int m_world_view_w = 0;
	int m_world_view_h = 0;
	// the fixed logical view (640x480) presented to the window, and the current presentation scale
	// (output pixels per logical pixel, vertical) - the value fonts bake at.
	int m_logical_width = 0;
	int m_logical_height = 0;
	// the UI logical width for the current window: m_logical_width (640) when the world is letterboxed, else
	// the screen-aspect width at m_logical_height tall, so the UI fills the window. Recomputed in apply_settings.
	int m_ui_width = 640;
	// per-screen UI fill mode: an in-game screen fills the window (UI anchored to the edges); a menu/front-end
	// screen keeps the classic 640 (4:3) centred. Set each frame by the screen manager (set_ui_fill).
	bool m_ui_fill = false;
	float m_logical_scale = 1.0f;
	// the world magnify filter chosen for the current scale/filter setting (an SDL_ScaleMode)
	int m_world_scale_mode = 0;
	// the UI/menu SDL_RendererLogicalPresentation (always aspect-correct: letterbox or integer), so
	// fill_output can disable then restore it and end_world_layer can restore it after the world blit
	int m_presentation_mode = 0;
	// the world-layer presentation: STRETCH ("widescreen", fills the output) when the aspect setting is
	// stretch, else the same aspect-correct mode as the UI. This is how the aspect setting reaches ONLY the
	// in-game world while the UI and menus stay undistorted.
	int m_world_presentation_mode = 0;
	// active UI-scale scope (push_scale_about/pop_scale): scales draws + clips about the pivot while a
	// dialog window renders. Inactive = identity, so normal drawing is untouched. Not nestable.
	bool m_ui_scale_active = false;
	float m_ui_scale = 1.0f;
	float m_ui_pivot_x = 0.0f;
	float m_ui_pivot_y = 0.0f;

	// circular-clip scope (push_circle_clip/pop_circle_clip): an off-screen compose target (LOGICAL-view
	// sized - SDL draws 1:1 into a texture target, so the avatar's logical-coord draws land directly) and a
	// circle alpha-mask (sized to the active bounds) that trims the corners. The trimmed disc is composited
	// to the window through the normal presentation, scaling it to the output. Both textures are lazily
	// created and reused; the alpha-multiply blend is composed once. Not nestable.
	SDL_Texture* m_circle_compose = nullptr; // logical-view-sized RGBA capture target
	int m_circle_compose_w = 0;
	int m_circle_compose_h = 0;
	SDL_Texture* m_circle_mask = nullptr; // alpha 255 inside the disc, 0 outside; sized to the bounds
	int m_circle_mask_w = 0;
	int m_circle_mask_h = 0;
	std::uint32_t m_alpha_mult_blend = 0;    // custom blend: dstA *= srcA, dstRGB kept (0 until composed)
	std::uint32_t m_max_blend = 0;           // custom blend: per-channel max(dst, src) (0 until composed)
	bool m_max_blend_unsupported = false;    // backend rejected the max blend; pools degrade to additive
	std::uint32_t m_screen_blend = 0;        // custom blend: screen, dst + src*(1 - dst) (0 until composed)
	bool m_screen_blend_unsupported = false; // backend rejected the screen blend; pools degrade to additive
	bool m_light_layer_active = false;       // begin_light_layer fully succeeded (end composites only then)
	bool m_circle_active = false;            // a real circular scope is open (capture target in use)
	bool m_circle_fallback = false;          // the target failed; the scope degraded to a rectangular push_clip
	rect m_circle_region{};                  // the active bounds in logical pixels (capture + composite region)
	SDL_Texture* m_circle_saved_target = nullptr; // render target to restore on pop (the window)
};

} // namespace hb::client
