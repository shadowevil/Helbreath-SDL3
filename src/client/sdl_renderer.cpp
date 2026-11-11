#include "sdl_renderer.h"

#include "aa_shaders.h"    // the anti-aliasing sampler (HB-0396)
#include "graphics_settings.h"
#include "frame_timing.h"  // gated internally by DEF_CLAUDE_TESTING
#include "light_shaders.h" // the in-code fragment shaders - there are no shader files to ship
#include "smoke_shader.h"  // the teleport smoke shader (HB-0348)
#include "water_shader.h"  // the water surface shader (HB-0714)
#include "grass_bake.h"    // the grass blade buffer's encoding (HB-0742)
#include "grass_shader.h"  // the grass blades shader (HB-0742)
#include "model_shaders.h" // the 3D bodies' output-space composite

#include "shared/util/log.h"

#include <SDL3/SDL.h>
#ifdef DEF_CLAUDE_TESTING
#include <stb/stb_image_write.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

// One textured draw for the HB-0546 draw/texture-change counters; nothing in a release build.
#ifdef DEF_CLAUDE_TESTING
#define COUNT_DRAW(drawn_texture) note_texture_draw(drawn_texture)
// One solid fill, and one multi-quad batch, for the HB-0691 performance overlay.
#define COUNT_FILL() ++m_draw_stats_building.fills
#define COUNT_QUAD_BATCH() ++m_draw_stats_building.quad_batches
#else
#define COUNT_DRAW(drawn_texture) static_cast<void>(0)
#define COUNT_FILL() static_cast<void>(0)
#define COUNT_QUAD_BATCH() static_cast<void>(0)
#endif

namespace hb::client
{
	sdl_renderer::sdl_texture::sdl_texture(SDL_Texture* native, ui_smoothing smoothing)
		: m_native(native)
		, m_smoothing(smoothing)
	{
	}

	sdl_renderer::sdl_texture::~sdl_texture()
	{
		SDL_DestroyTexture(m_native);
	}

	const sdl_renderer::sdl_texture& sdl_renderer::to_sdl(const texture& source_texture)
	{
		return static_cast<const sdl_texture&>(source_texture);
	}

	std::uint32_t sdl_renderer::to_sdl_shader_format(shader_format format)
	{
		return format == shader_format::dxil    ? SDL_GPU_SHADERFORMAT_DXIL
		       : format == shader_format::spirv ? SDL_GPU_SHADERFORMAT_SPIRV
		                                        : SDL_GPU_SHADERFORMAT_MSL;
	}

	std::string_view sdl_renderer::shader_format_name(shader_format format)
	{
		return format == shader_format::dxil    ? "DXIL"
		       : format == shader_format::spirv ? "SPIR-V"
		                                        : "MSL";
	}

	const shader_blob* sdl_renderer::choose_shader_blob(std::span<const shader_blob> blobs,
	                                                    std::uint32_t available_formats)
	{
		for (const shader_blob& blob : blobs)
		{
			if ((available_formats & to_sdl_shader_format(blob.format)) != 0)
			{
				return &blob;
			}
		}
		return nullptr;
	}

	SDL_GPUDevice* sdl_renderer::gpu_device() const
	{
		return static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(SDL_GetRendererProperties(m_renderer),
		                                                          SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
	}

	sdl_renderer::sdl_renderer(window& target, const graphics_settings& settings, int logical_width,
	                           int logical_height)
		: m_logical_width(logical_width), m_logical_height(logical_height)
	{
		// log the chosen backend and the alternatives, so a backend question is answered from the log
		const int driver_count = SDL_GetNumRenderDrivers();
		std::string drivers;
		for (int i = 0; i < driver_count; ++i)
		{
			if (!drivers.empty())
			{
				drivers += ", ";
			}
			drivers += SDL_GetRenderDriver(i);
		}
		// Ask for the GPU renderer (the only one that can take a fragment shader) on Vulkan (SDL_GPU's D3D12
		// cannot build a custom-shader pipeline). A default only: an existing SDL_GPU_DRIVER still wins.
		if (SDL_getenv(SDL_HINT_GPU_DRIVER) == nullptr)
		{
			SDL_SetHint(SDL_HINT_GPU_DRIVER, preferred_gpu_driver.data());
		}
		const char* requested = preferred_render_driver.data();
#ifdef DEF_CLAUDE_TESTING
		// debug-only backend trial without a rebuild; an empty value hands the choice to SDL
		if (const char* override_driver = SDL_getenv(render_driver_override_variable.data());
		    override_driver != nullptr)
		{
			requested = *override_driver == '\0' ? nullptr : override_driver;
		}
		// the GPU validation layer is opt-in: it names silently dropped draws but costs several times the frame
		// rate. Read at renderer creation, so it is set before.
		if (const char* gpu_debug = SDL_getenv(gpu_debug_variable.data());
		    gpu_debug != nullptr && *gpu_debug == gpu_debug_enabled_value)
		{
			SDL_SetHint(SDL_HINT_RENDER_GPU_DEBUG, sdl_hint_enabled.data());
			log::info("GPU validation layer requested (HB_GPU_DEBUG=1) - expect debug-level performance");
		}
		// SDL's own log routed into ours
		SDL_SetLogPriorities(SDL_LOG_PRIORITY_VERBOSE);
		SDL_SetLogOutputFunction(
			[](void*, int category, SDL_LogPriority priority, const char* message)
			{
				if (priority >= SDL_LOG_PRIORITY_ERROR)
				{
					log::error("SDL[{}]: {}", category, message);
				}
				else if (priority == SDL_LOG_PRIORITY_WARN)
				{
					log::warning("SDL[{}]: {}", category, message);
				}
				else
				{
					log::info("SDL[{}]: {}", category, message);
				}
			},
			nullptr);
#endif
		m_renderer = SDL_CreateRenderer(target.get_native_handle(), requested);
		if (m_renderer == nullptr && requested != nullptr)
		{
			// an unavailable backend must not be fatal: fall back to the default and say so loudly, or a
			// mistyped override would look like the client failing to start
			log::warning("render driver '{}' unavailable ({}); falling back to the default", requested,
			             SDL_GetError());
			m_renderer = SDL_CreateRenderer(target.get_native_handle(), nullptr);
		}
		if (m_renderer == nullptr)
		{
			throw std::runtime_error(std::format("SDL_CreateRenderer failed: {}", SDL_GetError()));
		}
		log::info("renderer backend: '{}' (available: {})", SDL_GetRendererName(m_renderer), drivers);
#ifdef DEF_CLAUDE_TESTING
		log_backend_capabilities();
#endif
		// vsync, the logical-presentation mode, and the magnify filter all come from the settings
		apply_settings(settings);
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_renderer::set_shader_probe(bool enabled)
	{
		if (!enabled)
		{
			// clearing is unconditional and cheap - SDL treats a null state as "use your own shaders"
			SDL_SetGPURenderState(m_renderer, nullptr);
			return;
		}
		if (m_probe_failed)
		{
			return;
		}
		if (m_probe_state == nullptr)
		{
			// the probe binds nothing beyond the sprite and takes no uniforms
			constexpr std::uint32_t probe_uniform_buffers = 0;
			m_probe_shader = create_fragment_shader(light_probe_blobs, probe_shader_samplers, probe_uniform_buffers,
			                                        "shader probe");
			m_probe_state = m_probe_shader != nullptr ? create_render_state(m_probe_shader, nullptr, "shader probe")
			                                          : nullptr;
			if (m_probe_state == nullptr)
			{
				m_probe_failed = true;
				return;
			}
		}
		if (!SDL_SetGPURenderState(m_renderer, m_probe_state))
		{
			log::warning("shader probe: SDL_SetGPURenderState failed: {}", SDL_GetError());
			m_probe_failed = true;
		}
	}

	void sdl_renderer::log_backend_capabilities()
	{
		// Backends differ in exactly what this client leans on. Note the offscreen video driver selects the
		// SOFTWARE renderer, so a headless capture tests a different backend from a player's.
		constexpr int probe_pixels = 4;
		SDL_Texture* probe_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
		                                              SDL_TEXTUREACCESS_TARGET, probe_pixels, probe_pixels);
		const bool render_target_ok = probe_target != nullptr && SDL_SetRenderTarget(m_renderer, probe_target);
		SDL_SetRenderTarget(m_renderer, nullptr);

		// SDL only reports blend support when a blend is applied to something
		SDL_Texture* probe_source = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
		                                              SDL_TEXTUREACCESS_STATIC, probe_pixels, probe_pixels);
		const auto blend_supported = [&](SDL_BlendMode mode)
		{
			return probe_source != nullptr && mode != SDL_BLENDMODE_INVALID
			    && SDL_SetTextureBlendMode(probe_source, mode);
		};
		const SDL_BlendMode max_blend = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM, SDL_BLENDFACTOR_ONE,
			SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM);
		const SDL_BlendMode screen_blend = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD);
		const SDL_BlendMode alpha_mult_blend = SDL_ComposeCustomBlendMode(
			SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO,
			SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD);

		const auto yes_no = [](bool value) -> std::string_view { return value ? "yes" : "NO"; };
		log::info("renderer capabilities: render target {} | blend max {} | blend screen {} | blend alpha-mult {}",
		          yes_no(render_target_ok), yes_no(blend_supported(max_blend)),
		          yes_no(blend_supported(screen_blend)), yes_no(blend_supported(alpha_mult_blend)));
		// a fragment shader needs the GPU device only the GPU-backed renderer exposes
		SDL_GPUDevice* const device = gpu_device();
		log::info("renderer shader support (SDL_GPURenderState): {}", yes_no(device != nullptr));
		if (device != nullptr)
		{
			// the bytecode formats the opened API accepts, so the build targets what this machine runs
			const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
			std::string format_names;
			const auto note_format = [&](SDL_GPUShaderFormat flag, std::string_view name)
			{
				if ((formats & flag) == 0)
				{
					return;
				}
				if (!format_names.empty())
				{
					format_names += ", ";
				}
				format_names += name;
			};
			note_format(SDL_GPU_SHADERFORMAT_DXIL, "DXIL");
			note_format(SDL_GPU_SHADERFORMAT_SPIRV, "SPIRV");
			note_format(SDL_GPU_SHADERFORMAT_DXBC, "DXBC");
			note_format(SDL_GPU_SHADERFORMAT_MSL, "MSL");
			note_format(SDL_GPU_SHADERFORMAT_METALLIB, "METALLIB");
			log::info("gpu device: driver '{}', shader formats: {}", SDL_GetGPUDeviceDriver(device),
			          format_names.empty() ? "none" : format_names);
			// vsync on a GPU backend is a swapchain present mode that falls back silently; say what it supports
			SDL_Window* const swapchain_window = SDL_GetRenderWindow(m_renderer);
			if (swapchain_window != nullptr)
			{
				log::info("gpu present modes: vsync {} | immediate {} | mailbox {}",
				          yes_no(SDL_WindowSupportsGPUPresentMode(device, swapchain_window,
				                                                  SDL_GPU_PRESENTMODE_VSYNC)),
				          yes_no(SDL_WindowSupportsGPUPresentMode(device, swapchain_window,
				                                                  SDL_GPU_PRESENTMODE_IMMEDIATE)),
				          yes_no(SDL_WindowSupportsGPUPresentMode(device, swapchain_window,
				                                                  SDL_GPU_PRESENTMODE_MAILBOX)));
			}
		}

		if (probe_source != nullptr)
		{
			SDL_DestroyTexture(probe_source);
		}
		if (probe_target != nullptr)
		{
			SDL_DestroyTexture(probe_target);
		}
	}
#endif

	void sdl_renderer::apply_settings(const graphics_settings& settings)
	{
		// present blocks on vblank when on - the main loop's only blocking point (.claude/design/decisions.md)
		const int wanted_vsync = settings.vsync ? vsync_every_refresh : SDL_RENDERER_VSYNC_DISABLED;
		if (!SDL_SetRenderVSync(m_renderer, wanted_vsync))
		{
			log::warning("vsync set failed: {}", SDL_GetError());
		}
		// read it back: a GPU backend can accept the call and ignore it. Only a mismatch is logged.
		int actual_vsync = 0;
		if (SDL_GetRenderVSync(m_renderer, &actual_vsync) && actual_vsync != wanted_vsync)
		{
			log::warning("vsync requested {} but backend '{}' reports {}", wanted_vsync,
			             SDL_GetRendererName(m_renderer), actual_vsync);
		}

		// A 0x0 (minimized) drawable crashed the NVIDIA driver on swapchain recreation (2026-09-10); the app
		// loop re-applies these settings once the window has a real size again.
		int probe_w = 0, probe_h = 0;
		SDL_GetRenderOutputSize(m_renderer, &probe_w, &probe_h);
		if (probe_w <= 0 || probe_h <= 0)
		{
			return;
		}

		// on a GPU backend set the swapchain present mode ourselves: SDL_SetRenderVSync does not reach it
		SDL_GPUDevice* const vsync_device = gpu_device();
		SDL_Window* const vsync_window = SDL_GetRenderWindow(m_renderer);
		if (vsync_device != nullptr && vsync_window != nullptr)
		{
			// IMMEDIATE, not MAILBOX, for the off case: MAILBOX still paces to the display
			const SDL_GPUPresentMode wanted_mode =
				settings.vsync ? SDL_GPU_PRESENTMODE_VSYNC : SDL_GPU_PRESENTMODE_IMMEDIATE;
			// VSYNC is always supported, so only the uncapped case can fall back - and then it says so
			const SDL_GPUPresentMode mode =
				SDL_WindowSupportsGPUPresentMode(vsync_device, vsync_window, wanted_mode)
					? wanted_mode
					: SDL_GPU_PRESENTMODE_VSYNC;
			if (mode != wanted_mode)
			{
				log::warning("present mode {} unsupported; frame rate stays pinned to the refresh rate",
				             static_cast<int>(wanted_mode));
			}
			if (!SDL_SetGPUSwapchainParameters(vsync_device, vsync_window,
			                                   SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
			{
				log::warning("swapchain present mode set failed: {}", SDL_GetError());
			}
			// HB-0838: fewer frames queued ahead = less input lag; only on a change, since the call stalls the GPU
			const std::uint32_t wanted_frames =
				settings.reduce_input_lag ? low_lag_frames_in_flight : default_frames_in_flight;
			if (wanted_frames != m_frames_in_flight)
			{
				if (SDL_SetGPUAllowedFramesInFlight(vsync_device, wanted_frames))
				{
					m_frames_in_flight = wanted_frames;
				}
				else
				{
					log::warning("frames-in-flight set to {} failed: {}", wanted_frames, SDL_GetError());
				}
			}
		}
		else if (settings.reduce_input_lag && !m_warned_no_frame_cap)
		{
			log::warning("reduce input lag: backend '{}' has no GPU device, so only the late input poll applies",
			             SDL_GetRendererName(m_renderer));
			m_warned_no_frame_cap = true;
		}

		// The filter changes only how the world is sampled, never the geometry: the UI is always
		// aspect-correct, and the world follows the aspect setting.
		m_presentation_mode = static_cast<int>(SDL_LOGICAL_PRESENTATION_LETTERBOX);
		// windowed implies stretch, decided here at the consumer so the stored fullscreen aspect survives
		const bool world_fills_output =
			settings.aspect == aspect_mode::stretch || settings.mode == window_mode::windowed;
		m_world_presentation_mode = static_cast<int>(world_fills_output
		                                                 ? SDL_LOGICAL_PRESENTATION_STRETCH
		                                                 : SDL_LOGICAL_PRESENTATION_LETTERBOX);
		apply_ui_present();

		// fonts bake at the LARGER axis ratio of the content rect, so neither axis is under-sampled
		SDL_FRect content{};
		if (SDL_GetRenderLogicalPresentationRect(m_renderer, &content) && content.w > 0.0f && content.h > 0.0f)
		{
			const float scale_x = content.w / static_cast<float>(m_ui_width);
			const float scale_y = content.h / static_cast<float>(m_logical_height);
			m_logical_scale = std::max(scale_x, scale_y);
		}
		else
		{
			m_logical_scale = 1.0f;
		}

		// anti-aliasing strengths (HB-0396); the states exist only once a strength above 0 has asked for them
		m_world_aa = snap_aa_strength(settings.world_antialiasing);
		m_ui_aa = snap_aa_strength(settings.ui_antialiasing);
		const bool world_between = m_world_aa > aa_strength_off && m_world_aa < aa_strength_full;
		const bool aa_ready = (world_between || m_ui_aa > aa_strength_off) && ensure_aa_states();
		m_world_aa_shaded = world_between && aa_ready;
		update_aa_uniforms();

		// world magnify filter: the two ends are SDL's own and cost no shader - 0% PIXELART (sharp bilinear), 100%
		// LINEAR, the user's chosen AA-on look; between, the shader eases the seam. All honour the sub-pixel scroll.
		// scale-ok: the world's full anti-aliasing is plain bilinear by the user's choice; the UI never draws with it
		const int linear_from = m_world_aa_shaded ? aa_strength_full : world_aa_unshaded_linear_from;
		const SDL_ScaleMode world_mode =
			m_world_aa >= linear_from && m_world_aa > aa_strength_off ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART;
		m_world_scale_mode = static_cast<int>(world_mode);
		update_world_scale_mode();

		const std::string world_mode_name =
			m_world_aa_shaded ? std::format("smoothstep {}%", m_world_aa)
			                  : std::string(world_mode == SDL_SCALEMODE_LINEAR ? "linear (AA)" : "pixelart");
		int output_w = 0, output_h = 0;
		SDL_GetRenderOutputSize(m_renderer, &output_w, &output_h);
		log::info("display: output {}x{}, logical {}x{}, scale {:.3f}, filter {}, backend {}", output_w,
		          output_h, m_logical_width, m_logical_height, m_logical_scale, world_mode_name,
		          get_backend_name());
	}

	void sdl_renderer::apply_ui_present()
	{
		// the UI widens to the screen aspect (uniform scale) only for a fill-mode screen under stretch;
		// otherwise it keeps the classic 4:3 width, centred by the letterbox
		int ow = 0, oh = 0;
		SDL_GetRenderOutputSize(m_renderer, &ow, &oh);
		const bool stretch = m_world_presentation_mode == static_cast<int>(SDL_LOGICAL_PRESENTATION_STRETCH);
		const bool fills = m_ui_fill && stretch && oh > 0;
		m_ui_width = fills ? std::max(m_logical_width, static_cast<int>(std::lround(
		                                                   static_cast<double>(ow) * m_logical_height / oh)))
		                   : m_logical_width;
		if (!SDL_SetRenderLogicalPresentation(m_renderer, m_ui_width, m_logical_height,
		                                      static_cast<SDL_RendererLogicalPresentation>(m_presentation_mode)))
		{
			log::warning("logical presentation failed: {}", SDL_GetError());
		}
	}

	void sdl_renderer::set_ui_fill(bool fill)
	{
		if (fill == m_ui_fill)
		{
			return; // unchanged - cheap to call every frame from the screen manager
		}
		m_ui_fill = fill;
		apply_ui_present();
	}

	void sdl_renderer::update_world_scale_mode()
	{
		if (m_world_target != nullptr)
		{
			SDL_SetTextureScaleMode(m_world_target, static_cast<SDL_ScaleMode>(m_world_scale_mode));
		}
	}

	void sdl_renderer::get_output_size(int& width, int& height) const
	{
		int w = 0, h = 0;
		SDL_GetRenderOutputSize(m_renderer, &w, &h);
		width = w;
		height = h;
	}

	void sdl_renderer::get_window_size(int& width, int& height) const
	{
		width = 0;
		height = 0;
		if (SDL_Window* win = SDL_GetRenderWindow(m_renderer); win != nullptr)
		{
			SDL_GetWindowSize(win, &width, &height); // points (screen coordinates), not pixels
		}
	}

	std::vector<std::pair<int, int>> sdl_renderer::supported_resolutions() const
	{
		SDL_Window* win = SDL_GetRenderWindow(m_renderer);
		const SDL_DisplayID display = (win != nullptr) ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay();
		// capped at the DESKTOP size: a window bigger than the desktop cannot be seen
		int max_w = 0;
		int max_h = 0;
		if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display); desktop != nullptr)
		{
			max_w = desktop->w;
			max_h = desktop->h;
		}
		if (max_w <= 0 || max_h <= 0)
		{
			max_w = m_logical_width;
			max_h = m_logical_height;
		}

		std::vector<std::pair<int, int>> out;
		for (const offered_resolution& size : offered_resolutions)
		{
			// never below the 640x480 logical view, never above the desktop
			if (size.width < m_logical_width || size.height < m_logical_height)
				continue;
			if (size.width > max_w || size.height > max_h)
				continue;
			if (std::find(out.begin(), out.end(), std::pair{size.width, size.height}) == out.end())
			{
				out.emplace_back(size.width, size.height);
			}
		}
		// always offer the logical resolution and the desktop's exact size
		if (std::find(out.begin(), out.end(), std::pair{m_logical_width, m_logical_height}) == out.end())
		{
			out.emplace_back(m_logical_width, m_logical_height);
		}
		if (std::find(out.begin(), out.end(), std::pair{max_w, max_h}) == out.end())
		{
			out.emplace_back(max_w, max_h);
		}
		std::sort(out.begin(), out.end()); // ascending by width, then height
		return out;
	}

	std::vector<int> sdl_renderer::supported_refresh_rates() const
	{
		// the GAME's render rate, not a display mode: the display only ADDS rates the curated list misses
		std::vector<int> out(offered_refresh_rates.begin(), offered_refresh_rates.end());
		SDL_Window* win = SDL_GetRenderWindow(m_renderer);
		const SDL_DisplayID display = (win != nullptr) ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay();
		const auto offer = [&out](float raw) {
			// drivers report fractional rates (59.951 for a nominal 60); a player picks whole numbers
			const int rate = static_cast<int>(std::lround(raw));
			if (rate > 0 && std::find(out.begin(), out.end(), rate) == out.end())
			{
				out.push_back(rate);
			}
		};
		int count = 0;
		SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count);
		if (modes != nullptr)
		{
			for (int i = 0; i < count; ++i)
			{
				offer(modes[i]->refresh_rate);
			}
			SDL_free(modes);
		}
		if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display); desktop != nullptr)
		{
			offer(desktop->refresh_rate);
		}
		std::sort(out.begin(), out.end());
		return out;
	}

	float sdl_renderer::logical_scale() const
	{
		return m_logical_scale;
	}

	void sdl_renderer::window_to_logical(int window_x, int window_y, int& logical_x, int& logical_y) const
	{
		float fx = static_cast<float>(window_x);
		float fy = static_cast<float>(window_y);
		if (!SDL_RenderCoordinatesFromWindow(m_renderer, static_cast<float>(window_x),
		                                     static_cast<float>(window_y), &fx, &fy))
		{
			// effectively unreachable; log and fall back to the clamped raw window position
			log::warning("window_to_logical: coordinate transform failed: {}", SDL_GetError());
		}
		// clamp to the last valid pixel index, so a far-edge click stays in range
		logical_x = std::clamp(static_cast<int>(std::lround(fx)), 0, m_ui_width - 1);
		logical_y = std::clamp(static_cast<int>(std::lround(fy)), 0, m_logical_height - 1);
	}

	void sdl_renderer::output_to_logical(int output_x, int output_y, int& logical_x, int& logical_y) const
	{
		// maps through the on-output content rect, so it holds under high-DPI and letterboxing alike
		SDL_FRect content{};
		if (!SDL_GetRenderLogicalPresentationRect(m_renderer, &content) || content.w <= 0.0f || content.h <= 0.0f)
		{
			int out_w = 0, out_h = 0;
			SDL_GetRenderOutputSize(m_renderer, &out_w, &out_h);
			content = SDL_FRect{0.0f, 0.0f, static_cast<float>(out_w), static_cast<float>(out_h)};
		}
		const float lx = (static_cast<float>(output_x) - content.x) / content.w * static_cast<float>(m_ui_width);
		const float ly = (static_cast<float>(output_y) - content.y) / content.h * static_cast<float>(m_logical_height);
		logical_x = std::clamp(static_cast<int>(std::lround(lx)), 0, m_ui_width - 1);
		logical_y = std::clamp(static_cast<int>(std::lround(ly)), 0, m_logical_height - 1);
	}

	void sdl_renderer::map_ui_to_world(int ui_x, int ui_y, int& world_x, int& world_y) const
	{
		// the UI and the world share one fit, so the mouse maps by the width ratio alone (vertical is 1:1)
		const int wide = m_ui_width > 0 ? m_ui_width : m_logical_width;
		world_x = std::clamp(
		    static_cast<int>(std::lround(static_cast<double>(ui_x) * m_logical_width / wide)), 0, m_logical_width - 1);
		world_y = std::clamp(ui_y, 0, m_logical_height - 1);
	}

	void sdl_renderer::enter_output_space()
	{
		// submit queued draws before the presentation changes: the GPU backend batches them
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_logical_width, m_logical_height,
		                                 SDL_LOGICAL_PRESENTATION_DISABLED);
		m_output_space = true;
	}

	void sdl_renderer::leave_output_space()
	{
		// the same in reverse: submit the output-space draws first
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_ui_width, m_logical_height,
		                                 static_cast<SDL_RendererLogicalPresentation>(m_presentation_mode));
		m_output_space = false;
	}

	void sdl_renderer::fill_output(const color& fill)
	{
		// physical pixels, so the fill covers the letterbox bars too
		enter_output_space();
		int w = 0, h = 0;
		SDL_GetRenderOutputSize(m_renderer, &w, &h);
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
		const SDL_FRect dest{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)};
		COUNT_FILL();
		note_layer_draw();
		SDL_RenderFillRect(m_renderer, &dest);
		leave_output_space();
	}

	void sdl_renderer::begin_overlay()
	{
		// physical pixels, so an overlay is never clipped to the 4:3 view
		enter_output_space();
	}

	void sdl_renderer::end_overlay()
	{
		leave_output_space();
	}

	bool sdl_renderer::cursor_overlay_rect(int logical_w, int logical_h, float user_scale, rect& out) const
	{
		int out_w = 0, out_h = 0;
		SDL_GetRenderOutputSize(m_renderer, &out_w, &out_h);
		SDL_Window* win = SDL_GetRenderWindow(m_renderer);
		int win_w = 0, win_h = 0;
		if (win != nullptr)
		{
			SDL_GetWindowSize(win, &win_w, &win_h);
		}
		if (out_w <= 0 || out_h <= 0 || win_w <= 0 || win_h <= 0)
		{
			return false;
		}
		// the live mouse in window points -> output pixels, so the cursor reaches the side strips too
		float mouse_x = 0.0f, mouse_y = 0.0f;
		SDL_GetMouseState(&mouse_x, &mouse_y);
		const float to_pixels_x = static_cast<float>(out_w) / static_cast<float>(win_w);
		const float to_pixels_y = static_cast<float>(out_h) / static_cast<float>(win_h);
		// sized by the UI letterbox scale, so it matches its size over the 4:3 interface
		SDL_FRect content{};
		float scale = static_cast<float>(out_h) / static_cast<float>(m_logical_height);
		const bool has_content = SDL_GetRenderLogicalPresentationRect(m_renderer, &content) && content.h > 0.0f;
		if (has_content)
		{
			scale = content.h / static_cast<float>(m_logical_height);
		}
		out.width = static_cast<int>(std::lround(static_cast<float>(logical_w) * user_scale * scale));
		out.height = static_cast<int>(std::lround(static_cast<float>(logical_h) * user_scale * scale));
		out.x = static_cast<int>(std::lround(mouse_x * to_pixels_x));
		out.y = static_cast<int>(std::lround(mouse_y * to_pixels_y));
#ifdef DEF_CLAUDE_TESTING
		// the bridge's injected mouse stands until the real one moves; never a warp of the real pointer
		if (m_agent_cursor_active && (mouse_x != m_agent_real_mouse_x || mouse_y != m_agent_real_mouse_y))
		{
			m_agent_cursor_active = false;
		}
		if (m_agent_cursor_active && has_content && content.w > 0.0f && m_ui_width > 0)
		{
			out.x = static_cast<int>(std::lround(
				content.x + static_cast<float>(m_agent_cursor_x) / static_cast<float>(m_ui_width) * content.w));
			out.y = static_cast<int>(std::lround(
				content.y + static_cast<float>(m_agent_cursor_y) / static_cast<float>(m_logical_height) * content.h));
		}
#endif
		return true;
	}

	sdl_renderer::~sdl_renderer()
	{
		// GPU objects before the renderer that owns their device: states are renderer-scoped, shaders and
		// samplers belong to the device
		for (SDL_GPURenderState*& depth_state : m_depth_states)
		{
			destroy_stamp_reader(depth_state);
		}
		destroy_stamp_reader(m_walk_state);
		destroy_stamp_reader(m_depth_cut_state);
		destroy_stamp_reader(m_smoke_depth_state);
		destroy_stamp_reader(m_smoke_cut_state);
		destroy_stamp_reader(m_water_state); // before the mask it binds (below)
		destroy_stamp_reader(m_grass_state); // before the ground copy it binds (below)
		destroy_stamp_reader(m_grass_resolve_state);
		destroy_stamp_reader(m_model_composite_state);
		destroy_stamp_reader(m_model_order_state);
		m_grass_gpu.reset(); // its buffers and textures, before the device goes with the renderer
		m_model_gpu.reset(); // borrows the pages' GPU textures, so it goes first
		m_model_page_gpu.clear();
		m_model_pages.clear(); // each page's one owner: destroying the SDL texture releases its GPU texture
		m_model_doll_gpu = nullptr;
		m_model_doll.reset();
		if (m_column_state != nullptr)
		{
			SDL_DestroyGPURenderState(m_column_state);
		}
		if (m_bubble_state != nullptr)
		{
			SDL_DestroyGPURenderState(m_bubble_state);
			m_bubble_state = nullptr; // before the mask texture it samples goes (below)
		}
		if (m_smoke_state != nullptr)
		{
			SDL_DestroyGPURenderState(m_smoke_state);
		}
		for (SDL_GPURenderState* const aa :
		     {m_world_aa_state, m_ui_aa_state, m_ui_pair_state, m_circle_aa_state, m_late_aa_state})
		{
			if (aa != nullptr)
			{
				SDL_DestroyGPURenderState(aa);
			}
		}
#ifdef DEF_CLAUDE_TESTING
		// the probe's pair too, released the same way as the depth objects
		if (m_probe_state != nullptr)
		{
			SDL_DestroyGPURenderState(m_probe_state);
		}
#endif
		if (SDL_GPUDevice* const device = gpu_device(); device != nullptr)
		{
			if (m_depth_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_depth_shader);
			}
			if (m_column_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_column_shader);
			}
			if (m_walk_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_walk_shader);
			}
			if (m_bubble_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_bubble_shader);
			}
			if (m_smoke_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_smoke_shader);
			}
			if (m_smoke_depth_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_smoke_depth_shader);
			}
			for (SDL_GPUShader* const shader : {m_aa_shader, m_aa_ui_shader, m_aa_pair_shader, m_aa_circle_shader,
			                                    m_aa_premultiplied_shader, m_water_shader, m_grass_shader,
			                                    m_grass_resolve_shader, m_model_composite_shader, m_model_order_shader})
			{
				if (shader != nullptr)
				{
					SDL_ReleaseGPUShader(device, shader);
				}
			}
			for (SDL_GPUSampler* const sampler : {m_point_sampler, m_linear_sampler})
			{
				if (sampler != nullptr)
				{
					SDL_ReleaseGPUSampler(device, sampler);
				}
			}
