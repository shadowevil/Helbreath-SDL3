#pragma once

#include "grass_bake.h" // the edge intrusion's tunables (HB-0808)
#include "renderer.h"
#include "sdl_grass.h"
#include "sdl_model.h"
#include "window.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;
struct SDL_FColor;
struct SDL_FRect;
struct SDL_Vertex;
// SDL GPU types forward-declared so this header does not pull SDL_gpu.h into every includer.
struct SDL_GPUDevice;
struct SDL_GPUShader;
struct SDL_GPURenderState;
struct SDL_GPUSampler;
struct SDL_GPUTexture;
struct SDL_GPUTextureSamplerBinding;

namespace hb::client
{

	struct graphics_settings;
	struct shader_blob;
	enum class shader_format;

	class sdl_renderer final : public renderer
	{
	public:
		// logical_width/height: the fixed game view (640x480) presented and scaled to fill the window.
		sdl_renderer(window& target, const graphics_settings& settings, int logical_width, int logical_height);
		~sdl_renderer() override;

		sdl_renderer(const sdl_renderer&) = delete;
		sdl_renderer& operator=(const sdl_renderer&) = delete;

		void clear(const color& clear_color) override;
		void present() override;

		// presentation and coordinate mapping
		void apply_settings(const graphics_settings& settings) override;
		void set_ui_fill(bool fill) override;
		void get_output_size(int& width, int& height) const override;
		void get_window_size(int& width, int& height) const override;
		[[nodiscard]] std::vector<std::pair<int, int>> supported_resolutions() const override;
		[[nodiscard]] std::vector<int> supported_refresh_rates() const override;
		[[nodiscard]] float logical_scale() const override;
		[[nodiscard]] float active_ui_scale() const override { return m_ui_scale_active ? m_ui_scale : 1.0f; }
		[[nodiscard]] float active_ui_pivot_x() const override { return m_ui_pivot_x; }
		[[nodiscard]] float active_ui_pivot_y() const override { return m_ui_pivot_y; }
		[[nodiscard]] int ui_width() const override { return m_ui_width; }
		[[nodiscard]] int ui_height() const override { return m_logical_height; }
		void window_to_logical(int window_x, int window_y, int& logical_x, int& logical_y) const override;
		void output_to_logical(int output_x, int output_y, int& logical_x, int& logical_y) const override;
		void map_ui_to_world(int ui_x, int ui_y, int& world_x, int& world_y) const override;
		void fill_output(const color& fill) override;
		void begin_overlay() override;
		void end_overlay() override;
		[[nodiscard]] bool cursor_overlay_rect(int logical_w, int logical_h, float user_scale,
		                                       rect& out) const override;

		// world, light and depth layers
		void begin_world_layer(int view_width, int view_height) override;
		void end_world_layer(float offset_x, float offset_y) override;
		void begin_light_layer() override;
		void end_light_layer() override;
		void add_light_fill(const color& fill) override;
		void begin_light_merge() override;
		void end_light_merge() override;
		void begin_shadow_mask() override;
		void end_shadow_mask() override;
		void begin_overexpose_layer() override;
		void end_overexpose_layer() override;
		[[nodiscard]] bool begin_depth_stamp() override;
		void end_depth_stamp() override;
		[[nodiscard]] bool depth_lit_available() const override;
		[[nodiscard]] bool begin_depth_lit(float light_row, float row_softness) override;
		void end_depth_lit() override;
		void prewarm_depth_lit() override;
		[[nodiscard]] bool walk_behind_available() const override;
		[[nodiscard]] bool begin_occluder_stamp() override;
		void end_occluder_stamp() override;
		[[nodiscard]] bool begin_player_mask() override;
		void end_player_mask() override;
		[[nodiscard]] bool begin_column_depth(const column_depth_rows& columns) override;
		void end_column_depth() override;
		[[nodiscard]] bool begin_walk_behind(float subject_row, bubble_reveal reveal) override;
		[[nodiscard]] bool begin_depth_cut(float subject_row, bubble_reveal reveal) override;
		void end_stamp_test() override;
		[[nodiscard]] bool bubble_available() const override;
		void set_bubble(const see_through_bubble& bubble) override;
		void set_bubble_mask(const bubble_mask& mask) override;
		[[nodiscard]] bool begin_bubble_fade() override;
		void end_bubble_fade() override;
		[[nodiscard]] bool smoke_available() const override;
		[[nodiscard]] bool begin_smoke(const smoke_noise& noise) override;
		void end_smoke() override;
		[[nodiscard]] bool ground_depth_available() const override;
		[[nodiscard]] bool begin_smoke_depth(const smoke_noise* noise, const ground_depth& depth) override;
		[[nodiscard]] bool water_available() const override;
		[[nodiscard]] bool begin_water_mask() override;
		void draw_water_chunk(const texture& chunk, int dest_x, int dest_y, int visible_width,
		                      int visible_height) override;
		void end_water(const water_pass& pass) override;
		[[nodiscard]] bool begin_water_fish() override;
		void end_water_fish() override;
		[[nodiscard]] bool models_available() override;
		[[nodiscard]] model_mesh_id upload_model_mesh(const model_gpu_mesh& mesh) override;
		[[nodiscard]] std::size_t render_model_cells(std::span<const model_draw> draws,
		                                             std::span<model_cell> cells) override;
		[[nodiscard]] const texture* model_atlas(std::size_t page) const override;
		[[nodiscard]] bool render_model_doll(const model_draw& draw, int cell_side, model_cell& cell) override;
		[[nodiscard]] const texture* model_doll_target() const override { return m_model_doll.get(); }
		[[nodiscard]] bool begin_output_capture(std::size_t draw_index, float subject_row, bubble_reveal reveal,
		                                        bool walk_exempt, float shift_x, float shift_y) override;
		void nudge_output_capture(float dx, float dy) override;
		[[nodiscard]] bool output_composite_available() const override { return !m_model_composite_failed; }
		[[nodiscard]] bool begin_order_stamp() override;
		void set_order_subject(bool walk_tested, float subject_row) override;
		void end_order_stamp() override;
		void end_output_capture() override;
		[[nodiscard]] bool open_late_layer() override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] model_output_stats last_model_output_stats() const override { return m_model_stats; }
		[[nodiscard]] bool save_model_showcase(std::span<const model_draw> draws, std::span<model_cell> cells,
		                                       const std::filesystem::path& output_path, std::size_t& drawn) override;
#endif
		[[nodiscard]] bool grass_available() const override;
		void world_layer_size(int& width, int& height) const override;
		[[nodiscard]] bool capture_grass_ground() override;
		[[nodiscard]] bool hold_grass_chunk(int chunk) override;
		void upload_grass_chunk(int chunk, std::span<const grass_gpu_blade> blades) override;
		void forget_grass_chunks() override;
		void release_grass() override;
		void release_grass_late_layer() override;
		bool draw_grass(const grass_pass& pass) override;
		[[nodiscard]] std::uint64_t grass_press_stamp() const override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] grass_gpu_stats last_grass_gpu_stats() const override { return m_grass_stats; }
		void want_grass_press_map() override;
		[[nodiscard]] std::span<const float> grass_press_map(std::uint64_t& serial) override;