#ifdef DEF_CLAUDE_TESTING
			if (m_probe_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_probe_shader);
			}
#endif
		}
		for (SDL_Texture* const layer :
		     {m_world_target, m_water_mask, m_water_scene, m_water_fish, m_grass_ground, m_late_target})
		{
			if (layer != nullptr)
			{
				SDL_DestroyTexture(layer);
			}
		}
		if (m_light_target != nullptr)
		{
			SDL_DestroyTexture(m_light_target);
		}
		if (m_light_merge_target != nullptr)
		{
			SDL_DestroyTexture(m_light_merge_target);
		}
		if (m_shadow_mask_target != nullptr)
		{
			SDL_DestroyTexture(m_shadow_mask_target);
		}
		if (m_overexpose_target != nullptr)
		{
			SDL_DestroyTexture(m_overexpose_target);
		}
		if (m_depth.texture != nullptr)
		{
			SDL_DestroyTexture(m_depth.texture);
		}
		if (m_bubble_mask_texture != nullptr)
		{
			SDL_DestroyTexture(m_bubble_mask_texture);
			m_bubble_mask_texture = nullptr;
		}
		if (m_white_texel != nullptr)
		{
			SDL_DestroyTexture(m_white_texel);
			m_white_texel = nullptr;
		}
		if (m_occluder.texture != nullptr)
		{
			SDL_DestroyTexture(m_occluder.texture);
		}
		if (m_order.texture != nullptr)
		{
			SDL_DestroyTexture(m_order.texture);
		}
		if (m_player_mask.texture != nullptr)
		{
			SDL_DestroyTexture(m_player_mask.texture);
		}
		if (m_circle_compose != nullptr)
		{
			SDL_DestroyTexture(m_circle_compose);
		}
		if (m_circle_mask != nullptr)
		{
			SDL_DestroyTexture(m_circle_mask);
		}
		SDL_DestroyRenderer(m_renderer);
	}

	void sdl_renderer::clear(const color& clear_color)
	{
		SDL_SetRenderDrawColor(m_renderer, clear_color.r, clear_color.g, clear_color.b, clear_color.a);
		note_layer_draw();
		SDL_RenderClear(m_renderer);
	}

	void sdl_renderer::present()
	{
		// A custom state must never cross a frame, or the next frame's world and UI all run through it.
		// Guarded on the flag: the unset call errors on every backend but `gpu`.
		if (m_custom_state_bound)
		{
			log::warning("a custom render state was still bound at present - an unbalanced begin_depth_lit, "
			             "begin_column_depth, begin_walk_behind, begin_bubble_fade or begin_smoke");
			SDL_SetGPURenderState(m_renderer, nullptr);
			m_custom_state_bound = false;
		}
		m_depth_cut_bound = false;
		SDL_RenderPresent(m_renderer);
		++m_frame_serial;
		if (m_grass_gpu != nullptr)
		{
			m_grass_gpu->next_frame(); // whether or not this frame laid out any grass
		}
		m_late_active = false; // a world layer never closed leaves no late layer for the next frame
		m_grass_high_pending = false;
#ifdef DEF_CLAUDE_TESTING
		m_draw_stats_last = m_draw_stats_building;
		m_draw_stats_building = draw_stats{};
		m_last_drawn_texture = nullptr;
		m_in_world_layer = false;
#endif
	}

	void sdl_renderer::begin_world_layer(int view_width, int view_height)
	{
#ifdef DEF_CLAUDE_TESTING
		m_in_world_layer = true;
#endif
		// end_world_layer composites at this view size (larger than logical when zoomed out)
		m_world_view_w = view_width;
		m_world_view_h = view_height;
		const int want_w = view_width + world_layer_margin;
		// HB-0828: and the unshown band below it, which every world-sized layer mirrors
		const int want_h = view_height + world_layer_margin + world_overscan_bottom_px;
		if (m_world_target == nullptr || m_world_target_w != want_w || m_world_target_h != want_h)
		{
			if (m_world_target != nullptr)
			{
				SDL_DestroyTexture(m_world_target);
				m_world_target = nullptr;
			}
			m_world_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
			                                   SDL_TEXTUREACCESS_TARGET, want_w, want_h);
			if (m_world_target == nullptr)
			{
				log::error("world layer target {}x{} failed: {}", want_w, want_h, SDL_GetError());
				return; // non-fatal: subsequent world draws fall through to the window
			}
			m_world_target_w = want_w;
			m_world_target_h = want_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(want_w, want_h);
#endif
			// the chosen magnify filter; opaque, since the layer covers the view
			SDL_SetTextureScaleMode(m_world_target, static_cast<SDL_ScaleMode>(m_world_scale_mode));
			SDL_SetTextureBlendMode(m_world_target, SDL_BLENDMODE_NONE);
		}
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("set world target failed: {}", SDL_GetError());
		}
		m_grass_ground_ready = false; // HB-0742: a copy of last frame's ground colours no blade of this one
		m_player_mask_live = false;   // HB-0743: last frame's body is not this one's
		m_grass_high_pending = false;
		m_late_active = false;
		m_light_layer_drawn = false;
		m_overexpose_under_bodies = false;
		m_output_draws.clear(); // last frame's held draws (kept only if a world layer never closed)
		m_output_scopes.clear();
		m_output_capturing = false;
		m_order_live = false;
	}

	void sdl_renderer::end_world_layer(float offset_x, float offset_y)
	{
		if (!SDL_SetRenderTarget(m_renderer, nullptr))
		{
			log::warning("reset render target failed: {}", SDL_GetError());
		}
		if (m_world_target == nullptr)
		{
#ifdef DEF_CLAUDE_TESTING
			m_in_world_layer = false;
#endif
			return; // target creation failed earlier; the world drew straight to the window
		}
		// one blit scales the integer-grid target to the window and applies the sub-pixel scroll shift
		// HB-0828: the shown part only, the view and its margin; the bottom overscan stays off screen
		const float shown_w = static_cast<float>(m_world_target_w);
		const float shown_h = static_cast<float>(m_world_target_h - world_overscan_bottom_px);
		const SDL_FRect shown{0.0f, 0.0f, shown_w, shown_h};
		const SDL_FRect dest{-offset_x, -offset_y, shown_w, shown_h};
		// present the world at its own view size in the WORLD aspect, then restore the UI presentation
		const auto world_mode = static_cast<SDL_RendererLogicalPresentation>(m_world_presentation_mode);
		const auto ui_mode = static_cast<SDL_RendererLogicalPresentation>(m_presentation_mode);
		// flushed on both sides of the swap, as in enter/leave_output_space
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_world_view_w, m_world_view_h, world_mode);
		// 10..75% world anti-aliasing: the composite's seams eased by the shader (HB-0396)
		const bool shaded = m_world_aa_shaded && !m_custom_state_bound && m_world_aa_state != nullptr &&
		                    SDL_SetGPURenderState(m_renderer, m_world_aa_state);
		COUNT_DRAW(m_world_target); // counted on the world side: the composite is the world pass's last draw
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_world_target, &shown, &dest);
		if (shaded)
		{
			SDL_SetGPURenderState(m_renderer, nullptr);
		}
		// where the view landed on the output: the 3D bodies' cells are rendered at this scale next frame
		SDL_FRect world_rect{};
		const bool placed = SDL_GetRenderLogicalPresentationRect(m_renderer, &world_rect) && m_world_view_w > 0
		                    && m_world_view_h > 0 && world_rect.w > 0.0f && world_rect.h > 0.0f;
		if (placed)
		{
			const float across = world_rect.w / static_cast<float>(m_world_view_w);
			const float down = world_rect.h / static_cast<float>(m_world_view_h);
			m_model_output_scale = std::max(across, down);
			// the 3D bodies and the sprite layers over them, at the output resolution, under the blades and late layer
#ifdef DEF_CLAUDE_TESTING
			const auto composite_started = std::chrono::steady_clock::now();
#endif
			composite_output_draws(world_rect, offset_x, offset_y);
#ifdef DEF_CLAUDE_TESTING
			m_model_stats.composite_ms =
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - composite_started).count();
#endif
		}
		m_output_draws.clear();
		m_output_scopes.clear();
		m_output_capturing = false;
		// High (HB-0745): the blades over the composited world at the output resolution, then the late layer over them
		if (m_late_active)
		{
			m_late_active = false;
			if (m_grass_high_pending && placed)
			{
				draw_grass_high(world_rect, offset_x, offset_y);
			}
			// HB-0884: a late layer nothing drew into is transparent, and its premultiplied composite changes nothing
			if (m_late_dirty)
			{
				composite_late_layer(shown, dest);
			}
		}
		m_grass_high_pending = false;
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_ui_width, m_logical_height, ui_mode);
#ifdef DEF_CLAUDE_TESTING
		m_in_world_layer = false;
#endif
	}

	void sdl_renderer::begin_light_layer()
	{
		// the light buffer mirrors the world target's size so it composites 1:1 over it
		if (m_world_target == nullptr)
		{
			return; // no world layer to light (its creation failed); draws fall through harmlessly
		}
		if (m_light_target == nullptr || m_light_target_w != m_world_target_w ||
		    m_light_target_h != m_world_target_h)
		{
			destroy_stamp_reader(m_grass_resolve_state); // HB-0745: it binds the light layer
			destroy_stamp_reader(m_model_composite_state);
			if (m_light_target != nullptr)
			{
				SDL_DestroyTexture(m_light_target);
				m_light_target = nullptr;
			}
			m_light_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
			                                   m_world_target_w, m_world_target_h);
			if (m_light_target == nullptr)
			{
				log::error("light layer target {}x{} failed: {}", m_world_target_w, m_world_target_h,
				           SDL_GetError());
				return; // non-fatal: the world simply stays unlit (full bright)
			}
			m_light_target_w = m_world_target_w;
			m_light_target_h = m_world_target_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_world_target_w, m_world_target_h);
#endif
			SDL_SetTextureScaleMode(m_light_target, SDL_SCALEMODE_NEAREST); // composited 1:1, never scaled
		}
		if (!SDL_SetRenderTarget(m_renderer, m_light_target))
		{
			log::warning("set light target failed: {}", SDL_GetError());
			return; // m_light_layer_active stays false, so end will not composite a stale buffer
		}
		// BLACK = no light at all; every source, the sun included, adds from here
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, light_layer_dark_level, light_layer_dark_level,
		                       light_layer_dark_level, light_layer_opaque);
		SDL_RenderClear(m_renderer);
		m_light_layer_active = true;
	}

	void sdl_renderer::add_light_fill(const color& fill)
	{
		// only onto the light buffer itself: after a failed begin it would wash the world white, and inside a
		// merge scope end_light_merge would smear it
		if (!m_light_layer_active || m_light_merge_active)
		{
			return;
		}
		if (fill.r == light_layer_dark_level && fill.g == light_layer_dark_level &&
		    fill.b == light_layer_dark_level)
		{
			return; // adding nothing IS nothing: the common case at both ends of the cycle (no moon at noon)
		}
		// opaque ADD lays down the exact 8-bit level and leaves dstA alone; fill.a is unused. The null rect
		// covers the scroll margin too, but honours any clip, unlike the clear it replaced.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_ADD);
		SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, light_layer_opaque);
		COUNT_FILL();
		note_layer_draw();
		SDL_RenderFillRect(m_renderer, nullptr);
		// a light scope hands back NONE
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
	}

	void sdl_renderer::end_light_layer()
	{
		// composite only a buffer this frame's begin actually cleared
		if (!m_light_layer_active)
		{
			return;
		}
		m_light_layer_active = false;
		// world * light: white is a no-op, darkness scales the scene's own colours
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("restore world target failed: {}", SDL_GetError());
			return;
		}
		SDL_SetTextureBlendMode(m_light_target, SDL_BLENDMODE_MUL);
		COUNT_DRAW(m_light_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_light_target, nullptr, nullptr);
		m_light_layer_drawn = true;
		// HB-0745: what the late layer holds so far was drawn before the light, so it is lit too (premultiplied colour
		// times the light, its coverage kept); world draws then carry on in the late layer
		if (m_late_active)
		{
			if (!SDL_SetRenderTarget(m_renderer, m_late_target))
			{
				log::warning("restore late layer failed: {}", SDL_GetError());
				m_late_active = false;
				return;
			}
			// HB-0884: an untouched late layer is transparent black, which the multiply leaves as it is
			if (m_late_dirty)
			{
				COUNT_DRAW(m_light_target);
				note_layer_draw();
				SDL_RenderTexture(m_renderer, m_light_target, nullptr, nullptr);
			}
		}
	}

	void sdl_renderer::begin_overexpose_layer()
	{
		// mirrors the world target for a 1:1 composite, exactly as the light buffer does
		if (m_world_target == nullptr)
		{
			return; // no world layer to over-expose (its creation failed); draws fall through harmlessly
		}
		// legal only directly inside the world layer, after the multiply; refuse any other nesting
		if (m_light_layer_active || m_light_merge_active || m_shadow_mask_active || m_depth.active || m_occluder.active
		    || m_overexpose_active)
		{
			log::warning("over-expose layer opened inside another render scope - ignored");
			return; // m_overexpose_active stays as it was, so no composite is invented
		}
		if (m_overexpose_target == nullptr || m_overexpose_w != m_world_target_w
		    || m_overexpose_h != m_world_target_h)
		{
			destroy_stamp_reader(m_model_composite_state); // it binds the over-expose layer
			if (m_overexpose_target != nullptr)
			{
				SDL_DestroyTexture(m_overexpose_target);
				m_overexpose_target = nullptr;
			}
			m_overexpose_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
			                                        SDL_TEXTUREACCESS_TARGET, m_world_target_w,
			                                        m_world_target_h);
			if (m_overexpose_target == nullptr)
			{
				log::error("over-expose layer target {}x{} failed: {}", m_world_target_w, m_world_target_h,
				           SDL_GetError());
				return; // non-fatal: the scene simply loses its highlights, the multiply layer is untouched
			}
			m_overexpose_w = m_world_target_w;
			m_overexpose_h = m_world_target_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_world_target_w, m_world_target_h);
#endif
			SDL_SetTextureScaleMode(m_overexpose_target, SDL_SCALEMODE_NEAREST); // composited 1:1, never scaled
		}
		// remember the target to restore rather than assuming the world target
		m_overexpose_return = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_overexpose_target))
		{
			log::warning("set over-expose target failed: {}", SDL_GetError());
			m_overexpose_return = nullptr;
			return; // m_overexpose_active stays false, so end will not composite a stale buffer
		}
		// black at full alpha adds exactly zero through the ADD composite
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, light_layer_dark_level, light_layer_dark_level,
		                       light_layer_dark_level, light_layer_opaque);
		SDL_RenderClear(m_renderer);
		m_overexpose_active = true;
		m_overexpose_dirty = false;
	}

	void sdl_renderer::end_overexpose_layer()
	{
		// composite only a buffer this frame's begin actually cleared
		if (!m_overexpose_active)
		{
			return;
		}
		m_overexpose_active = false;
		// back to the target this scope opened over, then ADD past the painted colour
		SDL_Texture* const restore_to = m_overexpose_return;
		m_overexpose_return = nullptr;
		if (!SDL_SetRenderTarget(m_renderer, restore_to))
		{
			log::warning("restore target after over-expose layer failed: {}", SDL_GetError());
			return;
		}
		// HB-0884: a layer nothing drew into is still its black clear, which ADDs exactly nothing
		if (!m_overexpose_dirty)
		{
			return;
		}
		SDL_SetTextureBlendMode(m_overexpose_target, SDL_BLENDMODE_ADD);
		COUNT_DRAW(m_overexpose_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_overexpose_target, nullptr, nullptr);
		// onto the world layer it lies UNDER the output-space bodies, so their composite adds it; onto the late layer
		// (opened after the bodies' sprite pass) it is composited over them already
		m_overexpose_under_bodies = restore_to == m_world_target;
	}

	// True iff the depth buffer is now the target: every failure exit leaves the caller's target untouched,
	// and a stamp drawn after a false would paint the depth field over the visible frame.
	bool sdl_renderer::begin_depth_stamp()
	{
		// the light pool, then the grass states (HB-0742) and the effects' depth cut and smoke (HB-0747), which bind the
		// stamp too
		std::array<SDL_GPURenderState**, depth_state_pool_size + 5> readers{};
		for (std::size_t turn = 0; turn < depth_state_pool_size; ++turn)
		{
			readers[turn] = &m_depth_states[turn];
		}
		readers[depth_state_pool_size] = &m_grass_state;
		readers[depth_state_pool_size + 1] = &m_grass_resolve_state;
		readers[depth_state_pool_size + 2] = &m_depth_cut_state;
		readers[depth_state_pool_size + 3] = &m_smoke_cut_state;
		readers[depth_state_pool_size + 4] = &m_model_composite_state;
		return begin_stamp(m_depth, readers, "depth stamp");
	}

	void sdl_renderer::end_depth_stamp()
	{
		end_stamp(m_depth, "depth stamp");
	}

	bool sdl_renderer::begin_occluder_stamp()
	{
		// the walk-behind test and the ground-depth smoke (HB-0355) both bind it
		const std::array readers{&m_walk_state, &m_smoke_depth_state, &m_model_composite_state, &m_model_order_state};
		return begin_stamp(m_occluder, readers, "occluder stamp");
	}

	void sdl_renderer::end_occluder_stamp()
	{
		end_stamp(m_occluder, "occluder stamp");
	}

	bool sdl_renderer::begin_player_mask()
	{
		// the reader's own gate: written only when the grass will read it
		if (!bubble_available() || m_bubble.amount <= 0.0f)
		{
			return false;
		}
		// the grass states bind it
		const std::array readers{&m_grass_state, &m_grass_resolve_state};
		const bool opened = begin_stamp(m_player_mask, readers, "player mask");
		m_player_mask_live = opened && m_player_mask.valid;
		return opened;
	}

	void sdl_renderer::end_player_mask()
	{
		end_stamp(m_player_mask, "player mask");
	}

	void sdl_renderer::destroy_stamp_reader(SDL_GPURenderState*& reader)
	{
		if (reader == nullptr)
		{
			return;
		}
		SDL_DestroyGPURenderState(reader);
		reader = nullptr;
	}

	bool sdl_renderer::begin_stamp(stamp_target& stamp, std::span<SDL_GPURenderState** const> readers,
	                               std::string_view what)
	{
		if (m_world_target == nullptr)
		{
			// invalidate here too, or a reader would compare against the previous view's stale stamp
			stamp.valid = false;
			return false; // no world layer to describe the depth of
		}
		if (stamp.texture == nullptr || stamp.width != m_world_target_w || stamp.height != m_world_target_h)
		{
			// the readers bind this texture: drop them here, BEFORE the destroy, so a failed create can never
			// leave a state holding a freed handle
			for (SDL_GPURenderState** const reader : readers)
			{
				destroy_stamp_reader(*reader);
			}
			// the replacement has not been cleared yet, and everything from here to the clear below can fail
			stamp.valid = false;
			if (stamp.texture != nullptr)
			{
				SDL_DestroyTexture(stamp.texture);
				stamp.texture = nullptr;
			}
			stamp.texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
			                                  m_world_target_w, m_world_target_h);
			if (stamp.texture == nullptr)
			{
				log::error("{} target {}x{} failed: {}", what, m_world_target_w, m_world_target_h, SDL_GetError());
				return false; // non-fatal: the reader simply degrades as it does without the stamp
			}
			stamp.width = m_world_target_w;
			stamp.height = m_world_target_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_world_target_w, m_world_target_h);
#endif
			// NEAREST is mandatory: a linear sample between two encoded rows invents a row
			SDL_SetTextureScaleMode(stamp.texture, SDL_SCALEMODE_NEAREST);
		}
		// remember the target to restore; this scope may open over any target
		stamp.return_to = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, stamp.texture))
		{
			log::warning("set {} target failed: {}", what, SDL_GetError());
			// a failed bind leaves undefined VRAM behind a non-null texture, and no scope is open to restore
			stamp.valid = false;
			stamp.return_to = nullptr;
			return false; // stamp.active stays false, and the caller's target is untouched
		}
		// TRANSPARENT = no sprite here, which a reader takes as "nothing in front"
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, transparent_level, transparent_level, transparent_level,
		                       transparent_level);
		// the scope is open from the bind, so a failed clear still returns true; it only invalidates the contents
		if (!SDL_RenderClear(m_renderer))
		{
			log::warning("clear {} failed: {}", what, SDL_GetError());
			stamp.valid = false;
		}
		else
		{
			// the only point at which every pixel holds a defined value
			stamp.valid = true;
		}
		stamp.active = true;
		return true;
	}

	void sdl_renderer::end_stamp(stamp_target& stamp, std::string_view what)
	{
		// safe after a begin that returned false: nothing was bound, so there is nothing to restore
		if (!stamp.active)
		{
			return;
		}
		stamp.active = false;
		// nothing is composited: the stamp is data for a later sampler
		if (!SDL_SetRenderTarget(m_renderer, stamp.return_to))
		{
			log::warning("restore target after {} failed: {}", what, SDL_GetError());
		}
		stamp.return_to = nullptr;
		// No flush here: SDL handles the transition, and a per-frame flush was part of a measured frame-rate
		// regression. Do not add one back without a measurement.
	}

	bool sdl_renderer::depth_lit_available() const
	{
		// cheapest first; deliberately not a per-frame readiness test
		if (m_depth_shader_failed)
		{
			return false; // already tried and could not; the latch is one-shot for exactly this
		}
		if (gpu_device() == nullptr)
		{
			return false; // no GPU device means no SDL_GPURenderState and so no fragment shader at all
		}
		return !depth_lit_backend_blocked();
	}

	bool sdl_renderer::depth_lit_backend_blocked() const
	{
		const std::string_view backend = get_backend_name();
		if (backend.find(depth_lit_blocked_gpu_driver) == std::string_view::npos)
		{
			return false;
		}
		if (!m_depth_backend_reported)
		{
			m_depth_backend_reported = true;
			// one info line: a machine capability, not a fault, but otherwise the only symptom is missing light
			log::info("depth-aware light unavailable on backend '{}': SDL_GPU's D3D12 path cannot create a "
			          "graphics pipeline for a custom fragment shader and drops the draws while reporting "
			          "success, so local light falls back to the pre-shader wash",
			          backend);
		}
		return true;
	}

	SDL_GPUShader* sdl_renderer::create_fragment_shader(std::span<const shader_blob> blobs, std::uint32_t samplers,
	                                                    std::uint32_t uniform_buffers, std::string_view what)
	{
		SDL_GPUDevice* const device = gpu_device();
		if (device == nullptr)
		{
			// a capability report, not a fault: the game draws correctly without custom shaders
			log::info("{} unavailable: backend '{}' exposes no GPU device", what, get_backend_name());
			return nullptr;
		}
		const shader_blob* chosen = choose_shader_blob(blobs, SDL_GetGPUShaderFormats(device));
		if (chosen == nullptr)
		{
			log::info("{} unavailable: no embedded blob matches device '{}'", what, SDL_GetGPUDeviceDriver(device));
			return nullptr;
		}
		SDL_GPUShaderCreateInfo shader_info{};
		shader_info.code = chosen->code;
		shader_info.code_size = chosen->size;
		shader_info.entrypoint = shader_entry_point.data();
		shader_info.format = to_sdl_shader_format(chosen->format);
		shader_info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
		// must match exactly what is bound, or SDL asserts a missing sampler binding
		shader_info.num_samplers = samplers;
		shader_info.num_uniform_buffers = uniform_buffers;
		SDL_GPUShader* const shader = SDL_CreateGPUShader(device, &shader_info);
		if (shader == nullptr)
		{
			log::warning("{}: SDL_CreateGPUShader failed: {}", what, SDL_GetError());
			return nullptr;
		}
		log::info("{} ready: {} bytes of {} on '{}'", what, chosen->size, shader_format_name(chosen->format),
		          get_backend_name());
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::gpu_state_creates);
#endif
		return shader;
	}

	bool sdl_renderer::ensure_point_sampler(std::string_view what)
	{
		if (m_point_sampler == nullptr)
		{
			// POINT filtering, as for a stamp's own texture
			m_point_sampler = create_clamped_sampler(false, what);
		}
		return m_point_sampler != nullptr;
	}

	SDL_GPUSampler* sdl_renderer::create_clamped_sampler(bool linear, std::string_view what)
	{
		SDL_GPUDevice* const device = gpu_device();
		if (device == nullptr)
		{
			return nullptr;
		}
		// clamped so the edge cannot wrap
		const SDL_GPUFilter filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
		SDL_GPUSamplerCreateInfo sampler_info{};
		sampler_info.min_filter = filter;
		sampler_info.mag_filter = filter;
		sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
		sampler_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		SDL_GPUSampler* const sampler = SDL_CreateGPUSampler(device, &sampler_info);
		if (sampler == nullptr)
		{
			log::warning("{}: SDL_CreateGPUSampler failed: {}", what, SDL_GetError());
			return nullptr;
		}
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::gpu_state_creates);
#endif
		return sampler;
	}

	SDL_GPURenderState* sdl_renderer::create_render_state(SDL_GPUShader* shader, SDL_Texture* sampled,
	                                                      std::string_view what, SDL_Texture* sampled_second,
	                                                      SDL_GPUSampler* sampler)
	{
		std::array<SDL_GPUTextureSamplerBinding, 2> bindings{};
		std::size_t bound = 0;
		for (SDL_Texture* const texture : {sampled, sampled_second})
		{
			if (texture == nullptr)
			{
				continue;
			}
			// the texture's own GPU texture, which is what the shader samples at t1 (then t2)
			auto* const sampled_gpu = static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(
				SDL_GetTextureProperties(texture), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
			if (sampled_gpu == nullptr)
			{
				log::warning("{}: the stamp exposes no GPU texture", what);
				return nullptr;
			}
			bindings[bound].texture = sampled_gpu;
			bindings[bound].sampler = sampler != nullptr ? sampler : m_point_sampler;
			++bound;
		}
		return create_render_state(shader, std::span<const SDL_GPUTextureSamplerBinding>(bindings.data(), bound), what);
	}

	SDL_GPURenderState* sdl_renderer::create_render_state(SDL_GPUShader* shader,
	                                                      std::span<const SDL_GPUTextureSamplerBinding> bindings,
	                                                      std::string_view what)
	{
		SDL_GPURenderStateCreateInfo state_info{};
		state_info.fragment_shader = shader;
		state_info.num_sampler_bindings = static_cast<Sint32>(bindings.size());
		state_info.sampler_bindings = bindings.empty() ? nullptr : bindings.data();
		SDL_GPURenderState* const state = SDL_CreateGPURenderState(m_renderer, &state_info);
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note(frame_mark::gpu_state_creates);
#endif
		if (state == nullptr)
		{
			log::warning("{}: SDL_CreateGPURenderState failed: {}", what, SDL_GetError());
		}
		return state;
	}

	bool sdl_renderer::bind_render_state(SDL_GPURenderState* state, std::span<const float> params,
	                                     std::string_view what)
	{
		// slot 1: SDL overwrites slot 0 with its own constants on every draw. Changing the uniforms of a state
		// already used this frame makes SDL flush first - the per-draw cost every reader here pays.
		if (!SDL_SetGPURenderStateFragmentUniforms(state, depth_uniform_slot, params.data(),
		                                           static_cast<std::uint32_t>(params.size_bytes())))
		{
			log::warning("{}: fragment uniforms failed: {}", what, SDL_GetError());
			return false;
		}
		if (!SDL_SetGPURenderState(m_renderer, state))
		{
			log::warning("{}: SDL_SetGPURenderState failed: {}", what, SDL_GetError());
			return false;
		}
		// bound until the matching end; present() sweeps it if that never comes
		m_custom_state_bound = true;
		return true;
	}

	bool sdl_renderer::begin_depth_lit(float light_row, float row_softness)
	{
		if (m_depth_shader_failed || m_depth.texture == nullptr)
		{
			return false;
		}
		// a non-null target can still hold undefined VRAM; not latched, since the next good stamp clears it
		if (!m_depth.valid)
		{
			return false;
		}
		// the next state in turn; the warm path, once per emitter per frame, is a uniform upload and a bind
		SDL_GPURenderState*& depth_state = m_depth_states[m_depth_state_next];
		m_depth_state_next = (m_depth_state_next + 1) % depth_state_pool_size;
		if (!ensure_depth_state(depth_state))
		{
			return false;
		}
		return set_depth_lit_uniforms(depth_state, light_row, row_softness);
	}

	void sdl_renderer::prewarm_depth_lit()
	{
		// the cheap test first: the whole pool is built together, so a live last slot means nothing to do
		if (m_depth_shader_failed || m_depth.texture == nullptr || m_depth_states.back() != nullptr)
		{
			return;
		}
		for (SDL_GPURenderState*& depth_state : m_depth_states)
		{
			if (!ensure_depth_state(depth_state))
			{
				return; // latched failed: begin_depth_lit draws the pre-shader way, as it would have lazily
			}
		}
	}

	bool sdl_renderer::ensure_depth_state(SDL_GPURenderState*& depth_state)
	{
		if (depth_state != nullptr)
		{
			return true;
		}
		// refuse the driver that reports success and drops the draws; latched
		if (depth_lit_backend_blocked())
		{
			m_depth_shader_failed = true;
			return false;
		}
		// Needs Vulkan: SDL_GPU's D3D12 cannot build a custom-shader pipeline (measured 2026-07-30). The DXIL
		// row stays in the table for the day that is fixed.
		if (m_depth_shader == nullptr)
		{
			m_depth_shader = create_fragment_shader(light_depth_blobs, depth_shader_samplers,
			                                        depth_shader_uniform_buffers, "depth-aware light");
		}
		if (m_depth_shader == nullptr || !ensure_point_sampler("depth-aware light"))
		{
			m_depth_shader_failed = true;
			return false;
		}
		depth_state = create_render_state(m_depth_shader, m_depth.texture, "depth-aware light");
		if (depth_state == nullptr)
		{
			m_depth_shader_failed = true;
			return false;
		}
		return true;
	}

	bool sdl_renderer::set_depth_lit_uniforms(SDL_GPURenderState* depth_state, float light_row, float row_softness)
	{
		// the depth texel size (pixel position -> UV), then this light's row and softness
		const std::array<float, depth_uniform_floats> params{1.0f / static_cast<float>(m_depth.width),
		                                                     1.0f / static_cast<float>(m_depth.height), light_row,
		                                                     row_softness};
		if (!bind_render_state(depth_state, params, "depth-aware light"))
		{
			m_depth_shader_failed = true;
			return false;
		}
		return true;
	}

	void sdl_renderer::end_depth_lit()
	{
		// unconditional: a null state means SDL's own shaders
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
	}

	bool sdl_renderer::walk_behind_available() const
	{
		// the same capability as the light compare (a custom fragment shader that is not silently dropped)
		return !m_walk_behind_failed && depth_lit_available();
	}

	bool sdl_renderer::begin_column_depth(const column_depth_rows& columns)
	{
		if (!walk_behind_available() || columns.rows.empty() || columns.rows.size() > column_depth_max_columns
		    || columns.column_width <= 0.0f || m_custom_state_bound)
		{
			return false; // the caller stamps its single row, as before
		}
		if (m_column_state == nullptr)
		{
			if (m_column_shader == nullptr)
			{
				m_column_shader = create_fragment_shader(column_depth_blobs, column_shader_samplers,
				                                         depth_shader_uniform_buffers, "walk-behind column stamp");
			}
			m_column_state = m_column_shader != nullptr
			                     ? create_render_state(m_column_shader, nullptr, "walk-behind column stamp")
			                     : nullptr;
			if (m_column_state == nullptr)
			{
				m_walk_behind_failed = true;
				return false;
			}
		}
		// the shader reads fragment positions, which are TARGET pixels: carry this target's render scale over
		float scale_x = 1.0f;
		float scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &scale_x, &scale_y);
		// the header (origin, width, count, one row's red step), then the rows; unused columns stay zero
		std::array<float, column_header_floats + column_depth_max_columns> params{
			columns.origin_x * scale_x, columns.column_width * scale_x, static_cast<float>(columns.rows.size()),
			1.0f / channel_max_f};
		std::ranges::copy(columns.rows, params.begin() + column_header_floats);
		if (!bind_render_state(m_column_state, params, "walk-behind column stamp"))
		{
			m_walk_behind_failed = true;
			return false;
		}
		return true;
	}

	void sdl_renderer::end_column_depth()
	{
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
	}

	bool sdl_renderer::begin_walk_behind(float subject_row, bubble_reveal reveal)
	{
		return begin_stamp_test(m_walk_state, m_occluder, subject_row, reveal, "walk-behind test");
	}

	bool sdl_renderer::begin_depth_cut(float subject_row, bubble_reveal reveal)
	{
		// only these scopes route fills through the white texel; every other stamp test keeps SDL's own fill
		m_depth_cut_bound = begin_stamp_test(m_depth_cut_state, m_depth, subject_row, reveal, "depth cut");
		return m_depth_cut_bound;
	}

	bool sdl_renderer::begin_stamp_test(SDL_GPURenderState*& state, const stamp_target& stamp, float subject_row,
	                                    bubble_reveal reveal, std::string_view what)
	{
		// only against a stamp cleared this frame; a stale one would hide art at random
		if (!walk_behind_available() || stamp.texture == nullptr || !stamp.valid || stamp.active || m_custom_state_bound)
		{
			return false;
		}
		if (state == nullptr)
		{
			if (m_walk_shader == nullptr)
			{
				m_walk_shader = create_fragment_shader(walk_behind_blobs, walk_shader_samplers,
				                                       depth_shader_uniform_buffers, "walk-behind test");
			}
			if (m_walk_shader == nullptr || !ensure_point_sampler("walk-behind test"))
			{
				m_walk_behind_failed = true;
				return false;
			}
			if (!ensure_bubble_mask_texture())
			{
				m_walk_behind_failed = true;
				return false;
			}
			state = create_render_state(m_walk_shader, stamp.texture, what, m_bubble_mask_texture);
			if (state == nullptr)
			{
				m_walk_behind_failed = true;
				return false;
			}
		}
		// the header, then the bubble's lines: no reveal (the old discard) unless a live bubble fades the art too
		const bool revealed = reveal != bubble_reveal::none && bubble_available() && m_bubble.amount > 0.0f;
		const std::array<float, bubble_uniform_floats> bubble = bubble_uniforms(
			revealed ? m_bubble.amount : 0.0f, reveal == bubble_reveal::whole ? bubble_reveal_whole : 0.0f);
		std::array<float, walk_uniform_floats> params{1.0f / static_cast<float>(stamp.width),
		                                              1.0f / static_cast<float>(stamp.height), subject_row,
		                                              walk_behind_coverage_cut};
		std::ranges::copy(bubble, params.begin() + walk_header_floats);
		if (!bind_render_state(state, params, what))
		{
			m_walk_behind_failed = true;
			return false;
		}
		return true;
	}

	void sdl_renderer::end_stamp_test()
	{
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
		m_depth_cut_bound = false;
	}

	bool sdl_renderer::fill_through_texel(const SDL_FRect& dest, const color& fill)
	{
		if (m_white_texel_failed)
		{
			return false;
		}
		if (m_white_texel == nullptr)
		{
			constexpr std::array<std::uint8_t, rgba_bytes_per_pixel> white{0xFF, 0xFF, 0xFF, 0xFF};
			m_white_texel = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 1, 1);
			if (m_white_texel == nullptr || !SDL_UpdateTexture(m_white_texel, nullptr, white.data(), rgba_bytes_per_pixel))
			{
				// latched: the fills fall back to SDL's own for the rest of the run, logged once
				log::warning("white texel failed, fills in a depth cut use the plain fill: {}", SDL_GetError());
				if (m_white_texel != nullptr)
				{
					SDL_DestroyTexture(m_white_texel);
					m_white_texel = nullptr;
				}
				m_white_texel_failed = true;
				return false;
			}
			SDL_SetTextureScaleMode(m_white_texel, SDL_SCALEMODE_NEAREST);
			SDL_SetTextureBlendMode(m_white_texel, SDL_BLENDMODE_BLEND);
		}
		// the fill's colour and alpha as the texel's modulation, under the same blend as SDL_RenderFillRect
		SDL_SetTextureColorMod(m_white_texel, fill.r, fill.g, fill.b);
		SDL_SetTextureAlphaMod(m_white_texel, fill.a);
		COUNT_DRAW(m_white_texel);
		note_layer_draw();
		return SDL_RenderTexture(m_renderer, m_white_texel, nullptr, &dest);
	}

	bool sdl_renderer::bubble_available() const
	{
		// the same capability as the light compare: a custom fragment shader that is not silently dropped
		return !m_bubble_failed && depth_lit_available();
	}

	void sdl_renderer::set_bubble(const see_through_bubble& bubble)
	{
		m_bubble = bubble;
		m_bubble_uniforms_stale = true;
	}

	bool sdl_renderer::ensure_bubble_mask_texture()
	{
		if (m_bubble_mask_texture != nullptr)
		{
			return true;
		}
		m_bubble_mask_texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
		                                          bubble_mask_texture_size, bubble_mask_texture_size);
		if (m_bubble_mask_texture == nullptr)
		{
			log::warning("bubble footprint mask texture failed: {}", SDL_GetError());
			return false;
		}
		SDL_SetTextureScaleMode(m_bubble_mask_texture, SDL_SCALEMODE_NEAREST);
		// defined contents from the start: the shader never samples outside the used corner, but VRAM is not zero
		const std::vector<std::uint8_t> blank(static_cast<std::size_t>(bubble_mask_texture_size)
		                                          * bubble_mask_texture_size * bubble_mask_bytes_per_texel,
		                                      0);
		SDL_UpdateTexture(m_bubble_mask_texture, nullptr, blank.data(),
		                  bubble_mask_texture_size * bubble_mask_bytes_per_texel);
		return true;
	}

	void sdl_renderer::set_bubble_mask(const bubble_mask& mask)
	{
		m_bubble_uniforms_stale = true;
		m_bubble_mask_active = false;
		const std::size_t texel_count = static_cast<std::size_t>(std::max(mask.width, 0))
		                                * static_cast<std::size_t>(std::max(mask.height, 0));
		if (m_bubble_failed || texel_count == 0 || mask.texels.size() < texel_count
		    || mask.width > bubble_mask_texture_size || mask.height > bubble_mask_texture_size
		    || !ensure_bubble_mask_texture())
		{
			return;
		}
		// one value to four channels, into a buffer that is kept: only the first frames ever grow it
		m_bubble_mask_upload.resize(texel_count * bubble_mask_bytes_per_texel);
		for (std::size_t index = 0; index < texel_count; ++index)
		{
			std::fill_n(m_bubble_mask_upload.begin() + static_cast<std::ptrdiff_t>(index * bubble_mask_bytes_per_texel),
			            bubble_mask_bytes_per_texel, mask.texels[index]);
		}
		const SDL_Rect used{0, 0, mask.width, mask.height};
		if (!SDL_UpdateTexture(m_bubble_mask_texture, &used, m_bubble_mask_upload.data(),
		                       mask.width * bubble_mask_bytes_per_texel))
		{
			log::warning("bubble footprint mask upload failed: {}", SDL_GetError());
			return;
		}
		m_bubble_mask = mask;
		m_bubble_mask.texels = {};
		m_bubble_mask_active = true;
	}

	std::array<float, sdl_renderer::bubble_uniform_floats> sdl_renderer::bubble_uniforms(float reveal,
	                                                                                      float whole) const
	{
		// the shaders read fragment positions, which are TARGET pixels: carry this target's render scale over
		float scale_x = 1.0f;
		float scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &scale_x, &scale_y);
		const float mask_texel = 1.0f / static_cast<float>(bubble_mask_texture_size);
		return {m_bubble.centre_x * scale_x, m_bubble.centre_y * scale_y, m_bubble.core_x * scale_x,
		        m_bubble.core_y * scale_y,   m_bubble.margin * scale_x,   m_bubble.feather * scale_x,
		        reveal,                      whole,
		        // the footprint mask (HB-0681): origin, px per texel, enabled; then the used size and 1 / texture size
		        m_bubble_mask.origin_x * scale_x, m_bubble_mask.origin_y * scale_y,
		        m_bubble_mask.texel_pixels * scale_x, m_bubble_mask_active ? 1.0f : 0.0f,
		        static_cast<float>(m_bubble_mask.width), static_cast<float>(m_bubble_mask.height), mask_texel,
		        mask_texel};
	}

	bool sdl_renderer::begin_bubble_fade()
	{
		if (!bubble_available() || m_bubble.amount <= 0.0f || m_custom_state_bound)
		{
			return false; // the art draws opaque, as before
		}
		if (m_bubble_state == nullptr)
		{
			if (m_bubble_shader == nullptr)
			{
				m_bubble_shader = create_fragment_shader(bubble_fade_blobs, bubble_shader_samplers,
				                                         depth_shader_uniform_buffers, "see-through bubble");
			}
			m_bubble_state = m_bubble_shader != nullptr && ensure_point_sampler("see-through bubble")
			                         && ensure_bubble_mask_texture()
			                     ? create_render_state(m_bubble_shader, m_bubble_mask_texture, "see-through bubble")
			                     : nullptr;
			if (m_bubble_state == nullptr)
			{
				// once: the latch stops every later frame asking again
				log::warning("see-through bubble off: its shader or render state could not be built");
				m_bubble_failed = true;
				return false;
			}
		}
		// one upload per set_bubble, before the state's first use this frame, so binding it again costs no flush
		if (m_bubble_uniforms_stale)
		{
			const std::array<float, bubble_uniform_floats> params = bubble_uniforms(m_bubble.amount, 0.0f);
			if (!SDL_SetGPURenderStateFragmentUniforms(m_bubble_state, depth_uniform_slot, params.data(),
			                                           static_cast<std::uint32_t>(sizeof(params))))
			{
				log::warning("see-through bubble off: fragment uniforms failed: {}", SDL_GetError());
				m_bubble_failed = true;
				return false;
			}
			m_bubble_uniforms_stale = false;
		}
		if (!SDL_SetGPURenderState(m_renderer, m_bubble_state))
		{
			log::warning("see-through bubble off: SDL_SetGPURenderState failed: {}", SDL_GetError());
			m_bubble_failed = true;
			return false;
		}
		m_custom_state_bound = true;
		return true;
	}

	void sdl_renderer::end_bubble_fade()
	{
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
	}

	bool sdl_renderer::smoke_available() const
	{
		// the same capability as the light compare: a custom fragment shader that is not silently dropped
		return !m_smoke_failed && depth_lit_available();
	}

	bool sdl_renderer::begin_smoke(const smoke_noise& noise)
	{
		if (!smoke_available() || m_custom_state_bound || noise.cell_pixels <= 0.0f)
		{
			return false; // the field draws as a plain haze
		}
		if (m_smoke_state == nullptr)
		{
			if (m_smoke_shader == nullptr)
			{
				m_smoke_shader = create_fragment_shader(teleport_smoke_blobs, smoke_shader_samplers,
				                                        depth_shader_uniform_buffers, "teleport smoke");
			}
			m_smoke_state = m_smoke_shader != nullptr ? create_render_state(m_smoke_shader, nullptr, "teleport smoke")
			                                          : nullptr;
			if (m_smoke_state == nullptr)
			{
				// once: the latch stops every later frame asking again
				log::warning("teleport smoke shader off: its shader or render state could not be built");
				m_smoke_failed = true;
				return false;
			}
		}
		// once per frame, before the state's first use, so the field draws inside the scope cost no flush
		const std::array<float, smoke_uniform_floats> params = smoke_noise_uniforms(noise);
		if (!bind_render_state(m_smoke_state, params, "teleport smoke"))
		{
			m_smoke_failed = true;
			return false;
		}
		return true;
	}

	std::array<float, sdl_renderer::smoke_uniform_floats> sdl_renderer::smoke_noise_uniforms(
		const smoke_noise& noise) const
	{
		// the shader reads fragment positions, which are TARGET pixels: carry this target's render scale over
		float scale_x = 1.0f;
		float scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &scale_x, &scale_y);
		return {1.0f / (scale_x * noise.cell_pixels), 1.0f / (scale_y * noise.cell_pixels),
		        noise.origin_x / noise.cell_pixels,   noise.origin_y / noise.cell_pixels,
		        noise.broad_drift_x,                  noise.broad_drift_y,
		        noise.fine_drift_x,                   noise.fine_drift_y,
		        noise.period_cells,                   noise.fine_scale,
		        noise.contrast,                       noise.erosion};
	}

	bool sdl_renderer::ground_depth_available() const
	{
		return !m_smoke_depth_failed && walk_behind_available();
	}

	bool sdl_renderer::begin_smoke_depth(const smoke_noise* noise, const ground_depth& depth)
	{
		// only against a stamp cleared this frame, as the walk-behind test: the occluder (large objects), or HB-0747's
		// depth stamp (every body and object), where the same test keeps open ground or one object's visible pixels
		const bool on_depth = depth.stamp == ground_stamp::depth;
		const stamp_target& stamp = on_depth ? m_depth : m_occluder;
		SDL_GPURenderState*& state = on_depth ? m_smoke_cut_state : m_smoke_depth_state;
		if (!ground_depth_available() || stamp.texture == nullptr || !stamp.valid || stamp.active
		    || m_custom_state_bound || (noise != nullptr && noise->cell_pixels <= 0.0f))
		{
			return false;
		}
		const bool owned = depth.cover == ground_cover::over_art;
		if (owned
		    && (depth.owner == nullptr || depth.owner->rows.empty() || depth.owner->rows.size() > column_depth_max_columns
		        || depth.owner->column_width <= 0.0f))
		{
			return false; // an over-art draw without its owner would paint every object
		}
		if (state == nullptr)
		{
			if (m_smoke_depth_shader == nullptr)
			{
				m_smoke_depth_shader = create_fragment_shader(teleport_smoke_depth_blobs, smoke_depth_shader_samplers,
				                                              depth_shader_uniform_buffers, "teleport smoke depth");
			}
			if (m_smoke_depth_shader == nullptr || !ensure_point_sampler("teleport smoke depth"))
			{
				m_smoke_depth_failed = true;
				return false;
			}
			state = create_render_state(m_smoke_depth_shader, stamp.texture, "teleport smoke depth");
			if (state == nullptr)
			{
				log::warning("teleport smoke depth off: its render state could not be built");
				m_smoke_depth_failed = true;
				return false;
			}
		}
		float scale_x = 1.0f;
		float scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &scale_x, &scale_y);
		std::array<float, smoke_depth_uniform_floats> params{};
		if (noise != nullptr)
		{
			std::ranges::copy(smoke_noise_uniforms(*noise), params.begin());
		}
		const std::size_t columns = owned ? depth.owner->rows.size() : 0;
		const float column_origin = owned ? depth.owner->origin_x * scale_x : 0.0f;
		const float column_width = owned ? depth.owner->column_width * scale_x : 0.0f;
		const std::array<float, smoke_depth_line_floats> lines{
			1.0f / static_cast<float>(stamp.width),
			1.0f / static_cast<float>(stamp.height),
			walk_behind_coverage_cut,
			owned ? ground_dropped : ground_kept, // open ground: the open draw only
			static_cast<float>(depth.owner_art.x) * scale_x,
			static_cast<float>(depth.owner_art.y) * scale_y,
			static_cast<float>(depth.owner_art.x + depth.owner_art.width) * scale_x,
			static_cast<float>(depth.owner_art.y + depth.owner_art.height) * scale_y,
			column_origin,
			column_width,
			static_cast<float>(columns),
			noise == nullptr ? smoke_plain : smoke_noised};
		std::ranges::copy(lines, params.begin() + smoke_uniform_floats);
		if (owned)
		{
			std::ranges::copy(depth.owner->rows, params.begin() + smoke_uniform_floats + smoke_depth_line_floats);
		}
		if (!bind_render_state(state, params, "teleport smoke depth"))
		{
			m_smoke_depth_failed = true;
			return false;
		}
		return true;
	}

	void sdl_renderer::end_smoke()
	{
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
	}

	bool sdl_renderer::water_available() const
	{
		// the same capability gate as every custom fragment shader: on SDL_GPU's D3D12 the draws vanish silently
		return !m_water_failed && depth_lit_available();
	}

	bool sdl_renderer::ensure_water_targets()
	{
		if (m_water_mask != nullptr && m_water_w == m_world_target_w && m_water_h == m_world_target_h)
		{
			return true;
		}
		// the state binds the mask: dropped FIRST, so a failed create never leaves it holding a freed texture
		destroy_stamp_reader(m_water_state);
		for (SDL_Texture** const layer : {&m_water_mask, &m_water_scene, &m_water_fish})
		{
			if (*layer != nullptr)
			{
				SDL_DestroyTexture(*layer);
				*layer = nullptr;
			}
			*layer = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, m_world_target_w,
			                           m_world_target_h);
			if (*layer == nullptr)
			{
				log::warning("water surface off: target {}x{} failed: {}", m_world_target_w, m_world_target_h,
				             SDL_GetError());
				m_water_w = 0;
				m_water_h = 0;
				m_water_failed = true; // latched like the shader: no retry, and no log line, every frame
				return false;
			}
			// copied and read 1:1: nearest, and opaque so a copy replaces rather than blends
			SDL_SetTextureScaleMode(*layer, SDL_SCALEMODE_NEAREST);
			SDL_SetTextureBlendMode(*layer, SDL_BLENDMODE_NONE);
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_world_target_w, m_world_target_h);
#endif
		}
		m_water_w = m_world_target_w;
		m_water_h = m_world_target_h;
		return true;
	}

	bool sdl_renderer::begin_water_fish()
	{
		// only on the world layer, with nothing else open
		if (!water_available() || m_world_target == nullptr || m_custom_state_bound || m_water_mask_active
		    || m_water_fish_active || SDL_GetRenderTarget(m_renderer) != m_world_target)
		{
			return false;
		}
		if (!ensure_water_targets() || !SDL_SetRenderTarget(m_renderer, m_water_fish))
		{
			return false;
		}
		m_water_fish_active = true;
		// black: additive light onto nothing, so the pass adds exactly what the fish drew
		std::uint8_t held_r = 0;
		std::uint8_t held_g = 0;
		std::uint8_t held_b = 0;
		std::uint8_t held_a = 0;
		SDL_GetRenderDrawColor(m_renderer, &held_r, &held_g, &held_b, &held_a);
		SDL_SetRenderDrawColor(m_renderer, water_fish_clear_level, water_fish_clear_level, water_fish_clear_level,
		                       water_fish_clear_level);
		SDL_RenderClear(m_renderer);
		SDL_SetRenderDrawColor(m_renderer, held_r, held_g, held_b, held_a);
		return true;
	}

	void sdl_renderer::end_water_fish()
	{
		if (!m_water_fish_active)
		{
			return;
		}
		m_water_fish_active = false;
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("water fish: world target restore failed: {}", SDL_GetError());
		}
	}

	bool sdl_renderer::begin_water_mask()
	{
		// only on the world layer, with nothing else open
		if (!water_available() || m_world_target == nullptr || m_custom_state_bound || m_water_mask_active
		    || m_water_fish_active || SDL_GetRenderTarget(m_renderer) != m_world_target)
		{
			return false;
		}
		// the world target's own draw scale (each target keeps its own): a scaled world (the debug overview) takes the
		// whole-target pass, since the chunk box is in target pixels
		float world_scale_x = 1.0f;
		float world_scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &world_scale_x, &world_scale_y);
		if (!ensure_water_targets() || !SDL_SetRenderTarget(m_renderer, m_water_mask))
		{
			return false;
		}
		m_water_mask_active = true;
		m_water_box_any = false;
		m_water_world_unscaled = world_scale_x == 1.0f && world_scale_y == 1.0f;
		// dry land everywhere the caller draws no chunk: no water, the distance at its far bank end. The draw colour
		// is handed back as found, so no later draw inherits the clear's.
		std::uint8_t held_r = 0;
		std::uint8_t held_g = 0;
		std::uint8_t held_b = 0;
		std::uint8_t held_a = 0;
		SDL_GetRenderDrawColor(m_renderer, &held_r, &held_g, &held_b, &held_a);
		// alpha is the room to an edge, none on dry land
		SDL_SetRenderDrawColor(m_renderer, water_dry_level, water_dry_level, water_dry_level, water_dry_level);
		SDL_RenderClear(m_renderer);
		SDL_SetRenderDrawColor(m_renderer, held_r, held_g, held_b, held_a);
		return true;
	}

	void sdl_renderer::draw_water_chunk(const texture& chunk, int dest_x, int dest_y, int visible_width,
	                                    int visible_height)
	{
		if (!m_water_mask_active)
		{
			return;
		}
		// copied, not blended: the chunk's alpha is its room, and a blend would scale its other channels by it
		SDL_Texture* native = to_sdl(chunk).get_native();
		float width = 0.0f;
		float height = 0.0f;
		if (!SDL_GetTextureSize(native, &width, &height))
		{
			return;
		}
		SDL_SetTextureColorMod(native, channel_max, channel_max, channel_max);
		SDL_SetTextureAlphaMod(native, channel_max);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_NONE);
		width = std::min(width, static_cast<float>(visible_width));
		height = std::min(height, static_cast<float>(visible_height));
		const SDL_FRect source_rect{0.0f, 0.0f, width, height};
		SDL_FRect dest_rect{static_cast<float>(dest_x), static_cast<float>(dest_y), width, height};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		// the pass box grows by the chunk, rounded outward a pixel past any partial edge
		const int left = static_cast<int>(std::floor(dest_rect.x)) - water_box_margin_px;
		const int top = static_cast<int>(std::floor(dest_rect.y)) - water_box_margin_px;
		const int right = static_cast<int>(std::ceil(dest_rect.x + dest_rect.w)) + water_box_margin_px;
		const int bottom = static_cast<int>(std::ceil(dest_rect.y + dest_rect.h)) + water_box_margin_px;
		m_water_box_left = m_water_box_any ? std::min(m_water_box_left, left) : left;
		m_water_box_top = m_water_box_any ? std::min(m_water_box_top, top) : top;
		m_water_box_right = m_water_box_any ? std::max(m_water_box_right, right) : right;
		m_water_box_bottom = m_water_box_any ? std::max(m_water_box_bottom, bottom) : bottom;
		m_water_box_any = true;
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND);
	}

	void sdl_renderer::end_water(const water_pass& pass)
	{
		if (!m_water_mask_active)
		{
			return;
		}
		m_water_mask_active = false;
		// HB-0884: copy and pass cover the chunks' box only. The mask is dry outside it, where the pass hands back the
		// ground unchanged, and the world layer's alpha is already opaque there.
		const bool boxed = m_water_box_any && m_water_world_unscaled;
		SDL_FRect box{};
		if (boxed)
		{
			const int left = std::max(m_water_box_left, 0);
			const int top = std::max(m_water_box_top, 0);
			const int right = std::min(m_water_box_right, m_water_w);
			const int bottom = std::min(m_water_box_bottom, m_water_h);
			box = SDL_FRect{static_cast<float>(left), static_cast<float>(top), static_cast<float>(std::max(right - left, 0)),
			                static_cast<float>(std::max(bottom - top, 0))};
		}
		const SDL_FRect* const covered = boxed ? &box : nullptr;
		// the pass reads the ground through a copy: a draw cannot sample the target it writes
		if (!SDL_SetRenderTarget(m_renderer, m_water_scene))
		{
			log::warning("water surface: scene copy target failed: {}", SDL_GetError());
			static_cast<void>(SDL_SetRenderTarget(m_renderer, m_world_target));
			return;
		}
		COUNT_DRAW(m_world_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_world_target, covered, covered);
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("water surface: world target restore failed: {}", SDL_GetError());
			return;
		}
		if (m_water_state == nullptr)
		{
			if (m_water_shader == nullptr)
			{
				m_water_shader = create_fragment_shader(water_surface_blobs, water_shader_samplers,
				                                        depth_shader_uniform_buffers, "water surface");
			}
			if (m_linear_sampler == nullptr)
			{
				m_linear_sampler = create_clamped_sampler(true, "water surface");
			}
			if (m_water_shader == nullptr || m_linear_sampler == nullptr)
			{
				m_water_failed = true;
				return; // the copy left the world as it was: still water
			}
			m_water_state = create_render_state(m_water_shader, m_water_mask, "water surface", m_water_fish,
			                                    m_linear_sampler);
			if (m_water_state == nullptr)
			{
				log::warning("water surface off: its render state could not be built");
				m_water_failed = true;
				return;
			}
		}
		const std::array<float, water_uniform_floats> params{
			static_cast<float>(m_water_w), static_cast<float>(m_water_h), pass.origin_x, pass.origin_y,
			pass.time,                     pass.strength,                 pass.size,     pass.sparkle,
			pass.shimmer,                  pass.flow,                     pass.foam,     pass.reach,
			pass.suds,                     pass.softness,                 pass.room_cap, pass.edge_clearance,
			pass.fish_gain,                pass.rain,                     pass.rain_time, water_unused_uniform};
		if (!bind_render_state(m_water_state, params, "water surface"))
		{
			m_water_failed = true;
			return;
		}
		COUNT_DRAW(m_water_scene);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_water_scene, covered, covered); // the shader works from SV_Position
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
	}

	bool sdl_renderer::grass_available() const
	{
		// the depth stamp's capability: on SDL_GPU's D3D12 the custom draws vanish silently, so no grass at all
		return !m_grass_failed && depth_lit_available();
	}

	void sdl_renderer::world_layer_size(int& width, int& height) const
	{
		width = m_world_target_w;
		height = m_world_target_h;
	}

	bool sdl_renderer::ensure_grass_targets()
	{
		if (m_grass_ground != nullptr && m_grass_w == m_world_target_w && m_grass_h == m_world_target_h)
		{
			return true;
		}
		// the states bind the copy: dropped FIRST, so a failed create never leaves one holding a freed texture
		destroy_stamp_reader(m_grass_state);
		destroy_stamp_reader(m_grass_resolve_state);
		if (m_grass_ground != nullptr)
		{
			SDL_DestroyTexture(m_grass_ground);
			m_grass_ground = nullptr;
		}
		m_grass_w = 0;
		m_grass_h = 0;
		m_grass_ground = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
		                                   m_world_target_w, m_world_target_h);
		if (m_grass_ground == nullptr)
		{
			log::warning("grass off: target {}x{} failed: {}", m_world_target_w, m_world_target_h, SDL_GetError());
			m_grass_failed = true; // latched like the shader: no retry, and no log line, every frame
			return false;
		}
		// copied and read 1:1: nearest; the copy is opaque so it replaces rather than blends
		SDL_SetTextureScaleMode(m_grass_ground, SDL_SCALEMODE_NEAREST);
		SDL_SetTextureBlendMode(m_grass_ground, SDL_BLENDMODE_NONE);
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note_texture(m_world_target_w, m_world_target_h);
#endif
		m_grass_w = m_world_target_w;
		m_grass_h = m_world_target_h;
		return true;
	}

	sdl_grass* sdl_renderer::grass_gpu()
	{
		if (m_grass_gpu == nullptr)
		{
			SDL_GPUDevice* const device = gpu_device();
			if (device == nullptr)
			{
				return nullptr;
			}
			m_grass_gpu = std::make_unique<sdl_grass>(device);
		}
		return m_grass_gpu.get();
	}

	sdl_model* sdl_renderer::model_gpu()
	{
		if (m_model_failed)
		{
			return nullptr;
		}
		if (m_model_gpu == nullptr)
		{
			SDL_GPUDevice* const device = gpu_device();
			// a custom graphics pipeline needs Vulkan: SDL_GPU's D3D12 cannot build one (the depth light's finding)
			if (device == nullptr || get_backend_name().find(depth_lit_blocked_gpu_driver) != std::string_view::npos)
			{
				log::info("player models unavailable on backend '{}'", get_backend_name());
				m_model_failed = true;
				return nullptr;
			}
			m_model_gpu = std::make_unique<sdl_model>(device);
		}
		if (!m_model_gpu->ready())
		{
			m_model_failed = true;
			return nullptr;
		}
		return m_model_gpu.get();
	}

	bool sdl_renderer::models_available()
	{
		return model_gpu() != nullptr;
	}

	model_mesh_id sdl_renderer::upload_model_mesh(const model_gpu_mesh& mesh)
	{
		sdl_model* const models = model_gpu();
		return models != nullptr ? models->upload(mesh) : no_model_mesh;
	}

	bool sdl_renderer::ensure_model_pages(std::size_t count)
	{
		if (m_model_page_refused)
		{
			return m_model_pages.size() >= count; // latched: no retry and no warning until a release frees memory
		}
		while (m_model_pages.size() < count)
		{
			SDL_GPUTexture* page_gpu = nullptr;
			std::unique_ptr<sdl_texture> page = create_model_target(model_page_side, page_gpu);
			if (page == nullptr)
			{
				log::warning("player models: atlas page {} refused ({}); later pages wait for a release",
				             m_model_pages.size(), SDL_GetError());
				m_model_page_refused = true;
				return false;
			}
			m_model_pages.push_back(std::move(page));
			m_model_page_gpu.push_back(page_gpu);
			m_model_page_used.push_back(std::chrono::steady_clock::now());
		}
		return true;
	}

	std::unique_ptr<sdl_renderer::sdl_texture> sdl_renderer::create_model_target(int side, SDL_GPUTexture*& gpu)
	{
		// An SDL target texture, so SDL alone creates and releases its GPU texture (one owner, one release); the
		// GPU half draws into it borrowed. A body's draw is then an ordinary sprite draw from it: straight alpha
		// (the pre-pass straightens its multisampled rim), so the composite, the stamps and a corpse fade read it
		// as any sheet.
		gpu = nullptr;
		SDL_Texture* const page =
			SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, side, side);
		SDL_GPUTexture* const page_gpu =
			page != nullptr ? static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(
				                  SDL_GetTextureProperties(page), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr))
			                : nullptr;
		if (page_gpu == nullptr)
		{
			if (page != nullptr)
			{
				SDL_DestroyTexture(page);
			}
			return nullptr;
		}
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note_texture(side, side);
#endif
		SDL_SetTextureBlendMode(page, SDL_BLENDMODE_BLEND);
		// A cell lands ~1:1 on the output, but at the body's sub-pixel place and, under a stretched presentation,
		// minified on one axis: LINEAR (scale-ok: a GPU render resampled to its place, not art).
		SDL_SetTextureScaleMode(page, SDL_SCALEMODE_LINEAR);
		gpu = page_gpu;
		return std::make_unique<sdl_texture>(page, ui_smoothing::never);
	}

	bool sdl_renderer::render_model_doll(const model_draw& draw, int cell_side, model_cell& cell)
	{
		sdl_model* const models = model_gpu();
		if (models == nullptr || cell_side <= 0 || cell_side > model_page_side)
		{
			return false;
		}
		if (m_model_doll == nullptr || m_model_doll_side != cell_side)
		{
			// a new doll size (UI scale, window): the old target goes once the GPU is past it (SDL defers it)
			m_model_doll_gpu = nullptr;
			m_model_doll = create_model_target(cell_side, m_model_doll_gpu);
			m_model_doll_side = m_model_doll != nullptr ? cell_side : 0;
			if (m_model_doll == nullptr)
			{
				return false;
			}
		}
		return models->render_doll(draw, cell, m_model_doll_gpu, cell_side);
	}

	std::size_t sdl_renderer::render_model_cells(std::span<const model_draw> draws, std::span<model_cell> cells)
	{
		sdl_model* const models = model_gpu();
		if (models == nullptr)
		{
			return 0;
		}
		// the cell at the output's resolution (never below the world's own), whole texels, at most a page
		const int scaled = static_cast<int>(std::ceil(static_cast<float>(model_cell_width) * m_model_output_scale));
		m_model_cell_side = std::clamp(scaled, model_cell_width, model_page_side);
		const std::size_t per_page = sdl_model::cells_per_page(m_model_cell_side);
		const std::size_t wanted = std::min(draws.size(), cells.size());
		const std::size_t pages = std::max<std::size_t>(1, (wanted + per_page - 1) / per_page);
		// a page the GPU refuses leaves the draws past the last good one undrawn (their bodies stay sprites)
		static_cast<void>(ensure_model_pages(pages));
		const std::size_t usable = std::min(pages, m_model_page_gpu.size());
		const std::size_t drawn =
			models->render(draws, cells, std::span<SDL_GPUTexture* const>(m_model_page_gpu).first(usable),
			               m_model_cell_side);
		// each page a cell landed on was used now; a trailing page (never page 0) idle long enough is let go
		const auto now = std::chrono::steady_clock::now();
		const std::size_t pages_used = (drawn + per_page - 1) / per_page;
		for (std::size_t page = 0; page < pages_used && page < m_model_page_used.size(); ++page)
		{
			m_model_page_used[page] = now;
		}
		while (m_model_pages.size() > 1 && m_model_pages.size() > pages_used
		       && now - m_model_page_used.back() > model_page_idle_release)
		{
			m_model_pages.pop_back();
			m_model_page_gpu.pop_back();
			m_model_page_used.pop_back();
			m_model_page_refused = false; // memory came back: a later crowd may try again
		}
#ifdef DEF_CLAUDE_TESTING
		m_model_stats.pages = m_model_pages.size();
		m_model_stats.cells_per_page = per_page;
		m_model_stats.cell_side = m_model_cell_side;
		m_model_stats.texels_per_pixel = static_cast<float>(m_model_cell_side) / static_cast<float>(model_cell_width);
#endif
		return drawn;
	}

	const texture* sdl_renderer::model_atlas(std::size_t page) const
	{
		return page < m_model_pages.size() ? m_model_pages[page].get() : nullptr;
	}