#endif
		void begin_draw_bounds() override;
		[[nodiscard]] bool end_draw_bounds(rect& bounds) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] draw_stats last_draw_stats() const override;
		[[nodiscard]] draw_stats building_draw_stats() const override;
		void debug_blit_depth() override;
		[[nodiscard]] bool debug_read_occluder(int x, int y, color& out) override;
#endif

		// textures and draws
		[[nodiscard]] std::unique_ptr<texture> create_texture(const std::uint8_t* rgba_pixels, int width, int height,
		                                                      bool smooth = false,
		                                                      ui_smoothing smoothing = ui_smoothing::never) override;
		void draw(const texture& source_texture, const rect& source, int dest_x, int dest_y) override;
		void draw_scaled(const texture& source_texture, const rect& source, const rect& dest) override;
		void draw_rotated(const texture& source_texture, const rect& source, const rect& dest,
		                  double angle_degrees) override;
		void draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
		                 const color& tint) override;
		void draw_tinted_additive(const texture& source_texture, const rect& source, int dest_x, int dest_y,
		                          const color& tint) override;
		void draw_tinted_subtractive(const texture& source_texture, const rect& source, int dest_x, int dest_y,
		                             const color& tint) override;
		void draw_tinted_mark(const texture& source_texture, const rect& source, int dest_x, int dest_y,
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
		void draw_tinted_scaled_blend(const texture& source_texture, const rect& source, float dest_x, float dest_y,
		                              float dest_width, float dest_height, const color& tint,
		                              tint_blend blend) override;
		[[nodiscard]] bool ui_rect_to_pixels(float x, float y, float width, float height,
		                                     rect& pixels) const override;
		void draw_at_pixels(const texture& source_texture, const rect& source, const rect& pixels,
		                    const color& tint, pixel_blend blend, double angle_degrees) override;
		[[nodiscard]] std::uint64_t frame_serial() const override { return m_frame_serial; }
		[[nodiscard]] bool ui_pairs_wanted() const override;
		void draw_quad(const texture& source_texture, const rect& source, const quad_corners& corner_xs,
		               const quad_corners& corner_ys, const color& tint) override;
		void draw_quad_additive(const texture& source_texture, const rect& source, const quad_corners& corner_xs,
		                        const quad_corners& corner_ys, const color& tint) override;
		void draw_quads_additive(const texture& source_texture, const rect& source,
		                         std::span<const tinted_quad> quads) override;
		void draw_pixel_quads(const texture& source_texture, std::span<const pixel_quad> quads,
		                      const color& tint, pixel_blend blend) override;
		void draw_text_quads(const texture& atlas, std::span<const text_quad> quads, bool additive) override;
		void fill_rect(const rect& area, const color& fill) override;

		// clip and scale scopes
		void push_clip(const rect& area) override;
		void pop_clip() override;
		void push_circle_clip(const rect& bounds) override;
		void pop_circle_clip() override;
		void push_scale_about(float scale, int pivot_x, int pivot_y) override;
		void pop_scale() override;
		void push_translation(float offset_x, float offset_y) override;
		void pop_translation() override;

#ifdef DEF_CLAUDE_TESTING
		bool save_screenshot(const std::filesystem::path& output_path, const rect& region, bool return_early) override;
		void set_render_scale(float scale_x, float scale_y) override;
		void set_shader_probe(bool enabled) override;
		void agent_set_cursor(int logical_x, int logical_y) override;
		void logical_to_output(int logical_x, int logical_y, int& output_x, int& output_y) const override;
		void map_world_to_ui(int world_x, int world_y, int& ui_x, int& ui_y) const override;
		[[nodiscard]] int agent_frames_in_flight() const override;
#endif

		[[nodiscard]] std::string_view get_backend_name() const override;

	private:
		// The SDL-backed texture handle create_texture hands out.
		class sdl_texture final : public texture
		{
		public:
			sdl_texture(SDL_Texture* native, ui_smoothing smoothing);
			~sdl_texture() override;

			sdl_texture(const sdl_texture&) = delete;
			sdl_texture& operator=(const sdl_texture&) = delete;

			[[nodiscard]] SDL_Texture* get_native() const
			{
				return m_native;
			}

			[[nodiscard]] ui_smoothing smoothing() const
			{
				return m_smoothing;
			}

		private:
			SDL_Texture* m_native = nullptr;
			ui_smoothing m_smoothing = ui_smoothing::never;
		};

		// One window size the resolution chooser offers.
		struct offered_resolution
		{
			int width = 0;
			int height = 0;
		};

		// backend selection and debugging
		static constexpr std::string_view preferred_render_driver = "gpu"; // the only backend with an SDL_GPUDevice
		static constexpr std::string_view preferred_gpu_driver = "vulkan"; // SDL_GPU's D3D12 drops custom shaders
		static constexpr std::string_view depth_lit_blocked_gpu_driver = "direct3d12"; // matched in the backend name
		static constexpr std::string_view render_driver_override_variable = "HB_RENDER_DRIVER";
		static constexpr std::string_view gpu_debug_variable = "HB_GPU_DEBUG";
		static constexpr char gpu_debug_enabled_value = '1';
		static constexpr std::string_view sdl_hint_enabled = "1";
		static constexpr int vsync_every_refresh = 1; // SDL_SetRenderVSync: present on every vblank
		static constexpr std::uint32_t default_frames_in_flight = 2; // SDL_GPU's value when a device is made
		static constexpr std::uint32_t low_lag_frames_in_flight = 1; // the lowest SDL_SetGPUAllowedFramesInFlight takes

		// shader setup
		static constexpr std::string_view shader_entry_point = "main";
		static constexpr std::uint32_t probe_shader_samplers = 1;       // the sprite at t0
		static constexpr std::uint32_t depth_shader_samplers = 2;       // the sprite at t0, the depth stamp at t1
		static constexpr std::uint32_t depth_shader_uniform_buffers = 2; // its block sits at b1, so slots 0..1
		static constexpr std::uint32_t depth_uniform_slot = 1;          // SDL owns slot 0 for its own constants
		static constexpr std::size_t depth_uniform_floats = 4;          // texel w, texel h, light row, softness
		static constexpr std::uint32_t depth_state_sampler_bindings = 1; // one stamp at t1, for every stamp reader
		// the walk-behind pair (HB-0341): the column stamp reads only its silhouette; the test reads the occluder too
		static constexpr std::uint32_t column_shader_samplers = 1;        // the silhouette at t0
		static constexpr std::uint32_t walk_shader_samplers = 3;          // the sprite at t0, the occluder at t1, the mask at t2
		static constexpr std::size_t column_header_floats = 4;            // origin, width, count, row step
		static constexpr std::size_t walk_header_floats = 4;              // texel w, texel h, row, coverage cut
		// the see-through bubble (HB-0342): the fade reads only its sprite; both shaders end with the same two lines
		static constexpr std::uint32_t bubble_shader_samplers = 2;        // the sprite at t0, the footprint mask at t1
		// centre, core axes, margin, feather, amount, whole; then the mask's area and size lines (HB-0681)
		static constexpr std::size_t bubble_uniform_floats = 16;
		// HB-0681: the mask texture's fixed size in texels (the largest bubble, with room); the used part is uploaded
		static constexpr int bubble_mask_texture_size = bubble_mask_max_texels;
		static constexpr int bubble_mask_bytes_per_texel = 4; // RGBA32: SDL has no one-channel texture format
		static constexpr std::size_t walk_uniform_floats = walk_header_floats + bubble_uniform_floats;
		static constexpr float bubble_reveal_whole = 1.0f;                // the shaders' flag: draw a hidden pixel unfaded
		// the teleport smoke (HB-0348): the shader reads only its density field; the noise is computed, not sampled
		static constexpr std::uint32_t smoke_shader_samplers = 1;         // the field at t0
		static constexpr std::size_t smoke_uniform_floats = 12;           // world map, drift, shape: three float4 lines
		// its ground-depth build (HB-0355) also reads the occluder stamp, and adds four lines and the owner's rows
		static constexpr std::uint32_t smoke_depth_shader_samplers = 2;   // the field at t0, the occluder at t1
		static constexpr std::size_t smoke_depth_line_floats = 12;        // ground, owner rect, owner columns
		static constexpr std::size_t smoke_depth_uniform_floats =
			smoke_uniform_floats + smoke_depth_line_floats + column_depth_max_columns;
		static constexpr float ground_kept = 1.0f;    // the shader's keep flags: this part of the draw survives
		static constexpr float ground_dropped = 0.0f; // and this part is discarded
		static constexpr float smoke_plain = 1.0f;    // the shader's plain flag: the texture as drawn, no noise
		static constexpr float smoke_noised = 0.0f;   // the field broken up by the noise
		// the water surface (HB-0714): the world copy at t0, the view mask at t1, the fish layer at t2 (HB-0721);
		// area, motion, look, froth, fish lines
		static constexpr std::uint32_t water_shader_samplers = 3;
		static constexpr std::size_t water_uniform_floats = 20;
		static constexpr std::uint8_t water_dry_level = 0; // the mask's clear: no water, 16 px or more up the bank
		static constexpr std::uint8_t water_fish_clear_level = 0; // the fish layer's clear: black, adds no light
		static constexpr int water_box_margin_px = 1; // the pass box's outward rounding past the chunks' edges (HB-0884)
		static constexpr float water_unused_uniform = 0.0f;       // the fish line's spare lane
		// the grass blades (HB-0742, HB-0745, grass_blades.hlsl): the ground copy at t0, then the stamp and the blades
		// (Standard), or the stamp, the light layer and the two blade layers (High), then the bubble's footprint mask
		// and the player mask (HB-0743); area, depth, layer, place, edge, body lines, then the bubble's four
		static constexpr std::uint32_t grass_shader_samplers = 5;
		static constexpr std::uint32_t grass_resolve_samplers = 7;
		static constexpr std::size_t grass_resolve_bindings = grass_resolve_samplers - 1;
		static constexpr std::size_t grass_header_floats = 24;
		static constexpr std::size_t grass_uniform_floats = grass_header_floats + bubble_uniform_floats;
		static constexpr float grass_tone_range = 2.5f; // grass_compute.hlsl tone_range (keep in step)
		static constexpr float grass_lit = 1.0f;        // the resolve's light flag: multiply by the light layer
		static constexpr float grass_unlit = 0.0f;
		static constexpr float grass_unused_uniform = 0.0f; // the body line's spare lane
		static constexpr float grass_player_mask_on = 1.0f; // the body line's z: the player mask holds this frame's
		static constexpr float grass_player_mask_off = 0.0f;
		// HB-0808: the edge intrusion's line (grass_blades.hlsl edge), from grass_bake's tunables
		static constexpr float grass_intrusion_depth = static_cast<float>(grass_bake::intrusion_depth_px);
		static constexpr float grass_intrusion_noise_rate = static_cast<float>(1.0 / grass_bake::intrusion_noise_cell_px);
		static constexpr float grass_intrusion_share = static_cast<float>(grass_bake::intrusion_tuft_share);
		// HB-0747: the press window in stamp rows, from grass_pass::press_front_px plus one step of the stamp's 8-bit row
		// fraction, so the body's own rounded row never falls just outside it
		[[nodiscard]] static float grass_press_window_rows(float press_front_px);
		// the anti-aliasing sampler (HB-0396): one band line, output px plus a share of one texel
		static constexpr std::uint32_t aa_shader_samplers = 1;            // the sprite at t0
		static constexpr std::size_t aa_uniform_floats = 4;               // band px, texel share, pair blend, unused
		static constexpr float aa_percent_per_unit = 100.0f;              // a strength percent over its 0..1 fraction
		static constexpr float world_aa_base_band = 1.0f;                 // 0% = PIXELART's one-output-px seam
		static constexpr float ui_aa_full_band = 1.0f;                    // the UI's 100%: a one-output-px seam
		static constexpr float circle_clear_margin = 1.0f;                // logical px: output edges round outward
		static constexpr float circle_content_band = 1.0f;                // the disc's content, as its PIXELART blit
		static constexpr int world_aa_unshaded_linear_from = 50;          // shaderless: from here on, LINEAR

		// pixel values
		static constexpr std::uint8_t channel_max = 255;
		static constexpr float channel_max_f = 255.0f;
		static constexpr std::uint8_t light_layer_dark_level = 0; // the light layer starts with no light
		static constexpr std::uint8_t light_layer_opaque = 255;   // and at full alpha, so its composites stay pure
		static constexpr std::uint8_t transparent_level = 0;      // cleared RGBA: nothing drawn here yet

		// geometry
		static constexpr int world_layer_margin = 2; // covers the [0,1) composite shift plus the linear sample
		static constexpr int quad_index_count = 6;   // two triangles
		static constexpr std::array<int, quad_index_count> quad_indices{0, 1, 2, 0, 2, 3};
		static constexpr float pixel_center_offset = 0.5f;
		static constexpr float circle_rim_feather = 0.5f; // half-pixel ramp either side of the circle's rim

		// The curated window sizes (4:3, 16:9, ultrawide, 16:10), capped at the desktop at query time.
		static constexpr std::array<offered_resolution, 24> offered_resolutions{{
			// 4:3
			{640, 480}, {800, 600}, {1024, 768}, {1152, 864}, {1280, 960}, {1400, 1050}, {1600, 1200}, {1920, 1440},
			// 16:9
			{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800}, {3840, 2160},
			// 21:9 and 32:9 ultrawide
			{2560, 1080}, {3440, 1440}, {3840, 1600}, {5120, 2160}, {3840, 1080}, {5120, 1440}, {7680, 2160},
			// 16:10, the one non-listed shape common enough on laptops to be worth offering
			{1280, 800}, {1920, 1200},
		}};

		// The curated render rates; the display's own rates are unioned in at query time.
		static constexpr std::array<int, 19> offered_refresh_rates{
			{24, 30, 48, 50, 60, 70, 75, 80, 85, 90, 100, 120, 144, 165, 180, 200, 240, 300, 360}};

		[[nodiscard]] static const sdl_texture& to_sdl(const texture& source_texture);

		// shader blob selection, shared by the probe and the depth shader
		[[nodiscard]] static std::uint32_t to_sdl_shader_format(shader_format format);
		[[nodiscard]] static std::string_view shader_format_name(shader_format format);
		[[nodiscard]] static const shader_blob* choose_shader_blob(std::span<const shader_blob> blobs,
		                                                           std::uint32_t available_formats);

		// The GPU device behind the renderer, or nullptr on a backend that exposes none.
		[[nodiscard]] SDL_GPUDevice* gpu_device() const;

		// Recomputes the world target's magnify filter for the current scale and filter setting.
		void update_world_scale_mode();

		// Drop to / restore from physical output pixels; each flushes first, since a batching backend
		// applies the presentation at submit time.
		void enter_output_space();
		void leave_output_space();

		// A world-sized buffer of encoded rows: cleared transparent, sampled NEAREST by a shader, never composited.
		struct stamp_target
		{
			SDL_Texture* texture = nullptr;
			int width = 0;
			int height = 0;
			bool active = false;             // a scope is open and owes a restore
			SDL_Texture* return_to = nullptr;
			bool valid = false;              // set only by a successful clear; a failed bind leaves undefined VRAM
		};

		// The shared body of begin_depth_stamp and begin_occluder_stamp. `readers` are the render states that bind
		// this texture; they are dropped BEFORE any recreate, so a failed create never leaves one holding a freed handle.
		[[nodiscard]] bool begin_stamp(stamp_target& stamp, std::span<SDL_GPURenderState** const> readers,
		                               std::string_view what);
		void end_stamp(stamp_target& stamp, std::string_view what);
		void destroy_stamp_reader(SDL_GPURenderState*& reader);
		// The shared body of begin_walk_behind and begin_depth_cut: the walk-behind shader against `stamp`, its state
		// built on first use in `state` (a reader of that stamp).
		[[nodiscard]] bool begin_stamp_test(SDL_GPURenderState*& state, const stamp_target& stamp, float subject_row,
		                                    bubble_reveal reveal, std::string_view what);

		// One embedded fragment shader for this device, or nullptr (logged as a capability, not a fault).
		[[nodiscard]] SDL_GPUShader* create_fragment_shader(std::span<const shader_blob> blobs, std::uint32_t samplers,
		                                                    std::uint32_t uniform_buffers, std::string_view what);
		// The POINT sampler every stamp is read through; false when it cannot be created.
		[[nodiscard]] bool ensure_point_sampler(std::string_view what);
		// A clamped sampler, POINT or LINEAR; nullptr (logged) when it cannot be created.
		[[nodiscard]] SDL_GPUSampler* create_clamped_sampler(bool linear, std::string_view what);
		// A render state for `shader` that also binds `sampled` (a stamp) at t1, or binds nothing extra when null.
		// `sampled_second`, when set, is bound at t2 after it (the walk-behind test also reads the footprint mask).
		// `sampler` replaces the point sampler for every binding (the water mask is read LINEAR).
		[[nodiscard]] SDL_GPURenderState* create_render_state(SDL_GPUShader* shader, SDL_Texture* sampled,
		                                                      std::string_view what,
		                                                      SDL_Texture* sampled_second = nullptr,
		                                                      SDL_GPUSampler* sampler = nullptr);
		// The same for raw GPU textures, each with its own sampler (t1 onward, in order).
		[[nodiscard]] SDL_GPURenderState* create_render_state(SDL_GPUShader* shader,
		                                                      std::span<const SDL_GPUTextureSamplerBinding> bindings,
		                                                      std::string_view what);
		// Pushes `params` at the uniform slot and binds the state; false on failure.
		[[nodiscard]] bool bind_render_state(SDL_GPURenderState* state, std::span<const float> params,
		                                     std::string_view what);

		// The smoke noise's three uniform lines in target pixels (the render scale applied).
		[[nodiscard]] std::array<float, smoke_uniform_floats> smoke_noise_uniforms(const smoke_noise& noise) const;

		// The bubble's uniform lines in target pixels (the render scale applied), `whole` in the last float.
		[[nodiscard]] std::array<float, bubble_uniform_floats> bubble_uniforms(float reveal, float whole) const;
		// HB-0743: the grass's bubble lines (the faint reveal while a bubble is live, else none), and the mask texture it
		// binds (`fallback` when there is none; the lines then say no mask)
		[[nodiscard]] std::array<float, bubble_uniform_floats> grass_bubble_uniforms() const;
		[[nodiscard]] SDL_GPUTexture* grass_mask_binding(SDL_GPUTexture* fallback) const;
		// HB-0743: the player mask's binding (`fallback` until it exists), and the body line's z: on only while it holds
		// this frame's under a live bubble
		[[nodiscard]] SDL_GPUTexture* grass_player_binding(SDL_GPUTexture* fallback) const;
		[[nodiscard]] float grass_player_flag() const;

		// Grows the open draw-bounds capture by one destination rect; a no-op when none is open.
		void note_draw_bounds(float x, float y, float width, float height);
		// HB-0884: every draw reports here, so the late and over-expose layers know whether anything landed in them
		void note_layer_draw();

		// The cold half of begin_depth_lit: builds `depth_state` (and the shader and sampler it needs) when null;
		// false, latching m_depth_shader_failed, when this backend cannot.
		[[nodiscard]] bool ensure_depth_state(SDL_GPURenderState*& depth_state);

		// The warm half of begin_depth_lit: push this light's row to the pool's `depth_state` and bind it.
		[[nodiscard]] bool set_depth_lit_uniforms(SDL_GPURenderState* depth_state, float light_row, float row_softness);

		// True when the backend name contains depth_lit_blocked_gpu_driver; logs once the first time.
		[[nodiscard]] bool depth_lit_backend_blocked() const;

#ifdef DEF_CLAUDE_TESTING
		// Logs what the selected backend can do: render targets, the custom blends, a GPU device.
		void log_backend_capabilities();
#endif

		// Target pixels per UI-logical unit and the whole-pixel origin the rasteriser draws from, for the current
		// render target: the window under the UI presentation, or 1:1 for a texture target or the output-space overlay.
		void ui_pixel_transform(float& offset_x, float& offset_y, float& scale_x, float& scale_y) const;

		// The composed screen blend (dst + src * (1 - dst)), or 0 when this backend has no custom blends.
		[[nodiscard]] std::uint32_t screen_blend_mode();

		// Transforms a destination rect by the active UI-scale scope; snap=true edge-snaps to window pixels.
		void apply_ui_scale(float& x, float& y, float& w, float& h, bool snap = true) const;

		// The one blended textured draw behind the additive / subtractive / lighten / screen wrappers: sets `blend`,
		// modulates, draws, restores BLEND. False, with nothing drawn, when the backend refuses the blend.
		bool draw_blended(const texture& source_texture, const rect& source, const SDL_FRect& dest, const color& tint,
		                  std::uint8_t alpha_mod, bool snap, std::uint32_t blend);
		// Logs a refused blend once per `flag`; the caller says what the player loses.
		void warn_blend_unsupported(bool& flag, std::string_view blend_name, std::string_view consequence);
		// the composed custom blends, made on first use (0 until then)
		[[nodiscard]] std::uint32_t subtractive_blend();
		[[nodiscard]] std::uint32_t mark_blend();
#ifdef DEF_CLAUDE_TESTING
		// Counts one textured draw and, when `drawn` is not the previous draw's texture, one texture change.
		void note_texture_draw(const SDL_Texture* drawn);
		// Counts one successful blended draw on the frame, by which blend it used (the perf.frame marks).
		void note_blend_draw(std::uint32_t blend);
#endif
		// Shared body of both quad draws; `additive` picks the blend for this draw only.
		void render_quad(const texture& source_texture, const rect& source, const quad_corners& corner_xs,
		                 const quad_corners& corner_ys, const color& tint, bool additive);
		// One quad's four vertices into `out` (render_quad's own: per-vertex tint, UI-scale applied) and its
		// bounds noted, exactly as render_quad does for a single quad.
		void quad_vertices(const quad_corners& corner_xs, const quad_corners& corner_ys, const color& tint,
		                   const quad_corners& corner_us, const quad_corners& corner_vs, SDL_Vertex* out);

		// SDL_BLENDMODE_BLEND, the ordinary alpha-over blend (this header does not include SDL; the .cpp asserts it)
		static constexpr std::uint32_t sdl_blend_alpha = 1;
		// How submit_quad_batch draws: the blend for this draw only, whether the pixel-art filter replaces the
		// texture's own for it, and whether UI anti-aliasing may bind around it (as for one draw_tinted_scaled).
		struct quad_batch_style
		{
			std::uint32_t blend = sdl_blend_alpha; // an SDL_BlendMode
			bool pixel_art = false;
			bool ui_aa = false;
		};
		// The ONE batched-quad draw behind draw_text_quads, draw_pixel_quads and draw_quads_additive: `write(index,
		// texture_w, texture_h, out)` fills quad `index`'s four vertices (TL, TR, BR, BL), its bounds the caller's;
		// this adds the two triangles each, sets the style, counts and submits ONE SDL_RenderGeometry, and restores the
		// shared texture. False, with nothing drawn, when the texture has no size or the backend refuses the blend.
		template <typename quad_writer>
		bool submit_quad_batch(const sdl_texture& source, std::size_t quad_count, const quad_batch_style& style,
		                       quad_writer&& write);
		// A tint as the vertex colour SDL would use for it as a colour and alpha mod (each channel over 255).
		[[nodiscard]] static SDL_FColor vertex_color_of(const color& tint);
		// One axis-aligned quad's four vertices (TL, TR, BR, BL) from its corner positions and texture coordinates,
		// laid out as SDL_RenderTexture lays out its own quad.
		static void rect_vertices(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
		                          const SDL_FColor& tint, SDL_Vertex* out);

		// (re)computes m_ui_width for the current output, aspect, and fill mode, and applies the UI presentation
		void apply_ui_present();

		// The anti-aliasing sampler (HB-0396). Its shaders and three states (world, UI, circle) are built once, on the
		// first strength above 0; a failure latches the feature off and the draws fall back to SDL's own filters.
		[[nodiscard]] bool ensure_aa_states();
		// Each state's band, uploaded only when a strength changes, so a state is never re-uniformed mid-frame.
		void update_aa_uniforms();
		// Binds the UI state the texture asks for (seam or pair) around one textured draw when UI anti-aliasing is on.
		[[nodiscard]] bool begin_ui_aa(const sdl_texture& source);
		void end_ui_aa(bool bound);
		// pop_circle_clip's composite with UI anti-aliasing on: the output-resolution capture goes back 1:1, the disc
		// cut per OUTPUT pixel by the shader.
		void composite_circle_rim(const SDL_FRect& region);

		SDL_Renderer* m_renderer = nullptr;
		// "gpu (vulkan)": the backend and the API under it, built on first ask (the readout asks every frame)
		mutable std::string m_backend_name;

#ifdef DEF_CLAUDE_TESTING
		// the probe shader and its render state, built once on first use
		SDL_GPUShader* m_probe_shader = nullptr;
		SDL_GPURenderState* m_probe_state = nullptr;
		bool m_probe_failed = false; // tried once and could not; do not retry every frame
#endif

		// The depth-aware light shader and a bounded POOL of states for it, taken in turn: SDL flushes its queued
		// draws whenever a state already used in the current batch is given new uniforms, so one state per light
		// row cost one flush per bind (HB-0365's sparks bind one row each). With a pool, a bind gives its uniforms
		// to a state the batch has not used yet; past depth_state_pool_size binds in one batch the turn comes back
		// round to a used state, and SDL's own flush-before-new-uniforms keeps that correct, as before. Outside the
		// testing guard: occlusion is a game feature, and begin_depth_stamp drops every state wherever it
		// recreates the texture they bind.
		static constexpr std::size_t depth_state_pool_size = 64;
		SDL_GPUShader* m_depth_shader = nullptr;
		std::array<SDL_GPURenderState*, depth_state_pool_size> m_depth_states{};
		std::size_t m_depth_state_next = 0; // the pool's next turn
		// submit_quad_batch's vertex and index scratch, kept so a batch never allocates once warm
		std::vector<SDL_Vertex> m_quad_batch_vertices;
		std::vector<int> m_quad_batch_indices;
		SDL_GPUSampler* m_point_sampler = nullptr; // shared by every stamp reader
		bool m_depth_shader_failed = false; // same one-shot rule as the probe
		// any custom state bound between a begin and its end (one at a time); present() sweeps a leak
		bool m_custom_state_bound = false;
		mutable bool m_depth_backend_reported = false; // depth_lit_backend_blocked has logged its line

		// The walk-behind pair (HB-0341), built once on first use; either failing latches the feature off.
		SDL_GPUShader* m_column_shader = nullptr;
		SDL_GPURenderState* m_column_state = nullptr;
		SDL_GPUShader* m_walk_shader = nullptr;
		SDL_GPURenderState* m_walk_state = nullptr; // binds the occluder stamp; dropped wherever that is recreated
		SDL_GPURenderState* m_depth_cut_state = nullptr; // HB-0747: the same shader on the depth stamp
		bool m_walk_behind_failed = false;
		// HB-0747: a stamp test's shader samples the draw's texture, so a fill inside one draws this white texel instead
		bool m_depth_cut_bound = false; // HB-0747: a depth-cut scope is open, so fills go through the white texel
		SDL_Texture* m_white_texel = nullptr; // created once on first use
		bool m_white_texel_failed = false;    // its creation failed once; fills keep SDL's own path
		[[nodiscard]] bool fill_through_texel(const SDL_FRect& dest, const color& fill);

		// The see-through bubble (HB-0342): the fade shader, built once on first use; a failure latches it off.
		SDL_GPUShader* m_bubble_shader = nullptr;
		SDL_GPURenderState* m_bubble_state = nullptr;
		bool m_bubble_failed = false;
		see_through_bubble m_bubble{};    // this frame's (set_bubble)
		bool m_bubble_uniforms_stale = true; // the fade state's uniforms predate the last set_bubble
		// HB-0681: the footprint mask, one fixed texture both shaders sample; only the used corner is rewritten
		SDL_Texture* m_bubble_mask_texture = nullptr;
		bubble_mask m_bubble_mask{};              // this frame's geometry (its `texels` span is not kept)
		bool m_bubble_mask_active = false;        // this frame has a mask in the texture
		std::vector<std::uint8_t> m_bubble_mask_upload; // the expanded RGBA rows, kept so an upload never allocates
		[[nodiscard]] bool ensure_bubble_mask_texture();

		// The teleport smoke (HB-0348): its shader and state, built once on first use; a failure latches it off.
		SDL_GPUShader* m_smoke_shader = nullptr;
		SDL_GPURenderState* m_smoke_state = nullptr;
		bool m_smoke_failed = false;
		// its ground-depth build (HB-0355): the state binds the occluder stamp, so it is dropped wherever that is recreated
		SDL_GPUShader* m_smoke_depth_shader = nullptr;
		SDL_GPURenderState* m_smoke_depth_state = nullptr;
		SDL_GPURenderState* m_smoke_cut_state = nullptr; // HB-0747: the same build on the depth stamp
		bool m_smoke_depth_failed = false;

		// The water surface (HB-0714): the view mask the caller draws its chunks into, a copy of the world layer the
		// pass reads (it cannot read the target it writes), and the state binding the mask. Shader or state failing
		// latches the water still; the state is dropped wherever the mask is recreated.
		SDL_Texture* m_water_mask = nullptr;
		SDL_Texture* m_water_scene = nullptr;
		SDL_Texture* m_water_fish = nullptr; // HB-0721: the fish drawn additively onto black, bound at t2
		int m_water_w = 0;
		int m_water_h = 0;
		bool m_water_mask_active = false; // begin_water_mask redirected drawing; end_water owes the restore
		bool m_water_fish_active = false; // begin_water_fish redirected drawing; end_water_fish owes the restore
		// HB-0884: the box round this frame's chunks in target px; outside it the pass returns the ground unchanged, so
		// the copy and the pass cover only the box
		int m_water_box_left = 0;
		int m_water_box_top = 0;
		int m_water_box_right = 0;
		int m_water_box_bottom = 0;
		bool m_water_box_any = false;
		bool m_water_world_unscaled = true; // the world target drew at scale 1 (begin_water_mask read it)
		SDL_GPUShader* m_water_shader = nullptr;
		SDL_GPURenderState* m_water_state = nullptr;
		SDL_GPUSampler* m_linear_sampler = nullptr;
		bool m_water_failed = false;
		[[nodiscard]] bool ensure_water_targets();

		// The grass blades (HB-0742, HB-0745): the ground copy the blades take their colour from, the compute half that
		// lays them out (sdl_grass), and the fragment states that colour and depth-test them - Standard's over the world
		// layer, High's resolve over the composited world. A shader or state failing latches the grass off; a state is
		// rebuilt whenever a texture it binds changes, and dropped wherever the copy or the stamp is recreated.
		SDL_Texture* m_grass_ground = nullptr;
		int m_grass_w = 0;
		int m_grass_h = 0;
		bool m_grass_ground_ready = false; // capture_grass_ground ran on this world layer this frame
		std::unique_ptr<sdl_grass> m_grass_gpu;
		SDL_GPUShader* m_grass_shader = nullptr;
		SDL_GPUShader* m_grass_resolve_shader = nullptr;
		SDL_GPURenderState* m_grass_state = nullptr;
		SDL_GPURenderState* m_grass_resolve_state = nullptr;
		// what each state was built binding (sampler bindings after t0), so a changed texture rebuilds it
		std::array<SDL_GPUTexture*, grass_resolve_bindings> m_grass_state_bound{};
		std::array<SDL_GPUTexture*, grass_resolve_bindings> m_grass_resolve_bound{};
		bool m_grass_failed = false;
		// High: the pass waiting for end_world_layer, and the late layer every world draw after the blades goes to
		grass_pass m_grass_high_pass{};
		bool m_grass_high_pending = false;
		// HB-0743: the bubble's lines for the pending High pass, taken on the world layer (its render scale)
		std::array<float, bubble_uniform_floats> m_grass_high_bubble{};
		SDL_Texture* m_late_target = nullptr;
		int m_late_w = 0;
		int m_late_h = 0;
		bool m_late_active = false;     // world draws go to m_late_target until end_world_layer
		bool m_late_dirty = false;      // HB-0884: something drew into the late layer since its clear
		bool m_light_layer_drawn = false; // end_light_layer multiplied the light into the world this frame
		SDL_GPUShader* m_aa_premultiplied_shader = nullptr;
		SDL_GPURenderState* m_late_aa_state = nullptr;
		bool m_late_aa_tried = false;
#ifdef DEF_CLAUDE_TESTING
		grass_gpu_stats m_grass_stats{};
#endif
		[[nodiscard]] bool ensure_grass_targets();
		[[nodiscard]] sdl_grass* grass_gpu();
		// The 3D player models (wave 5): the GPU half, made on first ask (nullptr with no GPU device or on D3D12), and
		// its atlas pages as ordinary SDL textures so a cell draws like any sprite. Declared pages first, so even a
		// default destruction ends the GPU half (the borrower) before the pages (the owners).
		[[nodiscard]] sdl_model* model_gpu();
		// pages until `count` exist (made on demand, kept: a crowd's pages stay for the next crowd); false = refused
		[[nodiscard]] bool ensure_model_pages(std::size_t count);
		// one model target `side` px square (a page, the doll), its GPU texture in `gpu`; nullptr when refused
		[[nodiscard]] std::unique_ptr<sdl_texture> create_model_target(int side, SDL_GPUTexture*& gpu);
		std::vector<std::unique_ptr<sdl_texture>> m_model_pages; // each page's one owner
		std::vector<SDL_GPUTexture*> m_model_page_gpu;           // their GPU textures, borrowed by m_model_gpu
		// the character sheet doll's target, one cell square (remade when the doll's output size changes); owned
		// like a page, its GPU texture borrowed per render
		std::unique_ptr<sdl_texture> m_model_doll;
		SDL_GPUTexture* m_model_doll_gpu = nullptr;
		int m_model_doll_side = 0;
		std::unique_ptr<sdl_model> m_model_gpu;
		bool m_model_failed = false;
		// output px per world-target px of the last shown world layer: the next pre-pass renders its cells at it
		float m_model_output_scale = 1.0f;
		int m_model_cell_side = model_cell_width;
		// a page past page 0 no cell used for this long is released, so a crowd's memory comes back when it leaves
		static constexpr std::chrono::seconds model_page_idle_release{10};
		std::vector<std::chrono::steady_clock::time_point> m_model_page_used; // per page: the last pre-pass using it
		// the GPU refused a page: no retry (and no warning) until a release frees memory
		bool m_model_page_refused = false;
#ifdef DEF_CLAUDE_TESTING
		model_output_stats m_model_stats{};
#endif

		// The output-space composite (begin_output_capture): the held draws, replayed at end_world_layer.
		struct output_scope
		{
			std::size_t draw_index = 0;
			float subject_row = 0.0f;
			bool walk_exempt = false;
			bool walk_reveal = false; // the walk-behind's hidden part shows in the bubble
			// the body's place below a whole world px (world-target px): every held draw lands there, unsnapped
			float shift_x = 0.0f;
			float shift_y = 0.0f;
			std::array<float, bubble_uniform_floats> bubble{}; // at the world layer's render scale, as the test has it
		};
		// (plain arrays: this header keeps SDL's types forward-declared; x, y, w, h each)
		struct output_draw
		{
			SDL_Texture* texture = nullptr;
			std::array<float, 4> source{};
			std::array<float, 4> dest{};       // world-target px
			std::array<std::uint8_t, 4> mod{}; // colour and alpha mod
			std::uint32_t blend = 0;           // an SDL_BlendMode
			bool clipped = false;
			std::array<int, 4> clip{};         // world-target px
			std::size_t scope = 0;
		};
		// sprite, order, occluder, light, bubble mask, over-expose
		static constexpr std::uint32_t model_composite_samplers = 6;
		static constexpr std::size_t model_composite_bindings = 5; // ours: from t1
		// model_composite.hlsl extras.z: how a held draw takes the over-expose layer, by its blend
		static constexpr float overexpose_lane_none = 0.0f;          // additive and the rest: the world under has it
		static constexpr float overexpose_lane_straight = 1.0f;      // straight alpha: added whole
		static constexpr float overexpose_lane_premultiplied = 2.0f; // premultiplied: added by coverage
		[[nodiscard]] static float overexpose_lane_for(std::uint32_t blend);
		// stamp map, stamp texel line, modes, extras; then the bubble's lines
		static constexpr std::size_t model_composite_header_floats = 16;
		static constexpr std::size_t model_composite_uniform_floats =
			model_composite_header_floats + bubble_uniform_floats;
		static constexpr std::size_t shader_float4_floats = 4;
		static constexpr std::size_t model_composite_cbuffer_lines = 8; // model_composite.hlsl's float4 lines
		static_assert(model_composite_uniform_floats == model_composite_cbuffer_lines * shader_float4_floats,
		              "model_composite.hlsl model_composite_params is eight float4 lines");
		// the order stamp (model_order.hlsl): the sprite at t0, the occluder stamp at t1; texel, row, cut, test
		static constexpr std::uint32_t model_order_samplers = 2;
		static constexpr std::size_t model_order_uniform_floats = 8;
		static constexpr std::size_t model_order_cbuffer_lines = 2;
		static_assert(model_order_uniform_floats == model_order_cbuffer_lines * shader_float4_floats,
		              "model_order.hlsl model_order_params is two float4 lines");
		static constexpr float shader_flag_on = 1.0f;
		static constexpr float shader_flag_off = 0.0f;
		// True when this draw was held back for the composite (the caller then draws nothing).
		[[nodiscard]] bool capture_output_draw(SDL_Texture* native, const SDL_FRect& source, const SDL_FRect& dest);
		// end_world_layer: the held draws over the upscaled world; `world_rect` is where the view landed (output px).
		void composite_output_draws(const SDL_FRect& world_rect, float offset_x, float offset_y);
		[[nodiscard]] SDL_GPURenderState* model_composite_state(std::span<SDL_GPUTexture* const> bound);
		std::vector<output_scope> m_output_scopes;
		std::vector<output_draw> m_output_draws;
		bool m_output_capturing = false;
		float m_output_nudge_x = 0.0f; // nudge_output_capture, world px
		float m_output_nudge_y = 0.0f;
		SDL_GPUShader* m_model_composite_shader = nullptr;
		SDL_GPURenderState* m_model_composite_state = nullptr;
		std::array<SDL_GPUTexture*, model_composite_bindings> m_model_composite_bound{};
		bool m_model_composite_failed = false;
		// the order stamp: its target, its cut-out state, and whether this frame drew it
		[[nodiscard]] SDL_GPURenderState* model_order_state(SDL_GPUTexture* occluder);
		stamp_target m_order;
		SDL_GPUShader* m_model_order_shader = nullptr;
		SDL_GPURenderState* m_model_order_state = nullptr;
		SDL_GPUTexture* m_model_order_bound = nullptr;
		bool m_order_live = false;
		bool m_order_occluder_valid = false;
		// the state for this frame's textures, rebuilt when one changed; nullptr (and the grass latched off) on failure
		[[nodiscard]] SDL_GPURenderState* grass_state_for(bool high, std::span<SDL_GPUTexture* const> bound);
		[[nodiscard]] bool begin_late_layer();
		// High at end_world_layer: lays the blades out at the output resolution and draws the resolve over the world
		void draw_grass_high(const SDL_FRect& world_rect, float offset_x, float offset_y);
		void composite_late_layer(const SDL_FRect& shown, const SDL_FRect& dest);
#ifdef DEF_CLAUDE_TESTING
		void note_grass_stats(const sdl_grass& compute, const sdl_grass::layout& where,
		                      std::chrono::steady_clock::time_point start);
#endif

		// The anti-aliasing sampler (HB-0396): the plain build serves the world state, -D UI_SEAM the UI seam state,
		// -D PAIR_BLEND the UI pair state, -D CIRCLE_RIM the circle clip. Strengths are percents (aa_strength_steps).
		SDL_GPUShader* m_aa_shader = nullptr;
		SDL_GPUShader* m_aa_ui_shader = nullptr;
		SDL_GPUShader* m_aa_pair_shader = nullptr;
		SDL_GPUShader* m_aa_circle_shader = nullptr;
		SDL_GPURenderState* m_world_aa_state = nullptr;
		SDL_GPURenderState* m_ui_aa_state = nullptr;
		SDL_GPURenderState* m_ui_pair_state = nullptr;
		SDL_GPURenderState* m_circle_aa_state = nullptr;
		bool m_aa_failed = false;
		int m_world_aa = 0;
		int m_ui_aa = 0;
		bool m_world_aa_shaded = false; // the world composite draws through m_world_aa_state (10..75%)

		// the draw-bounds capture (begin_draw_bounds): the union so far, in draw space
		bool m_bounds_open = false;
		bool m_bounds_any = false;
		float m_bounds_left = 0.0f;
		float m_bounds_top = 0.0f;
		float m_bounds_right = 0.0f;
		float m_bounds_bottom = 0.0f;

		std::vector<rect> m_clip_stack;

		// the world layer: view size + margin, recreated when the view size changes
		SDL_Texture* m_world_target = nullptr;
		int m_world_target_w = 0;
		int m_world_target_h = 0;

		// the light layer, sized to the world target and MULTIPLIED over it
		SDL_Texture* m_light_target = nullptr;
		int m_light_target_w = 0;
		int m_light_target_h = 0;

		// the light-merge scratch: cleared black, ADDED back onto the light target once
		SDL_Texture* m_light_merge_target = nullptr;
		int m_light_merge_w = 0;
		int m_light_merge_h = 0;
		bool m_light_merge_active = false;

		// the shadow-mask scratch: cleared white, MULTIPLIED back onto whatever target it opened over
		SDL_Texture* m_shadow_mask_target = nullptr;
		int m_shadow_mask_w = 0;
		int m_shadow_mask_h = 0;
		bool m_shadow_mask_active = false;
		SDL_Texture* m_shadow_mask_return = nullptr;

		// the over-expose layer: cleared black, ADDED onto the world after the multiply
		SDL_Texture* m_overexpose_target = nullptr;
		int m_overexpose_w = 0;
		int m_overexpose_h = 0;
		bool m_overexpose_active = false;
		bool m_overexpose_dirty = false; // HB-0884: something drew into it since its clear; a clean one adds nothing
		// this frame's layer was added to the world layer, under the output-space bodies: their composite adds it too
		bool m_overexpose_under_bodies = false;
		SDL_Texture* m_overexpose_return = nullptr;

		// the depth stamp: every sprite's sort row, sampled by the light compare
		stamp_target m_depth;
		// the occluder stamp (HB-0341): large objects' column rows only, sampled by the walk-behind test
		stamp_target m_occluder;
		// the player mask (HB-0743): the art the bubble really faded (r), the local player's silhouette (g) and every other
		// body's (b), sampled by the grass in a live bubble. RGBA like the stamps: three channels are used, and SDL's
		// renderer has no smaller 8-bit target format (SDL_pixels.h)
		stamp_target m_player_mask;
		bool m_player_mask_live = false; // drawn this frame under a live bubble; reset at the world layer's begin

		// the requested world VIEW size (before the margin); larger than logical when zoomed out
		int m_world_view_w = 0;
		int m_world_view_h = 0;

		// presentation
		int m_logical_width = 0;
		int m_logical_height = 0;
		int m_ui_width = native_width; // recomputed in apply_settings
		bool m_ui_fill = false;            // set each frame by the screen manager (set_ui_fill)
		float m_logical_scale = 1.0f;
		bool m_output_space = false;       // between enter_output_space and leave_output_space
		std::uint64_t m_frame_serial = 0;  // advanced by present()
#ifdef DEF_CLAUDE_TESTING
		draw_stats m_draw_stats_building;      // this frame, filled by note_texture_draw
		draw_stats m_draw_stats_last;          // the last presented frame
		const SDL_Texture* m_last_drawn_texture = nullptr;
		bool m_in_world_layer = false;         // between begin_world_layer and the end_world_layer composite
		bool m_render_scaled = false;      // set_render_scale is not 1:1 (the debug map overview)
		// the bridge's injected cursor (logical) and the real mouse (window points) when it was injected; the
		// injected one stands only while the real mouse has not moved since
		mutable bool m_agent_cursor_active = false;
		int m_agent_cursor_x = 0;
		int m_agent_cursor_y = 0;
		float m_agent_real_mouse_x = 0.0f;
		float m_agent_real_mouse_y = 0.0f;
#endif
		std::uint32_t m_frames_in_flight = default_frames_in_flight; // last applied (HB-0838)
		bool m_warned_no_frame_cap = false; // the no-GPU-device warning is said once
		int m_world_scale_mode = 0;        // an SDL_ScaleMode
		int m_presentation_mode = 0;       // the UI's SDL_RendererLogicalPresentation (always aspect-correct)
		int m_world_presentation_mode = 0; // the world's: STRETCH under the stretch aspect, else the UI's

		// the UI-scale scope (push_scale_about/pop_scale); not nestable
		bool m_ui_scale_active = false;
		float m_ui_scale = 1.0f;
		float m_ui_pivot_x = 0.0f;
		float m_ui_pivot_y = 0.0f;

		// the UI translation scope (push_translation/pop_translation), applied after the scale; not nestable
		float m_ui_offset_x = 0.0f;
		float m_ui_offset_y = 0.0f;

		// the circular-clip scope: a logical-view-sized capture target and a bounds-sized alpha mask; with UI
		// anti-aliasing on, the capture is output-sized instead, so its art is smoothed at the pixels it shows at
		SDL_Texture* m_circle_compose = nullptr;
		int m_circle_compose_w = 0;
		int m_circle_compose_h = 0;
		bool m_circle_compose_output = false;    // this scope captures at output resolution
		float m_circle_compose_scale_x = 1.0f;   // its output px per logical px
		float m_circle_compose_scale_y = 1.0f;
		SDL_Texture* m_circle_mask = nullptr; // alpha 255 inside the disc, 0 outside
		int m_circle_mask_w = 0;
		int m_circle_mask_h = 0;
		bool m_circle_active = false;            // a real circular scope is open (capture target in use)
		bool m_circle_fallback = false;          // the target failed; the scope degraded to push_clip
		rect m_circle_region{};                  // the active bounds in logical pixels
		SDL_Texture* m_circle_saved_target = nullptr; // render target to restore on pop

		// custom blend modes, composed on first use (0 until then)
		std::uint32_t m_alpha_mult_blend = 0;    // dstA *= srcA, dstRGB kept
		std::uint32_t m_max_blend = 0;           // per-channel max(dst, src)
		bool m_max_blend_unsupported = false;    // pools degrade to additive
		std::uint32_t m_sub_blend = 0;           // dst - src * src_alpha
		bool m_sub_blend_unsupported = false;    // a `replace` model's down-shift is lost
		std::uint32_t m_mark_blend = 0;          // dstRGB over by srcA, dstA *= 1 - srcA (tint_blend::mark)
		bool m_mark_blend_unsupported = false;   // dropped items no longer keep the grass off them
		std::uint32_t m_screen_blend = 0;        // dst + src*(1 - dst)
		bool m_screen_blend_unsupported = false; // pools degrade to additive
		bool m_light_layer_active = false;       // begin_light_layer fully succeeded
	};

} // namespace hb::client