#ifdef DEF_CLAUDE_TESTING
	bool sdl_renderer::save_model_showcase(std::span<const model_draw> draws, std::span<model_cell> cells,
	                                       const std::filesystem::path& output_path, std::size_t& drawn)
	{
		drawn = 0;
		std::vector<std::uint8_t> rgba;
		sdl_model* const models = model_gpu();
		if (models == nullptr || !models->render_showcase(draws, cells, m_model_cell_side, drawn, rgba))
		{
			return false;
		}
		std::error_code ec;
		std::filesystem::create_directories(output_path.parent_path(), ec);
		const std::string path = output_path.string();
		const int written = stbi_write_png(path.c_str(), model_page_side, model_page_side, rgba_bytes_per_pixel,
		                                   rgba.data(), model_page_side * rgba_bytes_per_pixel);
		if (written == 0)
		{
			log::error("model atlas write failed: {}", path);
			return false;
		}
		return true;
	}
#endif

	bool sdl_renderer::hold_grass_chunk(int chunk)
	{
		return m_grass_gpu != nullptr && m_grass_gpu->hold(chunk);
	}

	void sdl_renderer::upload_grass_chunk(int chunk, std::span<const grass_gpu_blade> blades)
	{
		if (sdl_grass* const compute = grass_gpu(); compute != nullptr)
		{
			compute->upload(chunk, blades);
		}
	}

	std::uint64_t sdl_renderer::grass_press_stamp() const
	{
		return m_grass_gpu != nullptr ? m_grass_gpu->press_stamp() : 0;
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_renderer::want_grass_press_map()
	{
		if (m_grass_gpu != nullptr)
		{
			m_grass_gpu->want_press_readback();
		}
	}

	std::span<const float> sdl_renderer::grass_press_map(std::uint64_t& serial)
	{
		serial = 0;
		return m_grass_gpu != nullptr ? m_grass_gpu->press_readback(serial) : std::span<const float>{};
	}
#endif

	void sdl_renderer::forget_grass_chunks()
	{
		if (m_grass_gpu != nullptr)
		{
			m_grass_gpu->forget();
		}
	}

	void sdl_renderer::release_grass()
	{
		// the states bind the ground copy and the compute layers: dropped first, rebuilt by the next draw
		destroy_stamp_reader(m_grass_state);
		destroy_stamp_reader(m_grass_resolve_state);
		m_grass_state_bound.fill(nullptr);
		m_grass_resolve_bound.fill(nullptr);
		if (m_grass_gpu != nullptr)
		{
			m_grass_gpu->release();
		}
		if (m_grass_ground != nullptr)
		{
			SDL_DestroyTexture(m_grass_ground);
			m_grass_ground = nullptr;
		}
		m_grass_w = 0;
		m_grass_h = 0;
		m_grass_ground_ready = false;
		release_grass_late_layer();
	}

	void sdl_renderer::release_grass_late_layer()
	{
		if (m_late_target == nullptr || m_late_active)
		{
			return; // none, or this frame's world is still drawing into it
		}
		SDL_DestroyTexture(m_late_target);
		m_late_target = nullptr;
		m_late_w = 0;
		m_late_h = 0;
	}

	SDL_GPURenderState* sdl_renderer::grass_state_for(bool high, std::span<SDL_GPUTexture* const> bound)
	{
		SDL_GPURenderState*& state = high ? m_grass_resolve_state : m_grass_state;
		auto& was_bound = high ? m_grass_resolve_bound : m_grass_state_bound;
		if (state != nullptr && std::ranges::equal(bound, std::span(was_bound).first(bound.size())))
		{
			return state;
		}
		destroy_stamp_reader(state);
		SDL_GPUShader*& shader = high ? m_grass_resolve_shader : m_grass_shader;
		const std::string_view what = high ? "grass resolve" : "grass blades";
		if (shader == nullptr)
		{
			shader = high ? create_fragment_shader(grass_resolve_blobs, grass_resolve_samplers,
			                                       depth_shader_uniform_buffers, what)
			              : create_fragment_shader(grass_blades_blobs, grass_shader_samplers,
			                                       depth_shader_uniform_buffers, what);
		}
		if (m_linear_sampler == nullptr)
		{
			m_linear_sampler = create_clamped_sampler(true, what);
		}
		if (shader == nullptr || !ensure_point_sampler(what) || m_linear_sampler == nullptr)
		{
			m_grass_failed = true;
			return nullptr;
		}
		// High's light layer (its second binding) is read LINEAR, everything else per texel
		constexpr std::size_t light_binding = 1;
		std::array<SDL_GPUTextureSamplerBinding, grass_resolve_bindings> bindings{};
		for (std::size_t i = 0; i < bound.size(); ++i)
		{
			bindings[i].texture = bound[i];
			bindings[i].sampler = high && i == light_binding ? m_linear_sampler : m_point_sampler;
		}
		state = create_render_state(shader, std::span(bindings).first(bound.size()), what);
		if (state == nullptr)
		{
			log::warning("grass off: its render state could not be built");
			m_grass_failed = true;
			return nullptr;
		}
		std::ranges::copy(bound, was_bound.begin());
		return state;
	}

	bool sdl_renderer::capture_grass_ground()
	{
		// only on the world layer, with nothing else open
		if (!grass_available() || m_world_target == nullptr || m_custom_state_bound || m_water_mask_active
		    || m_water_fish_active || SDL_GetRenderTarget(m_renderer) != m_world_target || !ensure_grass_targets())
		{
			return false;
		}
		// a draw cannot sample the target it writes: the blades read this copy
		if (!SDL_SetRenderTarget(m_renderer, m_grass_ground))
		{
			log::warning("grass: ground copy target failed: {}", SDL_GetError());
			static_cast<void>(SDL_SetRenderTarget(m_renderer, m_world_target));
			return false;
		}
		COUNT_DRAW(m_world_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_world_target, nullptr, nullptr);
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("grass: world target restore failed: {}", SDL_GetError());
			return false;
		}
		m_grass_ground_ready = true;
		return true;
	}

	namespace
	{
		// a texture's own GPU texture, or nullptr
		[[nodiscard]] SDL_GPUTexture* gpu_texture_of(SDL_Texture* texture)
		{
			if (texture == nullptr)
			{
				return nullptr;
			}
			return static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(SDL_GetTextureProperties(texture),
			                                                           SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
		}
	}

	float sdl_renderer::grass_press_window_rows(float press_front_px)
	{
		return press_front_px / static_cast<float>(grass_bake::tile_px) + 1.0f / channel_max_f;
	}

	std::array<float, sdl_renderer::bubble_uniform_floats> sdl_renderer::grass_bubble_uniforms() const
	{
		// the faint reveal: the blades draw after the art the bubble fades, so they show at its fade, never whole
		constexpr float faint = 0.0f;
		const bool live = bubble_available() && m_bubble.amount > 0.0f;
		return bubble_uniforms(live ? m_bubble.amount : 0.0f, faint);
	}

	SDL_GPUTexture* sdl_renderer::grass_mask_binding(SDL_GPUTexture* fallback) const
	{
		SDL_GPUTexture* const mask = gpu_texture_of(m_bubble_mask_texture);
		return mask != nullptr ? mask : fallback;
	}

	SDL_GPUTexture* sdl_renderer::grass_player_binding(SDL_GPUTexture* fallback) const
	{
		// bound whenever it exists, so a bubble fading in or out never rebuilds the grass state; body.z gates the reads
		SDL_GPUTexture* const mask = gpu_texture_of(m_player_mask.texture);
		return mask != nullptr ? mask : fallback;
	}

	float sdl_renderer::grass_player_flag() const
	{
		// the writer's gate (begin_player_mask) and the bubble lines' (grass_bubble_uniforms), so all three agree
		const bool live = m_player_mask_live && bubble_available() && m_bubble.amount > 0.0f
		                  && gpu_texture_of(m_player_mask.texture) != nullptr;
		return live ? grass_player_mask_on : grass_player_mask_off;
	}

	bool sdl_renderer::draw_grass(const grass_pass& pass)
	{
		// this frame's ground copy and depth stamp, on the world layer
		// the world layer, or the late layer open over it (the 3D bodies composite under the blades)
		const SDL_Texture* const drawing_on = SDL_GetRenderTarget(m_renderer);
		const bool on_world = drawing_on == m_world_target || (m_late_active && drawing_on == m_late_target);
		if (!m_grass_ground_ready || !grass_available() || m_custom_state_bound || m_depth.texture == nullptr
		    || !m_depth.valid || !on_world || m_grass_w != m_world_target_w
		    || m_grass_h != m_world_target_h || pass.runs.empty())
		{
			return false;
		}
		sdl_grass* const compute = grass_gpu();
		if (compute == nullptr || !compute->ready())
		{
			m_grass_failed = true;
			return false;
		}
		if (pass.quality == grass_quality::high)
		{
			// laid out at end_world_layer, once the composite's place is known; the world goes on in the late layer
			// (already open when the 3D bodies opened it: reopening would clear what it holds)
			if (!m_late_active && !begin_late_layer())
			{
				return false;
			}
			m_grass_high_pass = pass;
			m_grass_high_bubble = grass_bubble_uniforms(); // here, at the world layer's render scale
			m_grass_high_pending = true;
			return true;
		}
#ifdef DEF_CLAUDE_TESTING
		const auto start = std::chrono::steady_clock::now();
#endif
		sdl_grass::layout where{};
		where.quality = grass_quality::standard;
		where.width = m_world_target_w;
		where.height = m_world_target_h;
		where.target_width = m_world_target_w;
		where.target_height = m_world_target_h;
		// no stamp texture this frame: tested before the compute is submitted and the state built, so nothing runs for
		// a draw that cannot happen and the grass is never latched off
		SDL_GPUTexture* const stamp = gpu_texture_of(m_depth.texture);
		if (stamp == nullptr || !compute->run(pass, where))
		{
			return false;
		}
		// no player mask yet: the stamp stands in at its binding, and the body line says so
		const std::array<SDL_GPUTexture*, grass_shader_samplers - 1> bound{stamp, compute->front(),
			grass_mask_binding(stamp), grass_player_binding(stamp)};
		SDL_GPURenderState* const state = grass_state_for(false, bound);
		if (state == nullptr)
		{
			return false;
		}
		std::array<float, grass_uniform_floats> params{
			1.0f / static_cast<float>(m_world_target_w), 1.0f / static_cast<float>(m_world_target_h),
			static_cast<float>(pass.origin_y), static_cast<float>(grass_bake::tile_px),
			pass.view_tile_y, pass.depth_bias, channel_max_f, grass_tone_range,
			0.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 0.0f, 0.0f, grass_press_window_rows(pass.press_front_px),
			static_cast<float>(pass.origin_x), grass_intrusion_depth, grass_intrusion_noise_rate, grass_intrusion_share,
			pass.feet_cover_px, pass.bubble_row, grass_player_flag(), grass_unused_uniform};
		std::ranges::copy(grass_bubble_uniforms(), params.begin() + grass_header_floats);
		if (!bind_render_state(state, params, "grass blades"))
		{
			m_grass_failed = true;
			return false;
		}
		// the ground copy is the draw's own texture (t0); the shader reads it per texel and drops what it does not draw.
		// Premultiplied (HB-0743): a blade the bubble reveals shows at its fade, every other one whole as before
		SDL_SetTextureBlendMode(m_grass_ground, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
		COUNT_DRAW(m_grass_ground);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_grass_ground, nullptr, nullptr);
		SDL_SetGPURenderState(m_renderer, nullptr);
		SDL_SetTextureBlendMode(m_grass_ground, SDL_BLENDMODE_NONE);
		m_custom_state_bound = false;
#ifdef DEF_CLAUDE_TESTING
		note_grass_stats(*compute, where, start);
#endif
		return true;
	}

	bool sdl_renderer::begin_late_layer()
	{
		if (m_late_target == nullptr || m_late_w != m_world_target_w || m_late_h != m_world_target_h)
		{
			if (m_late_target != nullptr)
			{
				SDL_DestroyTexture(m_late_target);
				m_late_target = nullptr;
			}
			m_late_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
			                                  m_world_target_w, m_world_target_h);
			if (m_late_target == nullptr)
			{
				log::warning("grass High off: late layer {}x{} failed: {}", m_world_target_w, m_world_target_h,
				             SDL_GetError());
				m_late_w = 0;
				m_late_h = 0;
				return false;
			}
			m_late_w = m_world_target_w;
			m_late_h = m_world_target_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_world_target_w, m_world_target_h);
#endif
			// premultiplied: BLEND draws leave premultiplied colour and coverage, ADD draws colour alone
			SDL_SetTextureBlendMode(m_late_target, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
		}
		SDL_SetTextureScaleMode(m_late_target, static_cast<SDL_ScaleMode>(m_world_scale_mode));
		// the world target's draw scale carries over (the debug overview draws scaled)
		float scale_x = 1.0f;
		float scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &scale_x, &scale_y);
		if (!SDL_SetRenderTarget(m_renderer, m_late_target))
		{
			log::warning("set late layer failed: {}", SDL_GetError());
			static_cast<void>(SDL_SetRenderTarget(m_renderer, m_world_target));
			return false;
		}
		SDL_SetRenderScale(m_renderer, scale_x, scale_y);
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, transparent_level, transparent_level, transparent_level, transparent_level);
		SDL_RenderClear(m_renderer);
		m_late_active = true;
		m_late_dirty = false;
		return true;
	}

	void sdl_renderer::draw_grass_high(const SDL_FRect& world_rect, float offset_x, float offset_y)
	{
		sdl_grass* const compute = grass_gpu();
		if (compute == nullptr || m_world_view_w <= 0 || world_rect.w <= 0.0f || m_depth.texture == nullptr)
		{
			return;
		}
#ifdef DEF_CLAUDE_TESTING
		const auto start = std::chrono::steady_clock::now();
#endif
		// output px X shows target px (X - rect.x) / scale + offset, per axis (the widescreen stretch scales more across);
		// the layer starts on the whole px at the rect's corner
		const float scale_x = world_rect.w / static_cast<float>(m_world_view_w);
		const float scale_y = world_rect.h / static_cast<float>(m_world_view_h);
		const float left = std::floor(world_rect.x);
		const float top = std::floor(world_rect.y);
		sdl_grass::layout where{};
		where.quality = grass_quality::high;
		where.width = static_cast<int>(std::ceil(world_rect.x + world_rect.w) - left);
		where.height = static_cast<int>(std::ceil(world_rect.y + world_rect.h) - top);
		where.scale_x = scale_x;
		where.scale_y = scale_y;
		where.shift_x = offset_x - (world_rect.x - left) / scale_x;
		where.shift_y = offset_y - (world_rect.y - top) / scale_y;
		where.target_width = m_world_target_w;
		where.target_height = m_world_target_h;
		// as draw_grass: the stamp before the compute and the state
		SDL_GPUTexture* const stamp = gpu_texture_of(m_depth.texture);
		if (stamp == nullptr || !compute->run(m_grass_high_pass, where))
		{
			return;
		}
		// no light layer this frame: the world is unlit, so the blades are too (the stamp stands in at its binding)
		const bool lit = m_light_layer_drawn && m_light_target != nullptr;
		const std::array<SDL_GPUTexture*, grass_resolve_bindings> bound{
			stamp, lit ? gpu_texture_of(m_light_target) : stamp, compute->front(), compute->back(),
			grass_mask_binding(stamp), grass_player_binding(stamp)};
		SDL_GPURenderState* const state = grass_state_for(true, bound);
		if (state == nullptr)
		{
			return;
		}
		std::array<float, grass_uniform_floats> params{
			1.0f / static_cast<float>(m_world_target_w), 1.0f / static_cast<float>(m_world_target_h),
			static_cast<float>(m_grass_high_pass.origin_y), static_cast<float>(grass_bake::tile_px),
			m_grass_high_pass.view_tile_y, m_grass_high_pass.depth_bias, channel_max_f, grass_tone_range,
			1.0f / scale_x, where.shift_x, where.shift_y, lit ? grass_lit : grass_unlit,
			left, top, 1.0f / scale_y, grass_press_window_rows(m_grass_high_pass.press_front_px),
			static_cast<float>(m_grass_high_pass.origin_x), grass_intrusion_depth, grass_intrusion_noise_rate,
			grass_intrusion_share, m_grass_high_pass.feet_cover_px, m_grass_high_pass.bubble_row,
			grass_player_flag(), grass_unused_uniform};
		std::ranges::copy(m_grass_high_bubble, params.begin() + grass_header_floats);
		// in output px: the resolve reads its layers per output pixel
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_world_view_w, m_world_view_h, SDL_LOGICAL_PRESENTATION_DISABLED);
		if (bind_render_state(state, params, "grass resolve"))
		{
			const SDL_FRect layer{left, top, static_cast<float>(where.width), static_cast<float>(where.height)};
			SDL_SetTextureBlendMode(m_grass_ground, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
			COUNT_DRAW(m_grass_ground);
			note_layer_draw();
			SDL_RenderTexture(m_renderer, m_grass_ground, nullptr, &layer);
			SDL_SetGPURenderState(m_renderer, nullptr);
			m_custom_state_bound = false;
			SDL_FlushRenderer(m_renderer);
			SDL_SetTextureBlendMode(m_grass_ground, SDL_BLENDMODE_NONE);
		}
		else
		{
			m_grass_failed = true;
		}
		SDL_SetRenderLogicalPresentation(m_renderer, m_world_view_w, m_world_view_h,
		                                 static_cast<SDL_RendererLogicalPresentation>(m_world_presentation_mode));
#ifdef DEF_CLAUDE_TESTING
		note_grass_stats(*compute, where, start);
#endif
	}

	bool sdl_renderer::open_late_layer()
	{
		if (m_late_active)
		{
			return true;
		}
		if (m_world_target == nullptr || SDL_GetRenderTarget(m_renderer) != m_world_target)
		{
			return false;
		}
		return begin_late_layer();
	}

	bool sdl_renderer::begin_output_capture(std::size_t draw_index, float subject_row, bubble_reveal reveal,
	                                        bool walk_exempt, float shift_x, float shift_y)
	{
		// a held draw is drawn by the composite only, so everything it needs is checked before holding one
		if (m_output_capturing || m_model_composite_failed || m_world_target == nullptr
		    || SDL_GetRenderTarget(m_renderer) != m_world_target)
		{
			return false;
		}
		if (m_model_composite_shader == nullptr)
		{
			m_model_composite_shader = create_fragment_shader(model_composite_blobs, model_composite_samplers,
			                                                  depth_shader_uniform_buffers, "model composite");
			if (m_model_composite_shader == nullptr || !ensure_point_sampler("model composite"))
			{
				m_model_composite_failed = true;
				return false;
			}
		}
		// the footprint mask the bubble reads, and the stand-in for any input the frame lacks
		if (!ensure_bubble_mask_texture())
		{
			m_model_composite_failed = true;
			return false;
		}
		output_scope scope{};
		scope.draw_index = draw_index;
		scope.subject_row = subject_row;
		scope.walk_exempt = walk_exempt;
		scope.shift_x = shift_x;
		scope.shift_y = shift_y;
		m_output_nudge_x = 0.0f;
		m_output_nudge_y = 0.0f;
		// the live fade always (art the bubble fades lets the body through by it); the walk-behind's hidden part shows
		// only as begin_stamp_test lets it. At the world layer's render scale.
		const bool live = bubble_available() && m_bubble.amount > 0.0f;
		scope.walk_reveal = live && reveal != bubble_reveal::none;
		scope.bubble = bubble_uniforms(live ? m_bubble.amount : 0.0f,
		                               reveal == bubble_reveal::whole ? bubble_reveal_whole : 0.0f);
		m_output_scopes.push_back(scope);
		m_output_capturing = true;
		return true;
	}

	void sdl_renderer::nudge_output_capture(float dx, float dy)
	{
		m_output_nudge_x = dx;
		m_output_nudge_y = dy;
	}

	void sdl_renderer::end_output_capture()
	{
		m_output_capturing = false;
	}

	SDL_GPURenderState* sdl_renderer::model_order_state(SDL_GPUTexture* occluder)
	{
		if (m_model_order_state != nullptr && m_model_order_bound == occluder)
		{
			return m_model_order_state;
		}
		destroy_stamp_reader(m_model_order_state);
		if (m_model_order_shader == nullptr)
		{
			m_model_order_shader = create_fragment_shader(model_order_blobs, model_order_samplers,
			                                              depth_shader_uniform_buffers, "model order stamp");
		}
		if (m_model_order_shader == nullptr || !ensure_point_sampler("model order stamp"))
		{
			m_model_composite_failed = true;
			return nullptr;
		}
		const std::array<SDL_GPUTextureSamplerBinding, 1> bindings{SDL_GPUTextureSamplerBinding{occluder, m_point_sampler}};
		m_model_order_state = create_render_state(
			m_model_order_shader, std::span<const SDL_GPUTextureSamplerBinding>(bindings), "model order stamp");
		m_model_order_bound = m_model_order_state != nullptr ? occluder : nullptr;
		return m_model_order_state;
	}

	bool sdl_renderer::begin_order_stamp()
	{
		m_order_live = false;
		if (m_output_scopes.empty() || m_model_composite_failed || m_custom_state_bound || !ensure_bubble_mask_texture())
		{
			return false;
		}
		// the walk-behind input: the occluder stamp when this frame drew it, else the mask stands in (test off)
		m_order_occluder_valid = m_occluder.valid && m_occluder.width == m_world_target_w
		                         && m_occluder.height == m_world_target_h
		                         && gpu_texture_of(m_occluder.texture) != nullptr;
		SDL_GPUTexture* const occluder =
			m_order_occluder_valid ? gpu_texture_of(m_occluder.texture) : gpu_texture_of(m_bubble_mask_texture);
		// the composite and this pass's own state bind it: dropped before any recreate
		const std::array readers{&m_model_composite_state};
		if (!begin_stamp(m_order, readers, "model order stamp"))
		{
			return false;
		}
		if (!m_order.valid || model_order_state(occluder) == nullptr)
		{
			end_stamp(m_order, "model order stamp");
			return false;
		}
		set_order_subject(false, 0.0f);
		m_order_live = m_custom_state_bound;
		if (!m_order_live)
		{
			end_stamp(m_order, "model order stamp");
		}
		return m_order_live;
	}

	void sdl_renderer::set_order_subject(bool walk_tested, float subject_row)
	{
		if (m_model_order_state == nullptr || !m_order.active)
		{
			return;
		}
		const float tested = walk_tested && m_order_occluder_valid ? shader_flag_on : shader_flag_off;
		const std::array<float, model_order_uniform_floats> params{
			1.0f / static_cast<float>(std::max(m_occluder.width, 1)), 1.0f / static_cast<float>(std::max(m_occluder.height, 1)),
			subject_row, walk_behind_coverage_cut, tested, shader_flag_off, shader_flag_off, shader_flag_off};
		if (!bind_render_state(m_model_order_state, params, "model order stamp"))
		{
			m_model_composite_failed = true;
		}
	}

	void sdl_renderer::end_order_stamp()
	{
		if (!m_order.active)
		{
			return;
		}
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_custom_state_bound = false;
		end_stamp(m_order, "model order stamp");
	}

	bool sdl_renderer::capture_output_draw(SDL_Texture* native, const SDL_FRect& source, const SDL_FRect& dest)
	{
		if (!m_output_capturing || m_output_scopes.empty())
		{
			return false;
		}
		// world-target px: the draw scale of the world target carries over (the debug overview draws scaled)
		float scale_x = 1.0f;
		float scale_y = 1.0f;
		SDL_GetRenderScale(m_renderer, &scale_x, &scale_y);
		output_draw held{};
		// a sprite draw (hair, gear) lands at the body's unrounded place; an atlas cell is drawn there already
		const output_scope& scope = m_output_scopes.back();
		const bool from_page = std::ranges::any_of(m_model_pages, [native](const std::unique_ptr<sdl_texture>& page)
		                                           { return page->get_native() == native; });
		const float shift_x = from_page ? 0.0f : scope.shift_x + m_output_nudge_x;
		const float shift_y = from_page ? 0.0f : scope.shift_y + m_output_nudge_y;
		held.texture = native;
		held.source = {source.x, source.y, source.w, source.h};
		held.dest = {(dest.x + shift_x) * scale_x, (dest.y + shift_y) * scale_y, dest.w * scale_x, dest.h * scale_y};
		Uint8 red = channel_max;
		Uint8 green = channel_max;
		Uint8 blue = channel_max;
		Uint8 alpha = channel_max;
		SDL_GetTextureColorMod(native, &red, &green, &blue);
		SDL_GetTextureAlphaMod(native, &alpha);
		held.mod = {red, green, blue, alpha};
		SDL_BlendMode blend = SDL_BLENDMODE_BLEND;
		SDL_GetTextureBlendMode(native, &blend);
		held.blend = static_cast<std::uint32_t>(blend);
		if (SDL_RenderClipEnabled(m_renderer))
		{
			// the ripple's bands (spells.md 4.80) clip each pass of the body
			SDL_Rect clip{};
			SDL_GetRenderClipRect(m_renderer, &clip);
			held.clipped = true;
			held.clip = {static_cast<int>(std::lround(static_cast<float>(clip.x) * scale_x)),
			             static_cast<int>(std::lround(static_cast<float>(clip.y) * scale_y)),
			             static_cast<int>(std::lround(static_cast<float>(clip.w) * scale_x)),
			             static_cast<int>(std::lround(static_cast<float>(clip.h) * scale_y))};
		}
		held.scope = m_output_scopes.size() - 1;
		m_output_draws.push_back(held);
		return true;
	}

	float sdl_renderer::overexpose_lane_for(std::uint32_t blend)
	{
		switch (static_cast<SDL_BlendMode>(blend))
		{
		case SDL_BLENDMODE_BLEND:
			return overexpose_lane_straight;
		case SDL_BLENDMODE_BLEND_PREMULTIPLIED:
			return overexpose_lane_premultiplied;
		default:
			return overexpose_lane_none; // an additive, modulating or custom draw lands on a world that holds it
		}
	}

	SDL_GPURenderState* sdl_renderer::model_composite_state(std::span<SDL_GPUTexture* const> bound)
	{
		if (m_model_composite_state != nullptr && std::ranges::equal(bound, m_model_composite_bound))
		{
			return m_model_composite_state;
		}
		destroy_stamp_reader(m_model_composite_state);
		if (m_linear_sampler == nullptr)
		{
			m_linear_sampler = create_clamped_sampler(true, "model composite");
		}
		if (m_model_composite_shader == nullptr || m_linear_sampler == nullptr || !ensure_point_sampler("model composite"))
		{
			m_model_composite_failed = true;
			return nullptr;
		}
		// the light layer (the third of ours) and the over-expose layer (the fifth) are read LINEAR, as High's blades
		// read the light (scale-ok: soft light fields at world resolution, never art); the stamps and mask per texel
		constexpr std::size_t light_binding = 2;
		constexpr std::size_t overexpose_binding = 4;
		std::array<SDL_GPUTextureSamplerBinding, model_composite_bindings> bindings{};
		for (std::size_t index = 0; index < bound.size() && index < bindings.size(); ++index)
		{
			bindings[index].texture = bound[index];
			const bool smooth = index == light_binding || index == overexpose_binding;
			bindings[index].sampler = smooth ? m_linear_sampler : m_point_sampler;
		}
		m_model_composite_state = create_render_state(
			m_model_composite_shader, std::span<const SDL_GPUTextureSamplerBinding>(bindings), "model composite");
		if (m_model_composite_state == nullptr)
		{
			log::warning("3D bodies at output resolution off: the composite's render state could not be built");
			m_model_composite_failed = true;
			return nullptr;
		}
		std::ranges::copy(bound, m_model_composite_bound.begin());
		return m_model_composite_state;
	}

	void sdl_renderer::composite_output_draws(const SDL_FRect& world_rect, float offset_x, float offset_y)
	{
#ifdef DEF_CLAUDE_TESTING
		m_model_stats.composited_draws = 0;
		m_model_stats.capture_scopes = m_output_scopes.size();
#endif
		if (m_output_draws.empty())
		{
			return;
		}
		// unbound inputs: the bubble mask stands in at the binding, and the modes say so
		SDL_GPUTexture* const stand_in = gpu_texture_of(m_bubble_mask_texture);
		const bool order_valid = m_order_live && m_order.valid && gpu_texture_of(m_order.texture) != nullptr;
		const bool occluder_valid = m_occluder.valid && m_occluder.width == m_world_target_w
		                            && m_occluder.height == m_world_target_h
		                            && gpu_texture_of(m_occluder.texture) != nullptr;
		const bool lit = m_light_layer_drawn && gpu_texture_of(m_light_target) != nullptr;
		const bool overexposed = m_overexpose_under_bodies && gpu_texture_of(m_overexpose_target) != nullptr;
		const std::array<SDL_GPUTexture*, model_composite_bindings> bound{
			order_valid ? gpu_texture_of(m_order.texture) : stand_in,
			occluder_valid ? gpu_texture_of(m_occluder.texture) : stand_in,
			lit ? gpu_texture_of(m_light_target) : stand_in, stand_in,
			overexposed ? gpu_texture_of(m_overexpose_target) : stand_in};
		// another render state still bound (never expected here: the world's passes are over) is let go, so the
		// held draws are still cut and lit, never flashed plain; only a state that cannot be built latches the
		// composite off
		if (m_custom_state_bound)
		{
			SDL_SetGPURenderState(m_renderer, nullptr);
			m_custom_state_bound = false;
		}
		SDL_GPURenderState* const state = stand_in != nullptr ? model_composite_state(bound) : nullptr;
		// output px X shows world-target px (X - rect.x) / scale + offset (draw_grass_high's map), per axis
		const float scale_x = world_rect.w / static_cast<float>(m_world_view_w);
		const float scale_y = world_rect.h / static_cast<float>(m_world_view_h);
		std::array<float, model_composite_uniform_floats> params{
			1.0f / scale_x, 1.0f / scale_y, offset_x - world_rect.x / scale_x, offset_y - world_rect.y / scale_y,
			1.0f / static_cast<float>(m_world_target_w), 1.0f / static_cast<float>(m_world_target_h), 0.0f,
			walk_behind_coverage_cut,
			0.0f, lit ? shader_flag_on : shader_flag_off, shader_flag_off, shader_flag_off,
			shader_flag_off, order_valid ? shader_flag_on : shader_flag_off, shader_flag_off, shader_flag_off};
		constexpr std::size_t row_lane = 6;
		constexpr std::size_t index_lane = 8;
		constexpr std::size_t walk_lane = 10;
		constexpr std::size_t reveal_lane = 12;
		constexpr std::size_t overexpose_lane = 14;
		// a composite that cannot run draws the held draws plain this frame (uncut, unlit) rather than lose them;
		// the failure is latched, so the next frames draw the bodies in the sprite pass as before
		bool shaded = state != nullptr;
		std::size_t bound_scope = m_output_scopes.size(); // none yet
		float bound_overexpose = overexpose_lane_none;
		for (const output_draw& held : m_output_draws)
		{
			const float overexpose = overexposed ? overexpose_lane_for(held.blend) : overexpose_lane_none;
			if (shaded && (held.scope != bound_scope || overexpose != bound_overexpose))
			{
				params[overexpose_lane] = overexpose;
				bound_overexpose = overexpose;
				const output_scope& scope = m_output_scopes[held.scope];
				params[row_lane] = scope.subject_row;
				params[index_lane] = static_cast<float>(std::min(scope.draw_index, order_stamp_max_index));
				params[walk_lane] = occluder_valid && !scope.walk_exempt ? shader_flag_on : shader_flag_off;
				params[reveal_lane] = scope.walk_reveal ? shader_flag_on : shader_flag_off;
				std::ranges::copy(scope.bubble, params.begin() + model_composite_header_floats);
				if (!bind_render_state(state, params, "model composite"))
				{
					m_model_composite_failed = true;
					shaded = false;
					SDL_SetGPURenderState(m_renderer, nullptr);
					m_custom_state_bound = false;
				}
				bound_scope = held.scope;
			}
			// the draw as the sprite pass would have made it, in the world presentation (world-target px less the
			// scroll offset), so SDL lands it on the output at the composite's own scale
			SDL_SetTextureColorMod(held.texture, held.mod[0], held.mod[1], held.mod[2]);
			SDL_SetTextureAlphaMod(held.texture, held.mod[3]);
			SDL_SetTextureBlendMode(held.texture, static_cast<SDL_BlendMode>(held.blend));
			if (held.clipped)
			{
				const SDL_Rect clip{static_cast<int>(std::lround(static_cast<float>(held.clip[0]) - offset_x)),
				                    static_cast<int>(std::lround(static_cast<float>(held.clip[1]) - offset_y)),
				                    held.clip[2], held.clip[3]};
				SDL_SetRenderClipRect(m_renderer, &clip);
			}
			const SDL_FRect source{held.source[0], held.source[1], held.source[2], held.source[3]};
			const SDL_FRect dest{held.dest[0] - offset_x, held.dest[1] - offset_y, held.dest[2], held.dest[3]};
			COUNT_DRAW(held.texture);
			SDL_RenderTexture(m_renderer, held.texture, &source, &dest);
			if (held.clipped)
			{
				SDL_SetRenderClipRect(m_renderer, nullptr);
			}
			SDL_SetTextureBlendMode(held.texture, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
#ifdef DEF_CLAUDE_TESTING
			++m_model_stats.composited_draws;
#endif
		}
		if (shaded)
		{
			SDL_SetGPURenderState(m_renderer, nullptr);
			m_custom_state_bound = false;
		}
		else if (state == nullptr)
		{
			m_model_composite_failed = true;
		}
	}

	void sdl_renderer::composite_late_layer(const SDL_FRect& shown, const SDL_FRect& dest)
	{
		// premultiplied over the world and its blades, through the world's own anti-aliasing when it is shaded
		const bool shaded = m_world_aa_shaded && m_late_aa_state != nullptr && !m_custom_state_bound
		                    && SDL_SetGPURenderState(m_renderer, m_late_aa_state);
		COUNT_DRAW(m_late_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_late_target, &shown, &dest);
		if (shaded)
		{
			SDL_SetGPURenderState(m_renderer, nullptr);
		}
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_renderer::note_grass_stats(const sdl_grass& compute, const sdl_grass::layout& where,
	                                    std::chrono::steady_clock::time_point start)
	{
		const sdl_grass::stats& gpu = compute.last_stats();
		m_grass_stats.resident_chunks = gpu.resident_chunks;
		m_grass_stats.pool_blades = gpu.pool_blades;
		m_grass_stats.pool_used = gpu.pool_used;
		m_grass_stats.upload_bytes = gpu.upload_bytes;
		m_grass_stats.layer_width = where.width;
		m_grass_stats.layer_height = where.height;
		m_grass_stats.record_ms =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	}
#endif

	bool sdl_renderer::ensure_aa_states()
	{
		if (m_aa_failed || !depth_lit_available())
		{
			return false; // no custom fragment shader on this backend: SDL's own filters stand in
		}
		// HB-0745: the late layer's composite (High grass), tried once; without it that layer takes the world's filter
		if (!m_late_aa_tried)
		{
			m_late_aa_tried = true;
			m_aa_premultiplied_shader = create_fragment_shader(aa_premultiplied_blobs, aa_shader_samplers,
			                                                   depth_shader_uniform_buffers, "late layer anti-aliasing");
			if (m_aa_premultiplied_shader != nullptr)
			{
				m_late_aa_state = create_render_state(m_aa_premultiplied_shader, nullptr, "late layer anti-aliasing");
			}
		}
		if (m_world_aa_state != nullptr && m_ui_aa_state != nullptr && m_ui_pair_state != nullptr &&
		    m_circle_aa_state != nullptr)
		{
			return true;
		}
		if (m_aa_shader == nullptr)
		{
			m_aa_shader = create_fragment_shader(aa_sample_blobs, aa_shader_samplers, depth_shader_uniform_buffers,
			                                     "anti-aliasing");
		}
		if (m_aa_ui_shader == nullptr)
		{
			m_aa_ui_shader = create_fragment_shader(aa_ui_blobs, aa_shader_samplers, depth_shader_uniform_buffers,
			                                        "UI anti-aliasing");
		}
		if (m_aa_pair_shader == nullptr)
		{
			m_aa_pair_shader = create_fragment_shader(aa_pair_blobs, aa_shader_samplers, depth_shader_uniform_buffers,
			                                          "UI anti-aliasing pair");
		}
		if (m_aa_circle_shader == nullptr)
		{
			m_aa_circle_shader = create_fragment_shader(aa_circle_blobs, aa_shader_samplers,
			                                            depth_shader_uniform_buffers, "anti-aliased circle");
		}
		if (m_aa_shader != nullptr && m_aa_ui_shader != nullptr && m_aa_pair_shader != nullptr &&
		    m_aa_circle_shader != nullptr)
		{
			m_world_aa_state = create_render_state(m_aa_shader, nullptr, "world anti-aliasing");
			m_ui_aa_state = create_render_state(m_aa_ui_shader, nullptr, "UI anti-aliasing");
			m_ui_pair_state = create_render_state(m_aa_pair_shader, nullptr, "UI anti-aliasing pair");
			m_circle_aa_state = create_render_state(m_aa_circle_shader, nullptr, "anti-aliased circle");
		}
		if (m_world_aa_state == nullptr || m_ui_aa_state == nullptr || m_ui_pair_state == nullptr ||
		    m_circle_aa_state == nullptr)
		{
			// once: the latch stops every later apply asking again
			log::warning("anti-aliasing shader off: its shader or render states could not be built");
			m_aa_failed = true;
			return false;
		}
		return true;
	}

	void sdl_renderer::update_aa_uniforms()
	{
		if (m_world_aa_state == nullptr || m_ui_aa_state == nullptr || m_ui_pair_state == nullptr ||
		    m_circle_aa_state == nullptr)
		{
			return;
		}
		// world: the band runs from PIXELART's one output px (0%) to one whole texel (100%, plain bilinear)
		const float world = static_cast<float>(m_world_aa) / aa_percent_per_unit;
		// UI: a seam of up to one output px, never wider - a clean seam, not a blur - and the pairs' xBR share
		const float ui = static_cast<float>(m_ui_aa) / aa_percent_per_unit;
		const std::array<float, aa_uniform_floats> world_band{world_aa_base_band * (1.0f - world), world, 0.0f, 0.0f};
		const std::array<float, aa_uniform_floats> ui_band{ui * ui_aa_full_band, 0.0f, 0.0f, 0.0f};
		const std::array<float, aa_uniform_floats> pair_band{0.0f, 0.0f, ui, 0.0f};
		const std::array<float, aa_uniform_floats> circle_band{circle_content_band, 0.0f, 0.0f, 0.0f};
		const std::array uploads{std::pair{m_world_aa_state, &world_band}, std::pair{m_ui_aa_state, &ui_band},
		                         std::pair{m_ui_pair_state, &pair_band}, std::pair{m_circle_aa_state, &circle_band},
		                         std::pair{m_late_aa_state, &world_band}};
		for (const auto& [state, band] : uploads)
		{
			if (state == nullptr)
			{
				continue; // the late layer's is optional
			}
			if (!SDL_SetGPURenderStateFragmentUniforms(state, depth_uniform_slot, band->data(),
			                                           static_cast<std::uint32_t>(sizeof(*band))))
			{
				log::warning("anti-aliasing uniforms failed: {}", SDL_GetError());
			}
		}
	}

	bool sdl_renderer::ui_pairs_wanted() const
	{
		return m_ui_aa > aa_strength_off && m_ui_pair_state != nullptr;
	}

	bool sdl_renderer::begin_ui_aa(const sdl_texture& source)
	{
		SDL_GPURenderState* const state = source.smoothing() == ui_smoothing::paired    ? m_ui_pair_state
		                                  : source.smoothing() == ui_smoothing::allowed ? m_ui_aa_state
		                                                                                : nullptr;
		if (m_ui_aa == aa_strength_off || state == nullptr || m_custom_state_bound)
		{
			return false;
		}
		// the window, or the output-sized circle capture: a draw into the world layer or a scratch target is not UI
		SDL_Texture* const target = SDL_GetRenderTarget(m_renderer);
		if (target != nullptr && !(m_circle_active && m_circle_compose_output && target == m_circle_compose))
		{
			return false;
		}
		// plain alpha blends only: an additive glow or a premultiplied screen overlay keeps SDL's own sampling
		SDL_BlendMode mode = SDL_BLENDMODE_NONE;
		if (!SDL_GetTextureBlendMode(source.get_native(), &mode) || mode != SDL_BLENDMODE_BLEND)
		{
			return false;
		}
		return SDL_SetGPURenderState(m_renderer, state);
	}

	void sdl_renderer::end_ui_aa(bool bound)
	{
		if (bound)
		{
			SDL_SetGPURenderState(m_renderer, nullptr);
		}
	}

	void sdl_renderer::composite_circle_rim(const SDL_FRect& region)
	{
		// the region's capture pixels, snapped edge by edge, land back on the same output pixels 1:1
		const float sx = m_circle_compose_scale_x;
		const float sy = m_circle_compose_scale_y;
		const float px0 = std::round(region.x * sx);
		const float py0 = std::round(region.y * sy);
		const float px1 = std::round((region.x + region.w) * sx);
		const float py1 = std::round((region.y + region.h) * sy);
		const SDL_FRect source{px0, py0, px1 - px0, py1 - py0};
		const SDL_FRect dest{px0 / sx, py0 / sy, (px1 - px0) / sx, (py1 - py0) / sy};
		// the vertex colour carries the quad's local 0..1 position for the shader's disc; it is not a tint
		const float u0 = px0 / static_cast<float>(m_circle_compose_w);
		const float v0 = py0 / static_cast<float>(m_circle_compose_h);
		const float u1 = px1 / static_cast<float>(m_circle_compose_w);
		const float v1 = py1 / static_cast<float>(m_circle_compose_h);
		const float right = dest.x + dest.w;
		const float bottom = dest.y + dest.h;
		const std::array<SDL_Vertex, quad_corner_count> corners{{
			{{dest.x, dest.y}, {0.0f, 0.0f, 1.0f, 1.0f}, {u0, v0}},
			{{right, dest.y}, {1.0f, 0.0f, 1.0f, 1.0f}, {u1, v0}},
			{{right, bottom}, {1.0f, 1.0f, 1.0f, 1.0f}, {u1, v1}},
			{{dest.x, bottom}, {0.0f, 1.0f, 1.0f, 1.0f}, {u0, v1}},
		}};
		if (!SDL_SetGPURenderState(m_renderer, m_circle_aa_state))
		{
			COUNT_DRAW(m_circle_compose);
			note_layer_draw();
			SDL_RenderTexture(m_renderer, m_circle_compose, &source, &dest); // square, but nothing lost
			return;
		}
		COUNT_DRAW(m_circle_compose);
		note_layer_draw();
		SDL_RenderGeometry(m_renderer, m_circle_compose, corners.data(), static_cast<int>(corners.size()),
		                   quad_indices.data(), quad_index_count);
		SDL_SetGPURenderState(m_renderer, nullptr);
	}

	void sdl_renderer::begin_draw_bounds()
	{
		m_bounds_open = true;
		m_bounds_any = false;
	}

	bool sdl_renderer::end_draw_bounds(rect& bounds)
	{
		m_bounds_open = false;
		if (!m_bounds_any)
		{
			return false;
		}
		// outward to whole pixels: a rect a fraction too large is harmless, one too small loses the outermost pixel
		const int left = static_cast<int>(std::floor(m_bounds_left));
		const int top = static_cast<int>(std::floor(m_bounds_top));
		bounds = rect{left, top, static_cast<int>(std::ceil(m_bounds_right)) - left,
		              static_cast<int>(std::ceil(m_bounds_bottom)) - top};
		return true;
	}

	void sdl_renderer::note_layer_draw()
	{
		if (!m_late_active && !m_overexpose_active)
		{
			return;
		}
		SDL_Texture* const drawn_on = SDL_GetRenderTarget(m_renderer);
		if (drawn_on == nullptr)
		{
			return;
		}
		if (drawn_on == m_late_target)
		{
			m_late_dirty = true;
		}
		else if (drawn_on == m_overexpose_target)
		{
			m_overexpose_dirty = true;
		}
	}

	void sdl_renderer::note_draw_bounds(float x, float y, float width, float height)
	{
		if (!m_bounds_open || width <= 0.0f || height <= 0.0f)
		{
			return;
		}
		if (!m_bounds_any)
		{
			m_bounds_any = true;
			m_bounds_left = x;
			m_bounds_top = y;
			m_bounds_right = x + width;
			m_bounds_bottom = y + height;
			return;
		}
		m_bounds_left = std::min(m_bounds_left, x);
		m_bounds_top = std::min(m_bounds_top, y);
		m_bounds_right = std::max(m_bounds_right, x + width);
		m_bounds_bottom = std::max(m_bounds_bottom, y + height);
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_renderer::debug_blit_depth()
	{
		if (m_depth.texture == nullptr)
		{
			return;
		}
		// alpha-blended, so the unstamped ground stays visible under the footprints
		SDL_SetTextureBlendMode(m_depth.texture, SDL_BLENDMODE_BLEND);
		COUNT_DRAW(m_depth.texture);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_depth.texture, nullptr, nullptr);
	}

	bool sdl_renderer::debug_read_occluder(int x, int y, color& out)
	{
		if (m_occluder.texture == nullptr || !m_occluder.valid || m_occluder.active || x < 0 || y < 0
		    || x >= m_occluder.width || y >= m_occluder.height)
		{
			return false;
		}
		// a readback stalls the GPU: a probe-only path, run between frames
		SDL_Texture* const restore_to = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_occluder.texture))
		{
			return false;
		}
		const SDL_Rect pixel{x, y, 1, 1};
		SDL_Surface* const read = SDL_RenderReadPixels(m_renderer, &pixel);
		SDL_SetRenderTarget(m_renderer, restore_to);
		if (read == nullptr)
		{
			log::warning("occluder readback failed: {}", SDL_GetError());
			return false;
		}
		const bool got = SDL_ReadSurfacePixel(read, 0, 0, &out.r, &out.g, &out.b, &out.a);
		SDL_DestroySurface(read);
		return got;
	}
#endif

	void sdl_renderer::begin_shadow_mask()
	{
		// a mask over nothing is meaningless, and end_shadow_mask composites onto the light target
		if (!m_light_layer_active)
		{
			return;
		}
		if (m_shadow_mask_target == nullptr || m_shadow_mask_w != m_light_target_w ||
		    m_shadow_mask_h != m_light_target_h)
		{
			if (m_shadow_mask_target != nullptr)
			{
				SDL_DestroyTexture(m_shadow_mask_target);
				m_shadow_mask_target = nullptr;
			}
			m_shadow_mask_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
			                                         SDL_TEXTUREACCESS_TARGET, m_light_target_w,
			                                         m_light_target_h);
			if (m_shadow_mask_target == nullptr)
			{
				log::error("shadow mask target {}x{} failed: {}", m_light_target_w, m_light_target_h,
				           SDL_GetError());
				return; // non-fatal: m_shadow_mask_active stays false, so the scene simply casts no shadows
			}
			m_shadow_mask_w = m_light_target_w;
			m_shadow_mask_h = m_light_target_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_light_target_w, m_light_target_h);
#endif
			SDL_SetTextureScaleMode(m_shadow_mask_target, SDL_SCALEMODE_NEAREST); // composited 1:1
		}
		// composite back onto the opening target: the light layer (sky) or a lamp's merge scratch
		m_shadow_mask_return = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_shadow_mask_target))
		{
			log::warning("set shadow mask target failed: {}", SDL_GetError());
			return;
		}
		// WHITE = nothing blocked: the identity of the MULTIPLY composite
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, light_layer_opaque, light_layer_opaque, light_layer_opaque,
		                       light_layer_opaque);
		SDL_RenderClear(m_renderer);
		m_shadow_mask_active = true;
	}

	void sdl_renderer::end_shadow_mask()
	{
		// composite only a buffer this frame's begin actually redirected into and cleared
		if (!m_shadow_mask_active)
		{
			return;
		}
		m_shadow_mask_active = false;
		if (!SDL_SetRenderTarget(m_renderer, m_shadow_mask_return))
		{
			log::warning("restore shadow mask return target failed: {}", SDL_GetError());
			return;
		}
		SDL_SetTextureBlendMode(m_shadow_mask_target, SDL_BLENDMODE_MUL);
		COUNT_DRAW(m_shadow_mask_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_shadow_mask_target, nullptr, nullptr);
	}

	void sdl_renderer::begin_light_merge()
	{
		// meaningless without an active light layer
		if (!m_light_layer_active)
		{
			return;
		}
		if (m_light_merge_target == nullptr || m_light_merge_w != m_light_target_w ||
		    m_light_merge_h != m_light_target_h)
		{
			if (m_light_merge_target != nullptr)
			{
				SDL_DestroyTexture(m_light_merge_target);
				m_light_merge_target = nullptr;
			}
			m_light_merge_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
			                                         SDL_TEXTUREACCESS_TARGET, m_light_target_w,
			                                         m_light_target_h);
			if (m_light_merge_target == nullptr)
			{
				log::error("light merge target {}x{} failed: {}", m_light_target_w, m_light_target_h,
				           SDL_GetError());
				// degraded, not corrupt: the pool and its shadows then land on the light layer directly
				return;
			}
			m_light_merge_w = m_light_target_w;
			m_light_merge_h = m_light_target_h;
#ifdef DEF_CLAUDE_TESTING
			frame_timing::get().note_texture(m_light_target_w, m_light_target_h);
#endif
			SDL_SetTextureScaleMode(m_light_merge_target, SDL_SCALEMODE_NEAREST); // composited 1:1
		}
		if (!SDL_SetRenderTarget(m_renderer, m_light_merge_target))
		{
			log::warning("set light merge target failed: {}", SDL_GetError());
			return;
		}
		// black and opaque: the mask then multiplies this pool alone, and the ADD back carries RGB 1:1
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, light_layer_dark_level, light_layer_dark_level,
		                       light_layer_dark_level, light_layer_opaque);
		SDL_RenderClear(m_renderer);
		m_light_merge_active = true;
	}

	void sdl_renderer::end_light_merge()
	{
		if (!m_light_merge_active)
		{
			return;
		}
		m_light_merge_active = false;
		if (!SDL_SetRenderTarget(m_renderer, m_light_target))
		{
			log::warning("restore light target failed: {}", SDL_GetError());
			return;
		}
		// one additive blit of the masked pool onto the light layer
		SDL_SetTextureBlendMode(m_light_merge_target, SDL_BLENDMODE_ADD);
		COUNT_DRAW(m_light_merge_target);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_light_merge_target, nullptr, nullptr);
	}

	std::unique_ptr<texture> sdl_renderer::create_texture(const std::uint8_t* rgba_pixels, int width, int height,
	                                                      bool smooth, ui_smoothing smoothing)
	{
		SDL_Texture* native = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
		                                        SDL_TEXTUREACCESS_STATIC, width, height);
		if (native == nullptr)
		{
			throw std::runtime_error(std::format("SDL_CreateTexture {}x{} failed: {}", width, height, SDL_GetError()));
		}
		if (!SDL_UpdateTexture(native, nullptr, rgba_pixels, width * rgba_bytes_per_pixel))
		{
			SDL_DestroyTexture(native);
			throw std::runtime_error(std::format("SDL_UpdateTexture failed: {}", SDL_GetError()));
		}
#ifdef DEF_CLAUDE_TESTING
		frame_timing::get().note_texture(width, height);
#endif
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND);
		// scale-ok: `smooth` is asked for only by procedural gradients (glows, light maps), a rotated blit whose size is
		// already exact, and the fallback atlas of an HD sheet; UI art draws through the sharp pre-resample path
		SDL_SetTextureScaleMode(native, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
		return std::make_unique<sdl_texture>(native, smoothing);
	}

	void sdl_renderer::draw(const texture& source_texture, const rect& source, int dest_x, int dest_y)
	{
		draw_tinted(source_texture, source, dest_x, dest_y, untinted_color);
	}

	void sdl_renderer::draw_scaled(const texture& source_texture, const rect& source, const rect& dest)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureColorMod(native, channel_max, channel_max, channel_max);
		SDL_SetTextureAlphaMod(native, channel_max);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest.x), static_cast<float>(dest.y),
		                    static_cast<float>(dest.width), static_cast<float>(dest.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		note_draw_bounds(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		if (capture_output_draw(native, source_rect, dest_rect))
		{
			return;
		}
		const bool smoothed = begin_ui_aa(to_sdl(source_texture));
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		end_ui_aa(smoothed);
	}

	void sdl_renderer::draw_rotated(const texture& source_texture, const rect& source, const rect& dest,
	                                double angle_degrees)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureColorMod(native, channel_max, channel_max, channel_max);
		SDL_SetTextureAlphaMod(native, channel_max);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest.x), static_cast<float>(dest.y),
		                    static_cast<float>(dest.width), static_cast<float>(dest.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		// center = nullptr rotates about the destination's center
		note_draw_bounds(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderTextureRotated(m_renderer, native, &source_rect, &dest_rect, angle_degrees, nullptr,
		                         SDL_FLIP_NONE);
	}

	void sdl_renderer::draw_tinted(const texture& source_texture, const rect& source, int dest_x, int dest_y,
	                               const color& tint)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, tint.a);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest_x), static_cast<float>(dest_y),
		                    static_cast<float>(source.width), static_cast<float>(source.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		note_draw_bounds(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		if (capture_output_draw(native, source_rect, dest_rect))
		{
			return;
		}
		const bool smoothed = begin_ui_aa(to_sdl(source_texture));
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		end_ui_aa(smoothed);
	}

	void sdl_renderer::draw_tinted_additive(const texture& source_texture, const rect& source, int dest_x,
	                                        int dest_y, const color& tint)
	{
		const SDL_FRect dest{static_cast<float>(dest_x), static_cast<float>(dest_y), static_cast<float>(source.width),
		                     static_cast<float>(source.height)};
		draw_blended(source_texture, source, dest, tint, tint.a, true, SDL_BLENDMODE_ADD);
	}

	void sdl_renderer::draw_tinted_subtractive(const texture& source_texture, const rect& source, int dest_x,
	                                           int dest_y, const color& tint)
	{
		const SDL_FRect dest{static_cast<float>(dest_x), static_cast<float>(dest_y), static_cast<float>(source.width),
		                     static_cast<float>(source.height)};
		if (!draw_blended(source_texture, source, dest, tint, tint.a, true, subtractive_blend()))
		{
			// draw nothing: falling back to BLEND would stamp a flat silhouette over the art
			warn_blend_unsupported(m_sub_blend_unsupported, "subtractive", "a status model's down-shift is skipped");
		}
	}

	void sdl_renderer::draw_tinted_mark(const texture& source_texture, const rect& source, int dest_x, int dest_y,
	                                    const color& tint)
	{
		const SDL_FRect dest{static_cast<float>(dest_x), static_cast<float>(dest_y), static_cast<float>(source.width),
		                     static_cast<float>(source.height)};
		if (!draw_blended(source_texture, source, dest, tint, tint.a, true, mark_blend()))
		{
			// draw nothing: an alpha-over fallback would stamp art that keeps grass roots off the ground
			warn_blend_unsupported(m_mark_blend_unsupported, "mark", "grass blades may draw over dropped items");
		}
	}

	void sdl_renderer::draw_tinted_scaled(const texture& source_texture, const rect& source, float dest_x,
	                                      float dest_y, float dest_width, float dest_height, const color& tint,
	                                      bool snap)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, tint.a);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{dest_x, dest_y, dest_width, dest_height};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h, snap); // text/fill smooth; HD chrome snaps
		note_draw_bounds(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		if (capture_output_draw(native, source_rect, dest_rect))
		{
			return;
		}
		const bool smoothed = begin_ui_aa(to_sdl(source_texture));
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		end_ui_aa(smoothed);
	}

	void sdl_renderer::draw_tinted_scaled_additive(const texture& source_texture, const rect& source,
	                                               float dest_x, float dest_y, float dest_width,
	                                               float dest_height, const color& tint, bool snap)
	{
		// glowing text smooth; HD chrome snaps
		draw_blended(source_texture, source, SDL_FRect{dest_x, dest_y, dest_width, dest_height}, tint, tint.a, snap,
		             SDL_BLENDMODE_ADD);
	}

	void sdl_renderer::draw_tinted_scaled_max(const texture& source_texture, const rect& source,
	                                          float dest_x, float dest_y, float dest_width,
	                                          float dest_height, const color& tint)
	{
		// per-channel max(dst, src); MAXIMUM ignores blend factors, so the source arrives premultiplied
		if (m_max_blend == 0)
		{
			m_max_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM, SDL_BLENDFACTOR_ONE,
			    SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM));
		}
		if (!draw_blended(source_texture, source, SDL_FRect{dest_x, dest_y, dest_width, dest_height}, tint,
		                  channel_max, false, m_max_blend))
		{
			// no MIN/MAX blends (the software renderer): degrade to additive rather than stamp opaquely
			warn_blend_unsupported(m_max_blend_unsupported, "lighten", "light pools fall back to additive");
			draw_tinted_scaled_additive(source_texture, source, dest_x, dest_y, dest_width, dest_height,
			                            color{tint.r, tint.g, tint.b, channel_max});
		}
	}

	void sdl_renderer::draw_tinted_scaled_blend(const texture& source_texture, const rect& source, float dest_x,
	                                            float dest_y, float dest_width, float dest_height, const color& tint,
	                                            tint_blend blend)
	{
		const SDL_FRect dest{dest_x, dest_y, dest_width, dest_height};
		if (blend == tint_blend::additive)
		{
			draw_blended(source_texture, source, dest, tint, tint.a, false, SDL_BLENDMODE_ADD);
		}
		else if (blend == tint_blend::subtractive)
		{
			if (!draw_blended(source_texture, source, dest, tint, tint.a, false, subtractive_blend()))
			{
				warn_blend_unsupported(m_sub_blend_unsupported, "subtractive", "a status model's down-shift is skipped");
			}
		}
		else if (blend == tint_blend::mark)
		{
			if (!draw_blended(source_texture, source, dest, tint, tint.a, false, mark_blend()))
			{
				warn_blend_unsupported(m_mark_blend_unsupported, "mark", "grass blades may draw over dropped items");
			}
		}
		else
		{
			draw_tinted_scaled(source_texture, source, dest_x, dest_y, dest_width, dest_height, tint);
		}
	}

	std::uint32_t sdl_renderer::subtractive_blend()
	{
		// dst - src * src_alpha. REV_SUBTRACT is `dst - src` in SDL; SUBTRACT (`src - dst`) inverts the sprite.
		if (m_sub_blend == 0)
		{
			m_sub_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_REV_SUBTRACT,
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD));
		}
		return m_sub_blend;
	}

	std::uint32_t sdl_renderer::mark_blend()
	{
		// colour over by the source alpha, the target's alpha scaled by what the source leaves: colour beyond coverage
		if (m_mark_blend == 0)
		{
			m_mark_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD,
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD));
		}
		return m_mark_blend;
	}

	void sdl_renderer::draw_tinted_scaled_screen(const texture& source_texture, const rect& source,
	                                             float dest_x, float dest_y, float dest_width,
	                                             float dest_height, const color& tint)
	{
		if (!draw_blended(source_texture, source, SDL_FRect{dest_x, dest_y, dest_width, dest_height}, tint,
		                  channel_max, false, screen_blend_mode()))
		{
			// no custom blends (the software renderer): degrade to additive rather than stamp opaquely
			warn_blend_unsupported(m_screen_blend_unsupported, "screen", "screen overlays fall back to additive");
			draw_tinted_scaled_additive(source_texture, source, dest_x, dest_y, dest_width, dest_height,
			                            color{tint.r, tint.g, tint.b, channel_max});
		}
	}

	bool sdl_renderer::draw_blended(const texture& source_texture, const rect& source, const SDL_FRect& dest,
	                                const color& tint, std::uint8_t alpha_mod, bool snap, std::uint32_t blend)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		if (!SDL_SetTextureBlendMode(native, static_cast<SDL_BlendMode>(blend)))
		{
			SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND);
			return false;
		}
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, alpha_mod);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect = dest;
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h, snap);
		note_draw_bounds(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		if (capture_output_draw(native, source_rect, dest_rect))
		{
			SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // the held draw keeps its own blend; restore the sheet
			return true;
		}
		const bool smoothed = begin_ui_aa(to_sdl(source_texture));
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		end_ui_aa(smoothed);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
#ifdef DEF_CLAUDE_TESTING
		note_blend_draw(blend);
#endif
		return true;
	}

#ifdef DEF_CLAUDE_TESTING
	sdl_renderer::draw_stats sdl_renderer::last_draw_stats() const
	{
		return m_draw_stats_last;
	}

	sdl_renderer::draw_stats sdl_renderer::building_draw_stats() const
	{
		return m_draw_stats_building;
	}

	void sdl_renderer::note_texture_draw(const SDL_Texture* drawn)
	{
		const bool changed = drawn != m_last_drawn_texture;
		m_last_drawn_texture = drawn;
		if (m_in_world_layer)
		{
			++m_draw_stats_building.world_draws;
			m_draw_stats_building.world_texture_changes += changed ? 1U : 0U;
		}
		else
		{
			++m_draw_stats_building.ui_draws;
			m_draw_stats_building.ui_texture_changes += changed ? 1U : 0U;
		}
	}

	void sdl_renderer::note_blend_draw(std::uint32_t blend)
	{
		frame_mark mark = frame_mark::blend_additive;
		if (blend == m_sub_blend)
		{
			mark = frame_mark::blend_subtractive;
		}
		else if (blend == m_max_blend)
		{
			mark = frame_mark::blend_lighten;
		}
		else if (blend == m_screen_blend)
		{
			mark = frame_mark::blend_screen;
		}
		else if (blend == m_mark_blend)
		{
			mark = frame_mark::blend_mark;
		}
		frame_timing::get().note(mark);
	}
#endif

	void sdl_renderer::warn_blend_unsupported(bool& flag, std::string_view blend_name, std::string_view consequence)
	{
		if (flag)
		{
			return;
		}
		flag = true; // once: the latch stops every later draw logging again
		log::warning("{} blend unsupported by '{}'; {}", blend_name, get_backend_name(), consequence);
	}

	std::uint32_t sdl_renderer::screen_blend_mode()
	{
		// screen: dst + src * (1 - dst), source premultiplied (= lerp(dst, screen(s, dst), a) for straight s, a).
		// The alpha half is ADD's (ZERO, ONE), keeping dstA opaque; ONE_MINUS_DST_COLOR there would read (1 - dstA).
		if (m_screen_blend == 0)
		{
			m_screen_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD));
		}
		return m_screen_blend;
	}

	void sdl_renderer::ui_pixel_transform(float& offset_x, float& offset_y, float& scale_x, float& scale_y) const
	{
		offset_x = 0.0f;
		offset_y = 0.0f;
		scale_x = 1.0f;
		scale_y = 1.0f;
		// a texture target draws logical coordinates 1:1, and so does the output-space overlay
		if (m_output_space)
		{
			return;
		}
		if (SDL_Texture* const target = SDL_GetRenderTarget(m_renderer); target != nullptr)
		{
			// except the output-sized circle capture, whose render scale maps logical onto its own pixels
			if (m_circle_active && m_circle_compose_output && target == m_circle_compose)
			{
				scale_x = m_circle_compose_scale_x;
				scale_y = m_circle_compose_scale_y;
			}
			return;
		}
		SDL_FRect content{};
		if (SDL_GetRenderLogicalPresentationRect(m_renderer, &content) && content.w > 0.0f && content.h > 0.0f &&
		    m_ui_width > 0 && m_logical_height > 0)
		{
			// the reported rect keeps a half-pixel letterbox offset, but SDL's pixel viewport floors it: the true origin
			offset_x = std::floor(content.x);
			offset_y = std::floor(content.y);
			scale_x = content.w / static_cast<float>(m_ui_width);
			scale_y = content.h / static_cast<float>(m_logical_height);
		}
	}

	bool sdl_renderer::ui_rect_to_pixels(float x, float y, float width, float height, rect& pixels) const
	{
#ifdef DEF_CLAUDE_TESTING
		if (m_render_scaled)
		{
			return false; // the debug overview scales every coordinate; draw the ordinary way under it
		}
#endif
		apply_ui_scale(x, y, width, height, false);
		float offset_x = 0.0f, offset_y = 0.0f, scale_x = 1.0f, scale_y = 1.0f;
		ui_pixel_transform(offset_x, offset_y, scale_x, scale_y);
		// each EDGE snaps (never the size), so two pieces sharing an edge meet on the same pixel
		const int x0 = static_cast<int>(std::lround(offset_x + x * scale_x));
		const int y0 = static_cast<int>(std::lround(offset_y + y * scale_y));
		const int x1 = static_cast<int>(std::lround(offset_x + (x + width) * scale_x));
		const int y1 = static_cast<int>(std::lround(offset_y + (y + height) * scale_y));
		pixels = rect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
		return true;
	}

	void sdl_renderer::draw_at_pixels(const texture& source_texture, const rect& source, const rect& pixels,
	                                  const color& tint, pixel_blend blend, double angle_degrees)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_BlendMode mode = SDL_BLENDMODE_BLEND;
		if (blend == pixel_blend::additive)
		{
			mode = SDL_BLENDMODE_ADD;
		}
		else if (blend == pixel_blend::screen)
		{
			mode = static_cast<SDL_BlendMode>(screen_blend_mode());
		}
		if (!SDL_SetTextureBlendMode(native, mode))
		{
			// no custom blends (the software renderer): the screen overlay degrades to additive, as elsewhere
			SDL_SetTextureBlendMode(native, SDL_BLENDMODE_ADD);
		}
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, blend == pixel_blend::screen ? channel_max : tint.a);
		// target pixels back into the coordinates the presentation maps onto them, so they land exactly there
		float offset_x = 0.0f, offset_y = 0.0f, scale_x = 1.0f, scale_y = 1.0f;
		ui_pixel_transform(offset_x, offset_y, scale_x, scale_y);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		const SDL_FRect dest_rect{(static_cast<float>(pixels.x) - offset_x) / scale_x,
		                          (static_cast<float>(pixels.y) - offset_y) / scale_y,
		                          static_cast<float>(pixels.width) / scale_x,
		                          static_cast<float>(pixels.height) / scale_y};
		if (angle_degrees != 0.0)
		{
			COUNT_DRAW(native);
			note_layer_draw();
			SDL_RenderTextureRotated(m_renderer, native, &source_rect, &dest_rect, angle_degrees, nullptr,
			                         SDL_FLIP_NONE);
		}
		else
		{
			const bool smoothed = begin_ui_aa(to_sdl(source_texture));
			COUNT_DRAW(native);
			note_layer_draw();
			SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
			end_ui_aa(smoothed);
		}
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::draw_quad(const texture& source_texture, const rect& source, const quad_corners& corner_xs,
	                             const quad_corners& corner_ys, const color& tint)
	{
		render_quad(source_texture, source, corner_xs, corner_ys, tint, false);
	}

	void sdl_renderer::draw_quad_additive(const texture& source_texture, const rect& source,
	                                      const quad_corners& corner_xs, const quad_corners& corner_ys,
	                                      const color& tint)
	{
		render_quad(source_texture, source, corner_xs, corner_ys, tint, true);
	}

	void sdl_renderer::render_quad(const texture& source_texture, const rect& source, const quad_corners& corner_xs,
	                               const quad_corners& corner_ys, const color& tint, bool additive)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureBlendMode(native, additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND);
		// SDL_RenderGeometry ignores the texture color/alpha mods - modulation rides per-vertex instead
		float texture_w = 0.0f;
		float texture_h = 0.0f;
		if (!SDL_GetTextureSize(native, &texture_w, &texture_h) || texture_w <= 0.0f || texture_h <= 0.0f)
		{
			return;
		}
		const float u0 = static_cast<float>(source.x) / texture_w;
		const float v0 = static_cast<float>(source.y) / texture_h;
		const float u1 = static_cast<float>(source.x + source.width) / texture_w;
		const float v1 = static_cast<float>(source.y + source.height) / texture_h;
		// corners arrive TL, TR, BR, BL
		const quad_corners corner_us{u0, u1, u1, u0};
		const quad_corners corner_vs{v0, v0, v1, v1};
		std::array<SDL_Vertex, quad_corner_count> vertices{};
		quad_vertices(corner_xs, corner_ys, tint, corner_us, corner_vs, vertices.data());
		COUNT_DRAW(native);
		note_layer_draw();
		SDL_RenderGeometry(m_renderer, native, vertices.data(), static_cast<int>(vertices.size()), quad_indices.data(),
		                   quad_index_count);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::quad_vertices(const quad_corners& corner_xs, const quad_corners& corner_ys, const color& tint,
	                                 const quad_corners& corner_us, const quad_corners& corner_vs, SDL_Vertex* out)
	{
		const SDL_FColor vertex_color = vertex_color_of(tint);
		// an active UI-scale scope transforms each corner about its pivot
		for (std::size_t corner = 0; corner < quad_corner_count; ++corner)
		{
			float x = corner_xs[corner];
			float y = corner_ys[corner];
			float unused_w = 0.0f;
			float unused_h = 0.0f;
			apply_ui_scale(x, y, unused_w, unused_h);
			out[corner].position = SDL_FPoint{x, y};
			out[corner].color = vertex_color;
			out[corner].tex_coord = SDL_FPoint{corner_us[corner], corner_vs[corner]};
		}
		const auto [min_x, max_x] =
			std::ranges::minmax({out[0].position.x, out[1].position.x, out[2].position.x, out[3].position.x});
		const auto [min_y, max_y] =
			std::ranges::minmax({out[0].position.y, out[1].position.y, out[2].position.y, out[3].position.y});
		note_draw_bounds(min_x, min_y, max_x - min_x, max_y - min_y);
	}

	template <typename quad_writer>
	bool sdl_renderer::submit_quad_batch(const sdl_texture& source, std::size_t quad_count,
	                                     const quad_batch_style& style, quad_writer&& write)
	{
		static_assert(sdl_blend_alpha == SDL_BLENDMODE_BLEND, "quad_batch_style's default blend must be BLEND");
		SDL_Texture* native = source.get_native();
		float texture_w = 0.0f;
		float texture_h = 0.0f;
		if (quad_count == 0 || !SDL_GetTextureSize(native, &texture_w, &texture_h) || texture_w <= 0.0f ||
		    texture_h <= 0.0f)
		{
			return false;
		}
		// every quad's own four vertices and its own two triangles, in order: the scratch keeps its capacity
		m_quad_batch_vertices.resize(quad_count * quad_corner_count);
		m_quad_batch_indices.resize(quad_count * quad_index_count);
		for (std::size_t index = 0; index < quad_count; ++index)
		{
			const std::size_t first_vertex = index * quad_corner_count;
			write(index, texture_w, texture_h, &m_quad_batch_vertices[first_vertex]);
			for (std::size_t corner = 0; corner < quad_indices.size(); ++corner)
			{
				m_quad_batch_indices[index * quad_index_count + corner] =
					static_cast<int>(first_vertex) + quad_indices[corner];
			}
		}
		// the texture is shared: take the blend (and the pixel-art filter) for this one draw, then give them back
		if (!SDL_SetTextureBlendMode(native, static_cast<SDL_BlendMode>(style.blend)))
		{
			SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND);
			return false;
		}
		SDL_ScaleMode previous_mode = SDL_SCALEMODE_NEAREST;
		if (style.pixel_art)
		{
			SDL_GetTextureScaleMode(native, &previous_mode);
			SDL_SetTextureScaleMode(native, SDL_SCALEMODE_PIXELART);
		}
		// defensive: SDL_RenderGeometry modulates per vertex and is documented to ignore these, but neutral mods mean
		// no backend could tint the batch twice
		SDL_SetTextureColorMod(native, channel_max, channel_max, channel_max);
		SDL_SetTextureAlphaMod(native, channel_max);
		const bool smoothed = style.ui_aa && begin_ui_aa(source);
		COUNT_DRAW(native);
		COUNT_QUAD_BATCH();
		note_layer_draw();
		SDL_RenderGeometry(m_renderer, native, m_quad_batch_vertices.data(),
		                   static_cast<int>(m_quad_batch_vertices.size()), m_quad_batch_indices.data(),
		                   static_cast<int>(m_quad_batch_indices.size()));
		end_ui_aa(smoothed);
		if (style.pixel_art)
		{
			SDL_SetTextureScaleMode(native, previous_mode);
		}
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
		return true;
	}

	SDL_FColor sdl_renderer::vertex_color_of(const color& tint)
	{
		// the value SDL_SetTextureColorMod / SDL_SetTextureAlphaMod store for a blit, so a vertex tints alike
		return SDL_FColor{static_cast<float>(tint.r) / channel_max_f, static_cast<float>(tint.g) / channel_max_f,
		                  static_cast<float>(tint.b) / channel_max_f, static_cast<float>(tint.a) / channel_max_f};
	}

	void sdl_renderer::rect_vertices(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
	                                 const SDL_FColor& tint, SDL_Vertex* out)
	{
		// TL, TR, BR, BL, the order quad_indices expects
		out[0] = SDL_Vertex{SDL_FPoint{x0, y0}, tint, SDL_FPoint{u0, v0}};
		out[1] = SDL_Vertex{SDL_FPoint{x1, y0}, tint, SDL_FPoint{u1, v0}};
		out[2] = SDL_Vertex{SDL_FPoint{x1, y1}, tint, SDL_FPoint{u1, v1}};
		out[3] = SDL_Vertex{SDL_FPoint{x0, y1}, tint, SDL_FPoint{u0, v1}};
	}

	void sdl_renderer::draw_quads_additive(const texture& source_texture, const rect& source,
	                                       std::span<const tinted_quad> quads)
	{
		const quad_batch_style style{.blend = SDL_BLENDMODE_ADD};
		// one source for the whole batch: its texture coordinates are worked out once, on the first quad
		quad_corners corner_us{};
		quad_corners corner_vs{};
		submit_quad_batch(to_sdl(source_texture), quads.size(), style,
		                  [&](std::size_t index, float texture_w, float texture_h, SDL_Vertex* out)
		                  {
			                  if (index == 0)
			                  {
				                  const float u0 = static_cast<float>(source.x) / texture_w;
				                  const float v0 = static_cast<float>(source.y) / texture_h;
				                  const float u1 = static_cast<float>(source.x + source.width) / texture_w;
				                  const float v1 = static_cast<float>(source.y + source.height) / texture_h;
				                  corner_us = quad_corners{u0, u1, u1, u0};
				                  corner_vs = quad_corners{v0, v0, v1, v1};
			                  }
			                  const tinted_quad& quad = quads[index];
			                  quad_vertices(quad.xs, quad.ys, quad.tint, corner_us, corner_vs, out);
		                  });
	}

	void sdl_renderer::draw_pixel_quads(const texture& source_texture, std::span<const pixel_quad> quads,
	                                    const color& tint, pixel_blend blend)
	{
		// target pixels back into the coordinates the presentation maps onto them, as draw_at_pixels does
		float offset_x = 0.0f, offset_y = 0.0f, scale_x = 1.0f, scale_y = 1.0f;
		ui_pixel_transform(offset_x, offset_y, scale_x, scale_y);
		const SDL_FColor vertex_color = vertex_color_of(tint);
		const quad_batch_style style{
			.blend = blend == pixel_blend::additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND, .pixel_art = true};
		// the batch's bounds as one rect, noted once the walk has passed every quad
		float min_x = std::numeric_limits<float>::max();
		float min_y = min_x;
		float max_x = std::numeric_limits<float>::lowest();
		float max_y = max_x;
		const bool drawn = submit_quad_batch(
			to_sdl(source_texture), quads.size(), style,
			[&](std::size_t index, float texture_w, float texture_h, SDL_Vertex* out)
			{
				const pixel_quad& quad = quads[index];
				const float x0 = (static_cast<float>(quad.pixels.x) - offset_x) / scale_x;
				const float y0 = (static_cast<float>(quad.pixels.y) - offset_y) / scale_y;
				const float x1 = (static_cast<float>(quad.pixels.x + quad.pixels.width) - offset_x) / scale_x;
				const float y1 = (static_cast<float>(quad.pixels.y + quad.pixels.height) - offset_y) / scale_y;
				min_x = std::min(min_x, x0);
				min_y = std::min(min_y, y0);
				max_x = std::max(max_x, x1);
				max_y = std::max(max_y, y1);
				rect_vertices(x0, y0, x1, y1, quad.source_x / texture_w, quad.source_y / texture_h,
				              (quad.source_x + quad.source_width) / texture_w,
				              (quad.source_y + quad.source_height) / texture_h, vertex_color, out);
			});
		if (drawn)
		{
			note_draw_bounds(min_x, min_y, max_x - min_x, max_y - min_y);
		}
	}

	void sdl_renderer::draw_text_quads(const texture& atlas, std::span<const text_quad> quads, bool additive)
	{
		// each quad is the draw_tinted_scaled(_additive) it replaces: the same unsnapped UI-scale transform, the same
		// corners and atlas coordinates SDL_RenderTexture derives, and its colour mod as the vertex colour
		const quad_batch_style style{.blend = additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND, .ui_aa = true};
		[[maybe_unused]] const bool drawn = submit_quad_batch(
			to_sdl(atlas), quads.size(), style,
			[&](std::size_t index, float texture_w, float texture_h, SDL_Vertex* out)
			{
				const text_quad& quad = quads[index];
				SDL_FRect dest{quad.x, quad.y, quad.width, quad.height};
				apply_ui_scale(dest.x, dest.y, dest.w, dest.h, false);
				note_draw_bounds(dest.x, dest.y, dest.w, dest.h);
				const SDL_FColor vertex_color = vertex_color_of(quad.tint);
				const float source_x = static_cast<float>(quad.source.x);
				const float source_y = static_cast<float>(quad.source.y);
				rect_vertices(dest.x, dest.y, dest.x + dest.w, dest.y + dest.h, source_x / texture_w,
				              source_y / texture_h, (source_x + static_cast<float>(quad.source.width)) / texture_w,
				              (source_y + static_cast<float>(quad.source.height)) / texture_h, vertex_color, out);
			});
#ifdef DEF_CLAUDE_TESTING
		if (drawn && additive)
		{
			note_blend_draw(SDL_BLENDMODE_ADD);
		}
#endif
	}

	void sdl_renderer::fill_rect(const rect& area, const color& fill)
	{
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
		SDL_FRect dest{static_cast<float>(area.x), static_cast<float>(area.y),
		               static_cast<float>(area.width), static_cast<float>(area.height)};
		apply_ui_scale(dest.x, dest.y, dest.w, dest.h);
		// HB-0747: inside an after-grass depth cut the fill must be textured for the cut's shader to apply
		if (m_depth_cut_bound && fill_through_texel(dest, fill))
		{
			return;
		}
		COUNT_FILL();
		note_layer_draw();
		SDL_RenderFillRect(m_renderer, &dest);
	}

	void sdl_renderer::push_clip(const rect& area)
	{
		// stored already transformed by the UI-scale scope, so it lines up with the scaled draws
		float fx = static_cast<float>(area.x), fy = static_cast<float>(area.y);
		float fw = static_cast<float>(area.width), fh = static_cast<float>(area.height);
		apply_ui_scale(fx, fy, fw, fh);
		// Round OUTWARD to the integer logical clip and derive the size from the edges: rounding to nearest
		// cut the outermost column of a tiled fill (a seam), while a pixel too generous is harmless.
		const int clip_x0 = static_cast<int>(std::floor(fx));
		const int clip_y0 = static_cast<int>(std::floor(fy));
		const int clip_x1 = static_cast<int>(std::ceil(fx + fw));
		const int clip_y1 = static_cast<int>(std::ceil(fy + fh));
		rect scaled{clip_x0, clip_y0, clip_x1 - clip_x0, clip_y1 - clip_y0};
		// nested clips INTERSECT the active one, so a child clip can never bleed outside its parent
		if (!m_clip_stack.empty())
		{
			const rect& top = m_clip_stack.back();
			const int x0 = std::max(scaled.x, top.x);
			const int y0 = std::max(scaled.y, top.y);
			const int x1 = std::min(scaled.x + scaled.width, top.x + top.width);
			const int y1 = std::min(scaled.y + scaled.height, top.y + top.height);
			scaled = rect{x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
		}
		m_clip_stack.push_back(scaled);
		const SDL_Rect clip{scaled.x, scaled.y, scaled.width, scaled.height};
		SDL_SetRenderClipRect(m_renderer, &clip);
	}

	void sdl_renderer::pop_clip()
	{
		if (m_clip_stack.empty())
		{
			log::warning("pop_clip without matching push_clip");
			return;
		}
		m_clip_stack.pop_back();
		if (m_clip_stack.empty())
		{
			SDL_SetRenderClipRect(m_renderer, nullptr);
		}
		else
		{
			const rect& top = m_clip_stack.back();
			const SDL_Rect clip{top.x, top.y, top.width, top.height};
			SDL_SetRenderClipRect(m_renderer, &clip);
		}
	}

	void sdl_renderer::push_circle_clip(const rect& bounds)
	{
		if (m_circle_active || m_circle_fallback)
		{
			log::warning("push_circle_clip is not nestable; ignoring the inner scope");
			m_circle_fallback = true; // still balance the matching pop with a harmless rect clip
			push_clip(bounds);
			return;
		}
		// honour an active UI-scale scope, as push_clip does
		float bx = static_cast<float>(bounds.x), by = static_cast<float>(bounds.y);
		float bw = static_cast<float>(bounds.width), bh = static_cast<float>(bounds.height);
		apply_ui_scale(bx, by, bw, bh);
		m_circle_region = rect{static_cast<int>(std::lround(bx)), static_cast<int>(std::lround(by)),
		                       static_cast<int>(std::lround(bw)), static_cast<int>(std::lround(bh))};
		if (m_circle_region.width <= 0 || m_circle_region.height <= 0 || m_ui_width <= 0 || m_logical_height <= 0)
		{
			m_circle_fallback = true; // degenerate region; fall back so pop still balances
			push_clip(bounds);
			return;
		}
		// sized to the logical view (a texture target draws 1:1); the composite upscales it through the
		// presentation, smoothly. With UI anti-aliasing on it is sized to the output instead, its render scale
		// mapping logical onto it, so the art inside is smoothed at the pixels it shows at.
		int compose_w = m_ui_width;
		int compose_h = m_logical_height;
		m_circle_compose_output = false;
		m_circle_compose_scale_x = 1.0f;
		m_circle_compose_scale_y = 1.0f;
		SDL_FRect content{};
		if (m_ui_aa > aa_strength_off && m_ui_aa_state != nullptr && m_circle_aa_state != nullptr &&
		    !m_custom_state_bound && SDL_GetRenderTarget(m_renderer) == nullptr &&
		    SDL_GetRenderLogicalPresentationRect(m_renderer, &content) && content.w > 0.0f && content.h > 0.0f)
		{
			m_circle_compose_output = true;
			compose_w = static_cast<int>(std::lround(content.w));
			compose_h = static_cast<int>(std::lround(content.h));
			m_circle_compose_scale_x = static_cast<float>(compose_w) / static_cast<float>(m_ui_width);
			m_circle_compose_scale_y = static_cast<float>(compose_h) / static_cast<float>(m_logical_height);
		}
		if (m_circle_compose == nullptr || m_circle_compose_w != compose_w || m_circle_compose_h != compose_h)
		{
			if (m_circle_compose != nullptr)
			{
				SDL_DestroyTexture(m_circle_compose);
				m_circle_compose = nullptr;
			}
			m_circle_compose = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
			                                     SDL_TEXTUREACCESS_TARGET, compose_w, compose_h);
			if (m_circle_compose == nullptr)
			{
				log::warning("circle clip target {}x{} failed: {}", compose_w, compose_h, SDL_GetError());
				m_circle_compose_output = false;
				m_circle_fallback = true; // no target: degrade to a rectangular clip (corners show)
				push_clip(bounds);
				return;
			}
			m_circle_compose_w = compose_w;
			m_circle_compose_h = compose_h;
			SDL_SetTextureScaleMode(m_circle_compose, SDL_SCALEMODE_PIXELART);
			SDL_SetTextureBlendMode(m_circle_compose, SDL_BLENDMODE_BLEND);
		}

		m_circle_saved_target = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_circle_compose))
		{
			log::warning("circle clip set target failed: {}", SDL_GetError());
			m_circle_compose_output = false;
			m_circle_fallback = true;
			push_clip(bounds);
			return;
		}
		// the scale is the capture's own (a target keeps its view): 1 at logical size, output px per logical px else
		SDL_SetRenderScale(m_renderer, m_circle_compose_scale_x, m_circle_compose_scale_y);
		// zero only this scope's region (a full clear was a measured frame-rate drop on the GPU backend);
		// NONE makes the fill write rather than blend
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, transparent_level, transparent_level, transparent_level,
		                       transparent_level);
		// at output size the composite's snapped edges may reach a pixel past the region, so clear a margin too
		const float margin = m_circle_compose_output ? circle_clear_margin : 0.0f;
		const SDL_FRect cleared{static_cast<float>(m_circle_region.x) - margin,
		                        static_cast<float>(m_circle_region.y) - margin,
		                        static_cast<float>(m_circle_region.width) + margin * 2.0f,
		                        static_cast<float>(m_circle_region.height) + margin * 2.0f};
		COUNT_FILL();
		note_layer_draw();
		SDL_RenderFillRect(m_renderer, &cleared);
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND); // restore for the draws that follow
		m_circle_active = true;
	}

	void sdl_renderer::pop_circle_clip()
	{
		if (m_circle_fallback)
		{
			pop_clip();
			m_circle_fallback = false;
			return;
		}
		if (!m_circle_active)
		{
			log::warning("pop_circle_clip without matching push_circle_clip");
			return;
		}
		m_circle_active = false;

		const int bw = m_circle_region.width;
		const int bh = m_circle_region.height;
		// the circle alpha mask at the bounds size, with a 1px feathered rim; RGB is unused
		if (m_circle_mask == nullptr || m_circle_mask_w != bw || m_circle_mask_h != bh)
		{
			if (m_circle_mask != nullptr)
			{
				SDL_DestroyTexture(m_circle_mask);
				m_circle_mask = nullptr;
			}
			std::vector<std::uint8_t> pixels(
				static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh) * rgba_bytes_per_pixel, 0);
			const float cx = static_cast<float>(bw) / 2.0f;
			const float cy = static_cast<float>(bh) / 2.0f;
			const float radius = std::min(cx, cy);
			for (int y = 0; y < bh; ++y)
			{
				for (int x = 0; x < bw; ++x)
				{
					const float dx = (static_cast<float>(x) + pixel_center_offset) - cx;
					const float dy = (static_cast<float>(y) + pixel_center_offset) - cy;
					const float dist = std::sqrt(dx * dx + dy * dy);
					const float coverage = std::clamp(radius - dist + circle_rim_feather, 0.0f, 1.0f);
					const auto alpha = static_cast<std::uint8_t>(std::lround(coverage * channel_max_f));
					const std::size_t i = (static_cast<std::size_t>(y) * bw + x) * rgba_bytes_per_pixel;
					pixels[i + 0] = channel_max;
					pixels[i + 1] = channel_max;
					pixels[i + 2] = channel_max;
					pixels[i + 3] = alpha;
				}
			}
			m_circle_mask = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, bw, bh);
			if (m_circle_mask != nullptr)
			{
				SDL_UpdateTexture(m_circle_mask, nullptr, pixels.data(), bw * rgba_bytes_per_pixel);
				SDL_SetTextureScaleMode(m_circle_mask, SDL_SCALEMODE_NEAREST);
				m_circle_mask_w = bw;
				m_circle_mask_h = bh;
			}
		}
		// the alpha-multiply blend: dst.a *= src.a, dst.rgb kept
		if (m_alpha_mult_blend == 0)
		{
			m_alpha_mult_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO,
			    SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD));
		}

		const SDL_FRect region{static_cast<float>(m_circle_region.x), static_cast<float>(m_circle_region.y),
		                       static_cast<float>(bw), static_cast<float>(bh)};
		// UI anti-aliasing on: the output-sized capture goes back 1:1, the shader cutting the disc per OUTPUT pixel
		if (m_circle_compose_output)
		{
			m_circle_compose_output = false;
			SDL_SetRenderTarget(m_renderer, m_circle_saved_target);
			m_circle_saved_target = nullptr;
			composite_circle_rim(region);
			return;
		}
		// trim the corners: multiply the captured alpha by the mask over the bounds region
		if (m_circle_mask != nullptr && m_alpha_mult_blend != 0)
		{
			SDL_SetTextureBlendMode(m_circle_mask, static_cast<SDL_BlendMode>(m_alpha_mult_blend));
			COUNT_DRAW(m_circle_mask);
			note_layer_draw();
			SDL_RenderTexture(m_renderer, m_circle_mask, nullptr, &region);
		}
		// composite the disc back to the same logical rect; the presentation scales it to the output
		SDL_SetRenderTarget(m_renderer, m_circle_saved_target);
		m_circle_saved_target = nullptr;
		COUNT_DRAW(m_circle_compose);
		note_layer_draw();
		SDL_RenderTexture(m_renderer, m_circle_compose, &region, &region);
	}

	void sdl_renderer::push_scale_about(float scale, int pivot_x, int pivot_y)
	{
		if (m_ui_scale_active)
		{
			// the dialog manager wraps one window->render() at a time; nesting would leak the inner pivot
			log::warning("push_scale_about is not nestable; ignoring the inner scope");
			return;
		}
		m_ui_scale_active = true;
		m_ui_scale = scale;
		m_ui_pivot_x = static_cast<float>(pivot_x);
		m_ui_pivot_y = static_cast<float>(pivot_y);
	}

	void sdl_renderer::pop_scale()
	{
		m_ui_scale_active = false;
		m_ui_scale = 1.0f;
	}

	void sdl_renderer::push_translation(float offset_x, float offset_y)
	{
		m_ui_offset_x = offset_x;
		m_ui_offset_y = offset_y;
	}

	void sdl_renderer::pop_translation()
	{
		m_ui_offset_x = 0.0f;
		m_ui_offset_y = 0.0f;
	}

	void sdl_renderer::apply_ui_scale(float& x, float& y, float& w, float& h, bool snap) const
	{
		if (!m_ui_scale_active)
		{
			// the translation scope shifts a plain draw too
			x += m_ui_offset_x;
			y += m_ui_offset_y;
			return;
		}
		// scale about the pivot, so the window stays anchored on its centre
		const float left = m_ui_pivot_x + (x - m_ui_pivot_x) * m_ui_scale;
		const float top = m_ui_pivot_y + (y - m_ui_pivot_y) * m_ui_scale;
		const float right = m_ui_pivot_x + (x + w - m_ui_pivot_x) * m_ui_scale;
		const float bottom = m_ui_pivot_y + (y + h - m_ui_pivot_y) * m_ui_scale;
		if (snap)
		{
			// sliced chrome: snap both edges to whole WINDOW pixels, so adjacent pieces meet at any scale
			const float to_win = m_logical_scale; // window pixels per logical pixel
			x = std::round(left * to_win) / to_win;
			y = std::round(top * to_win) / to_win;
			w = std::round(right * to_win) / to_win - x;
			h = std::round(bottom * to_win) / to_win - y;
		}
		else
		{
			// text and the panel fill: smooth, since per-glyph snapping wobbles the baseline
			x = left;
			y = top;
			w = right - left;
			h = bottom - top;
		}
		// after the scale, so the shift is in the presented UI units whatever the dialog scale
		x += m_ui_offset_x;
		y += m_ui_offset_y;
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_renderer::agent_set_cursor(int logical_x, int logical_y)
	{
		m_agent_cursor_x = logical_x;
		m_agent_cursor_y = logical_y;
		SDL_GetMouseState(&m_agent_real_mouse_x, &m_agent_real_mouse_y); // snapshot: a later difference is the user
		m_agent_cursor_active = true;
	}

	void sdl_renderer::logical_to_output(int logical_x, int logical_y, int& output_x, int& output_y) const
	{
		// output_to_logical's content rect, inverted; its lround makes the logical pixel's CENTRE the exact point
		SDL_FRect content{};
		if (!SDL_GetRenderLogicalPresentationRect(m_renderer, &content) || content.w <= 0.0f || content.h <= 0.0f)
		{
			int out_w = 0, out_h = 0;
			SDL_GetRenderOutputSize(m_renderer, &out_w, &out_h);
			content = SDL_FRect{0.0f, 0.0f, static_cast<float>(out_w), static_cast<float>(out_h)};
		}
		const int wide = m_ui_width > 0 ? m_ui_width : m_logical_width;
		output_x = static_cast<int>(std::lround(content.x + static_cast<float>(logical_x) * content.w / wide));
		output_y = static_cast<int>(std::lround(content.y + static_cast<float>(logical_y) * content.h / m_logical_height));
	}

	void sdl_renderer::map_world_to_ui(int world_x, int world_y, int& ui_x, int& ui_y) const
	{
		// map_ui_to_world's width ratio, the other way (vertical is 1:1)
		const int wide = m_ui_width > 0 ? m_ui_width : m_logical_width;
		ui_x = static_cast<int>(std::lround(static_cast<double>(world_x) * wide / m_logical_width));
		ui_y = world_y;
	}

	int sdl_renderer::agent_frames_in_flight() const
	{
		return gpu_device() != nullptr ? static_cast<int>(m_frames_in_flight) : 0;
	}

	namespace
	{
		// Screenshot encoding runs on a worker so a capture costs the main thread only the readback (HB-0692)
		constexpr int screenshot_png_compression = 1;        // stb's default 8 is slow in Debug; the PNG stays lossless
		constexpr double screenshot_ms_per_second = 1000.0;
		constexpr std::string_view screenshot_partial_suffix = ".part"; // written whole, then renamed into place
		constexpr std::string_view screenshot_failed_suffix = ".failed"; // marker an early-return caller polls for

		struct surface_deleter
		{
			void operator()(SDL_Surface* surface) const
			{
				SDL_DestroySurface(surface);
			}
		};
		using surface_ptr = std::unique_ptr<SDL_Surface, surface_deleter>;

		struct screenshot_job
		{
			surface_ptr frame;
			std::filesystem::path path;
			double readback_ms = 0.0;
			bool write_failed_marker = false;
			std::promise<bool> done; // set once the file is in place (false on failure)
		};

		[[nodiscard]] double elapsed_ms(std::chrono::steady_clock::time_point since)
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count() *
			       screenshot_ms_per_second;
		}

		// One worker thread draining a queue. Destruction asks it to stop and joins; the job in flight finishes,
		// queued ones are failed unprocessed, so shutdown waits for at most one encode. The worker only converts and
		// frees CPU-side surfaces, which need no SDL subsystem, so it is safe even after SDL_Quit.
		class screenshot_writer
		{
		public:
			screenshot_writer() : m_thread([this](std::stop_token stop) { run(stop); })
			{
			}

			void submit(screenshot_job job)
			{
				{
					const std::lock_guard lock(m_mutex);
					m_jobs.push_back(std::move(job));
				}
				m_wake.notify_one();
			}

		private:
			void run(std::stop_token stop)
			{
				// the encoder's setting is a process global and only this thread encodes
				stbi_write_png_compression_level = screenshot_png_compression;
				while (true)
				{
					screenshot_job job;
					{
						std::unique_lock lock(m_mutex);
						if (!m_wake.wait(lock, stop, [this] { return !m_jobs.empty(); }))
						{
							return;
						}
						job = std::move(m_jobs.front());
						m_jobs.pop_front();
						if (stop.stop_requested())
						{
							// shutting down: this job and every queued one fail unprocessed
							job.done.set_value(false);
							for (screenshot_job& queued : m_jobs)
							{
								queued.done.set_value(false);
							}
							m_jobs.clear();
							return;
						}
					}
					process(job);
				}
			}

			// Never throws: an exception escaping the thread would terminate the process
			static void process(screenshot_job& job)
			{
				bool ok = false;
				try
				{
					ok = write(job);
				}
				catch (const std::exception& failure)
				{
					log::error("screenshot write threw: {}", failure.what());
				}
				if (!ok && job.write_failed_marker)
				{
					try
					{
						std::filesystem::path marker = job.path;
						marker += screenshot_failed_suffix;
						std::ofstream{marker};
					}
					catch (const std::exception&)
					{
						// the caller falls back to its own timeout
					}
				}
				job.done.set_value(ok);
			}

			static bool write(const screenshot_job& job)
			{
				const auto convert_start = std::chrono::steady_clock::now();
				surface_ptr converted{SDL_ConvertSurface(job.frame.get(), SDL_PIXELFORMAT_RGBA32)};
				if (converted == nullptr)
				{
					log::error("screenshot conversion failed: {}", SDL_GetError());
					return false;
				}
				const double convert_ms = elapsed_ms(convert_start);
				const auto encode_start = std::chrono::steady_clock::now();
				std::filesystem::path partial = job.path;
				partial += screenshot_partial_suffix;
				const std::string partial_text = partial.string();
				const int written = stbi_write_png(partial_text.c_str(), converted->w, converted->h,
				                                   rgba_bytes_per_pixel, converted->pixels, converted->pitch);
				const double encode_ms = elapsed_ms(encode_start);
				std::error_code rename_error;
				if (written != 0)
				{
					std::filesystem::rename(partial, job.path, rename_error);
				}
				if (written == 0 || rename_error)
				{
					log::error("screenshot write failed: {}{}", job.path.string(),
					           rename_error ? " (" + rename_error.message() + ")" : std::string{});
					std::filesystem::remove(partial, rename_error);
					return false;
				}
				log::info("screenshot saved: {} ({}x{}) readback {:.1f} ms (main), convert {:.1f} ms, encode+write "
				          "{:.1f} ms (worker)",
				          job.path.string(), converted->w, converted->h, job.readback_ms, convert_ms, encode_ms);
				return true;
			}

			std::mutex m_mutex;
			std::condition_variable_any m_wake;
			std::deque<screenshot_job> m_jobs;
			std::jthread m_thread; // last: joined first, while the members above are still alive
		};
	} // namespace

	bool sdl_renderer::save_screenshot(const std::filesystem::path& output_path, const rect& region, bool return_early)
	{
		const auto readback_start = std::chrono::steady_clock::now();
		int out_w = 0;
		int out_h = 0;
		SDL_GetRenderOutputSize(m_renderer, &out_w, &out_h);
		// an empty region is the whole output; anything else must lie inside it (the MCP checks the same)
		const bool cropped = region.width > 0 && region.height > 0;
		SDL_Rect read_area{region.x, region.y, region.width, region.height};
		if (cropped && (region.x < 0 || region.y < 0 || region.width > out_w - region.x || region.height > out_h - region.y))
		{
			log::error("screenshot region {},{} {}x{} lies outside the {}x{} output", region.x, region.y, region.width,
			           region.height, out_w, out_h);
			return false;
		}
		// the WHOLE output, bars included, so a screenshot pixel is an output pixel on a pillarboxed menu too (the
		// space:"window" contract) and output-space corner art such as the version stamp is in the capture
		const bool was_output_space = m_output_space;
		if (!was_output_space)
		{
			enter_output_space();
		}
		surface_ptr frame{SDL_RenderReadPixels(m_renderer, cropped ? &read_area : nullptr)};
		if (!was_output_space)
		{
			leave_output_space();
		}
		if (frame == nullptr)
		{
			log::error("screenshot readback failed: {}", SDL_GetError());
			return false;
		}
		static screenshot_writer writer;
		screenshot_job job{std::move(frame), output_path, elapsed_ms(readback_start), return_early, {}};
		std::future<bool> done = job.done.get_future();
		writer.submit(std::move(job));
		if (return_early)
		{
			return true;
		}
		try
		{
			return done.get();
		}
		catch (const std::future_error&)
		{
			return false; // the worker was stopped at shutdown before it reached this capture
		}
	}

	void sdl_renderer::set_render_scale(float scale_x, float scale_y)
	{
		if (!SDL_SetRenderScale(m_renderer, scale_x, scale_y))
		{
			log::warning("set render scale failed: {}", SDL_GetError());
		}
		m_render_scaled = scale_x != 1.0f || scale_y != 1.0f;
	}
#endif // DEF_CLAUDE_TESTING

	std::string_view sdl_renderer::get_backend_name() const
	{
		// "gpu (vulkan)": the backend and the API under it. Cached: the readout asks every frame.
		if (m_backend_name.empty())
		{
			m_backend_name = SDL_GetRendererName(m_renderer);
			if (SDL_GPUDevice* const device = gpu_device())
			{
				if (const char* const driver = SDL_GetGPUDeviceDriver(device))
				{
					m_backend_name += " (";
					m_backend_name += driver;
					m_backend_name += ")";
				}
			}
		}
		return m_backend_name;
	}

} // namespace hb::client
