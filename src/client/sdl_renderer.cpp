#include "sdl_renderer.h"

#include "graphics_settings.h"
#include "light_shaders.h" // the in-code fragment shaders - there are no shader files to ship

#include "shared/util/log.h"

#include <SDL3/SDL.h>
#ifdef DEF_CLAUDE_TESTING
#include <stb/stb_image_write.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>

namespace hb::client
{
	namespace
	{

		constexpr int rgba_bytes = 4; // bytes per RGBA pixel

		class sdl_texture final : public texture
		{
		public:
			explicit sdl_texture(SDL_Texture* native)
				: m_native(native)
			{
			}

			~sdl_texture() override
			{
				SDL_DestroyTexture(m_native);
			}

			sdl_texture(const sdl_texture&) = delete;
			sdl_texture& operator=(const sdl_texture&) = delete;

			[[nodiscard]] SDL_Texture* get_native() const
			{
				return m_native;
			}

		private:
			SDL_Texture* m_native = nullptr;
		};

		const sdl_texture& to_sdl(const texture& source_texture)
		{
			return static_cast<const sdl_texture&>(source_texture);
		}

		// The world layer target is oversized by this margin so the sub-pixel composite shift (always < 1px)
		// never exposes an unfilled edge - 2px covers the [0,1) shift plus the linear sampler's 1px reach.
		constexpr int world_layer_margin = 2;

		// The light layer's start value: NO LIGHT on any channel, fully opaque. The alpha is not decoration -
		// both composites that read this buffer back (end_light_layer's MUL, end_light_merge's ADD) carry a
		// source-alpha term, so they are a pure multiply/add only while the buffer stays at full alpha.
		constexpr std::uint8_t light_layer_dark_level = 0;
		constexpr std::uint8_t light_layer_opaque = 255;

		// The render backend we ask SDL for. SDL's own pick (D3D11 here) cannot take a fragment shader, because
		// SDL_GPURenderState needs the SDL_GPUDevice only the GPU-backed renderer exposes.
		constexpr const char* preferred_render_driver = "gpu";

		// THE ONE DRIVER THE DEPTH-AWARE LIGHT PATH MUST REFUSE, matched as a substring of the backend name
		// ("gpu (direct3d12)"). SDL_GPU's D3D12 backend cannot create a graphics pipeline for a custom fragment
		// shader; it fails per draw, drops the draw, and reports success from everything a caller can reach, so
		// the failure arrives as a night with no local light at all and not one line in the log. The driver name
		// is therefore the only usable signal, because every other signal says the feature works. See the long
		// note in begin_depth_lit for the measurement.
		constexpr std::string_view depth_lit_blocked_gpu_driver = "direct3d12";

	} // namespace

	sdl_renderer::sdl_renderer(window& target, const graphics_settings& settings, int logical_width,
	                           int logical_height)
		: m_logical_width(logical_width), m_logical_height(logical_height)
	{
		// Which backend SDL picks decides what the renderer can do, and the interesting one is not the
		// default: a fragment shader can only be attached through SDL_GPURenderState, which needs the
		// GPU-backed renderer rather than the platform default (D3D11 on Windows). Report the choice and the
		// alternatives so a backend question is answered from the log rather than by guessing.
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
		// We ASK for the GPU-backed renderer rather than taking SDL's platform pick, and the reason is
		// capability rather than speed: it is the only backend that publishes an SDL_GPUDevice, and without
		// one there is no SDL_GPURenderState, no fragment shader, and therefore no per-pixel lighting. Nothing
		// is traded for it - probed on this machine, `gpu` and the D3D11 default both support render targets
		// and all three custom blend modes, and only `gpu` reports shader support (log_backend_capabilities
		// prints both, so the claim is checkable rather than remembered).
		// PREFER VULKAN FOR THE GPU BACKEND, and this is a correctness choice rather than a taste one: SDL_GPU's
		// D3D12 backend cannot create a graphics pipeline for a custom fragment shader (measured 2026-07-30 -
		// "Could not create graphics pipeline state (0x80070057)" on every draw, for every shader tried,
		// including the minimal one; an SDL maintainer has acknowledged a likely DX12 backend bug). Vulkan is
		// SDL_GPU's reference backend and takes the same shader.
		//
		// Set as a DEFAULT, not a command: SDL reads this hint from the environment on its own, so leaving an
		// existing SDL_GPU_DRIVER alone keeps `SDL_GPU_DRIVER=direct3d12` working as a trial override.
		//
		// If Vulkan is missing - an old driver, some VMs, remote desktop - the gpu renderer simply fails to
		// create and the fallback below picks a working backend. The scene renders identically; it only loses
		// the shader, which the blob table already degrades gracefully for.
		if (SDL_getenv("SDL_GPU_DRIVER") == nullptr)
		{
			SDL_SetHint(SDL_HINT_GPU_DRIVER, "vulkan");
		}
		const char* requested = preferred_render_driver;
#ifdef DEF_CLAUDE_TESTING
		// Debug-only override so a backend can be trialled without a rebuild: HB_RENDER_DRIVER=direct3d11
		// puts the old pick back, and an empty value hands the choice to SDL.
		if (const char* override_driver = SDL_getenv("HB_RENDER_DRIVER"); override_driver != nullptr)
		{
			requested = *override_driver == '\0' ? nullptr : override_driver;
		}
		// THE GPU VALIDATION LAYER, OPT-IN. It is what makes a silently-dropped draw explain itself - a custom
		// render state whose pipeline cannot be created reports success from every call a caller can check, and
		// only the layer names it. That made it worth having and it is worth keeping.
		//
		// But it is NOT free, and SDL says so itself: "Validation layers enabled, expect debug level
		// performance!". Left on by default it cost several times the frame rate (user report: ~600 fps down to
		// ~100). So it is behind HB_GPU_DEBUG=1 - on for the session that needs it, absent otherwise.
		//
		// The hint must be set BEFORE the renderer is created; it is read at creation.
		if (const char* gpu_debug = SDL_getenv("HB_GPU_DEBUG"); gpu_debug != nullptr && *gpu_debug == '1')
		{
			SDL_SetHint(SDL_HINT_RENDER_GPU_DEBUG, "1");
			log::info("GPU validation layer requested (HB_GPU_DEBUG=1) - expect debug-level performance");
		}
		// SDL's own log stays routed into ours regardless: it costs nothing and a message printed to a log
		// nobody collects is the same as no message at all.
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
			auto* const device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
				SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
			if (device == nullptr)
			{
				// not a fault: every backend except `gpu` renders perfectly well and simply cannot take a
				// fragment shader, so this is a capability report rather than an error
				log::info("shader probe unavailable: backend '{}' exposes no GPU device", get_backend_name());
				m_probe_failed = true;
				return;
			}
			// Pick the blob whose format this device actually accepts, rather than assuming one. This is the
			// single place the OS-specific half of shaders lives: everything else - the source, the loading,
			// the render state - is identical on D3D12, Vulkan and Metal, and supporting another is adding a
			// row to light_probe_blobs rather than branching here.
			const SDL_GPUShaderFormat available = SDL_GetGPUShaderFormats(device);
			const shader_blob* chosen = nullptr;
			for (const shader_blob& blob : light_probe_blobs)
			{
				const SDL_GPUShaderFormat needed = blob.format == shader_format::dxil    ? SDL_GPU_SHADERFORMAT_DXIL
				                                   : blob.format == shader_format::spirv ? SDL_GPU_SHADERFORMAT_SPIRV
				                                                                         : SDL_GPU_SHADERFORMAT_MSL;
				if ((available & needed) != 0)
				{
					chosen = &blob;
					break;
				}
			}
			if (chosen == nullptr)
			{
				// Not a failure of anything the player did, and not fatal: the game renders correctly without
				// custom shaders. It means no embedded blob matches this device - today that is any backend
				// other than D3D12, because only DXIL is compiled in.
				log::info("shader probe unavailable: no embedded blob matches device '{}'",
				          SDL_GetGPUDeviceDriver(device));
				m_probe_failed = true;
				return;
			}
			SDL_GPUShaderCreateInfo shader_info{};
			shader_info.code = chosen->code;
			shader_info.code_size = chosen->size;
			shader_info.entrypoint = "main";
			shader_info.format = chosen->format == shader_format::dxil    ? SDL_GPU_SHADERFORMAT_DXIL
			                     : chosen->format == shader_format::spirv ? SDL_GPU_SHADERFORMAT_SPIRV
			                                                              : SDL_GPU_SHADERFORMAT_MSL;
			shader_info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
			// one sampler: the sprite SDL is drawing, which the shader declares at t0/s0 space2. Additional
			// textures (the light field, later) arrive through the render state's sampler_bindings and count
			// here too - the number must match the shader's declarations exactly or creation fails.
			shader_info.num_samplers = 1;
			m_probe_shader = SDL_CreateGPUShader(device, &shader_info);
			if (m_probe_shader == nullptr)
			{
				log::warning("shader probe: SDL_CreateGPUShader failed: {}", SDL_GetError());
				m_probe_failed = true;
				return;
			}
			SDL_GPURenderStateCreateInfo state_info{};
			state_info.fragment_shader = m_probe_shader;
			m_probe_state = SDL_CreateGPURenderState(m_renderer, &state_info);
			if (m_probe_state == nullptr)
			{
				log::warning("shader probe: SDL_CreateGPURenderState failed: {}", SDL_GetError());
				m_probe_failed = true;
				return;
			}
			log::info("shader probe ready: {} bytes of {} on '{}'", chosen->size,
			          chosen->format == shader_format::dxil    ? "DXIL"
			          : chosen->format == shader_format::spirv ? "SPIR-V"
			                                                   : "MSL",
			          get_backend_name());
		}
		if (!SDL_SetGPURenderState(m_renderer, m_probe_state))
		{
			log::warning("shader probe: SDL_SetGPURenderState failed: {}", SDL_GetError());
			m_probe_failed = true;
		}
	}

	void sdl_renderer::log_backend_capabilities()
	{
		// Every backend claims to be a renderer; they do not all support the same things, and the ones this
		// client depends on are exactly the ones that vary. Probe them at startup and say so, because the
		// alternative is discovering a backend cannot do custom blends by noticing the lighting looks wrong
		// three maps into a session. This also makes a backend swap (HB_RENDER_DRIVER) answerable from the
		// log rather than by eye.
		//
		// Worth knowing: the OFFSCREEN video driver selects the SOFTWARE renderer, so any headless capture
		// is testing a different backend from the one a player runs.
		constexpr int probe_pixels = 4;
		SDL_Texture* probe_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
		                                              SDL_TEXTUREACCESS_TARGET, probe_pixels, probe_pixels);
		const bool render_target_ok = probe_target != nullptr && SDL_SetRenderTarget(m_renderer, probe_target);
		SDL_SetRenderTarget(m_renderer, nullptr);

		// a scratch texture to hang blend modes on - SDL only reports whether a blend is supported when it is
		// actually applied to something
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

		const auto yes_no = [](bool value) { return value ? "yes" : "NO"; };
		log::info("renderer capabilities: render target {} | blend max {} | blend screen {} | blend alpha-mult {}",
		          yes_no(render_target_ok), yes_no(blend_supported(max_blend)),
		          yes_no(blend_supported(screen_blend)), yes_no(blend_supported(alpha_mult_blend)));
		// A fragment shader can only be attached where SDL exposes a GPU device behind the renderer, which is
		// what decides whether per-pixel lighting is available at all - see .claude/design/plans/partial/lighting-rework.md.
		// SDL_CreateGPURenderState needs an SDL_GPUShader, which needs the device the GPU-backed renderer
		// exposes through this property. A backend that does not publish one cannot take a fragment shader.
		auto* gpu_device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
			SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
		log::info("renderer shader support (SDL_GPURenderState): {}", yes_no(gpu_device != nullptr));
		if (gpu_device != nullptr)
		{
			// WHICH shader blob to compile is decided here and nowhere else: SDL takes precompiled bytecode,
			// not source, and the accepted formats depend on the API the GPU device actually opened. Log the
			// mask so the build step targets what this machine runs rather than what the docs list.
			const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(gpu_device);
			std::string format_names;
			const auto note_format = [&](SDL_GPUShaderFormat flag, const char* name)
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
			log::info("gpu device: driver '{}', shader formats: {}", SDL_GetGPUDeviceDriver(gpu_device),
			          format_names.empty() ? "none" : format_names);
			// VSYNC on a GPU backend is a swapchain PRESENT MODE, not a flag, and an unsupported mode falls
			// back to vsync silently - which reads as "the vsync setting does nothing" while SDL cheerfully
			// reports the value you asked for. Report what the swapchain can actually do, so an uncapped
			// frame rate that stays pinned to the refresh rate is explained rather than mysterious. On D3D12,
			// IMMEDIATE additionally needs a tearing-capable swapchain, so support here is not guaranteed.
			SDL_Window* const swapchain_window = SDL_GetRenderWindow(m_renderer);
			if (swapchain_window != nullptr)
			{
				log::info("gpu present modes: vsync {} | immediate {} | mailbox {}",
				          yes_no(SDL_WindowSupportsGPUPresentMode(gpu_device, swapchain_window,
				                                                  SDL_GPU_PRESENTMODE_VSYNC)),
				          yes_no(SDL_WindowSupportsGPUPresentMode(gpu_device, swapchain_window,
				                                                  SDL_GPU_PRESENTMODE_IMMEDIATE)),
				          yes_no(SDL_WindowSupportsGPUPresentMode(gpu_device, swapchain_window,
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
		const int wanted_vsync = settings.vsync ? 1 : SDL_RENDERER_VSYNC_DISABLED;
		if (!SDL_SetRenderVSync(m_renderer, wanted_vsync))
		{
			log::warning("vsync set failed: {}", SDL_GetError());
		}
		// Read it BACK rather than trusting the set. A backend can accept the call and ignore it - on a GPU
		// backend vsync is a swapchain present mode rather than a flag, so "returned true" is not evidence it
		// took. Only log a mismatch, so this stays quiet when it works.
		int actual_vsync = 0;
		if (SDL_GetRenderVSync(m_renderer, &actual_vsync) && actual_vsync != wanted_vsync)
		{
			log::warning("vsync requested {} but backend '{}' reports {}", wanted_vsync,
			             SDL_GetRendererName(m_renderer), actual_vsync);
		}

		// A minimized (or otherwise zero-area) window reports a 0x0 drawable here. Recreating the GPU
		// swapchain's present mode/composition against that size crashed inside the NVIDIA Vulkan/OpenGL
		// driver (nvoglv64.dll, integer divide-by-zero - measured 2026-09-10 launching with
		// `-WindowStyle Minimized`, before this guard existed). Nothing below this point needs to run while
		// there is nothing to present to: the app loop's own output-size check re-invokes apply_settings the
		// moment the window has a real size again (application.cpp), and this guard also covers the
		// constructor's call (a window that starts minimized would otherwise hit this on the very first frame).
		int probe_w = 0, probe_h = 0;
		SDL_GetRenderOutputSize(m_renderer, &probe_w, &probe_h);
		if (probe_w <= 0 || probe_h <= 0)
		{
			return;
		}

		// ...and on a GPU backend, set the swapchain PRESENT MODE ourselves, because the call above does not
		// reach it. Measured on the D3D12 device: SDL_SetRenderVSync returns true and reads back the value it
		// was given, while the swapchain keeps presenting on vblank - so the frame rate stays pinned to the
		// refresh rate with vsync off and the FPS cap set to uncapped, and nothing anywhere reports a problem.
		// The swapchain does support IMMEDIATE and MAILBOX here; it simply was never told to use one.
		auto* const vsync_device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
			SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
		SDL_Window* const vsync_window = SDL_GetRenderWindow(m_renderer);
		if (vsync_device != nullptr && vsync_window != nullptr)
		{
			// IMMEDIATE rather than MAILBOX for the off case: uncapped means uncapped, and MAILBOX would
			// still pace to the display while merely dropping the wait.
			const SDL_GPUPresentMode wanted_mode =
				settings.vsync ? SDL_GPU_PRESENTMODE_VSYNC : SDL_GPU_PRESENTMODE_IMMEDIATE;
			// VSYNC is the one mode a swapchain must always support, so this only ever falls back for the
			// uncapped case - and then the cap is real rather than silent.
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
		}

		// The scaling FILTER changes only HOW the world is sampled (the scale mode below: sharp-bilinear vs
		// nearest), never the presentation GEOMETRY. The presentation is always aspect-correct: the UI + menus
		// letterbox (and fill the window in-game via apply_ui_present), and the world follows the ASPECT setting -
		// stretch fills the whole output behind the 4:3 UI, letterbox keeps it 4:3. (Previously the integer
		// filter forced the UI into an integer-scaled, centred, letterboxed box while the stretched world filled
		// the window, so the action bar / minimap / FPS sat inset from the window edges they anchor to.)
		m_presentation_mode = static_cast<int>(SDL_LOGICAL_PRESENTATION_LETTERBOX);
		// "Windowed implies stretch" is enforced HERE, at the one place the aspect is consumed: a window is
		// exactly its chosen resolution, so there is nothing to letterbox. It used to be enforced by
		// overwriting the STORED aspect (at load and on every display commit), which meant a single windowed
		// session permanently destroyed the player's fullscreen letterbox pick. Deciding it at the consumer
		// leaves the stored preference intact for the next time they go fullscreen.
		const bool world_fills_output =
			settings.aspect == aspect_mode::stretch || settings.mode == window_mode::windowed;
		m_world_presentation_mode = static_cast<int>(world_fills_output
		                                                 ? SDL_LOGICAL_PRESENTATION_STRETCH
		                                                 : SDL_LOGICAL_PRESENTATION_LETTERBOX);
		// compute the UI logical width + apply the UI presentation for the current output, aspect, and the
		// per-screen FILL mode (set_ui_fill): an in-game (fill) screen under stretch fills the window; menus
		// and any letterboxed world keep the classic 640 (4:3), auto-centred by the letterbox present.
		apply_ui_present();

		// the resulting on-window content rect gives the true scale (output px per logical px). Fonts bake
		// at the LARGER of the two axis ratios so neither axis is under-sampled (blurred): for LETTERBOX /
		// INTEGER_SCALE the ratios are equal; for STRETCH on a non-4:3 output the larger axis is then 1:1
		// crisp and the smaller axis is downsampled (still crisp, not soft).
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

		// magnify filter for the world target. ANTI-ALIASING on -> LINEAR (full bilinear: the softened look);
		// otherwise PIXELART (SDL sharp-bilinear) - sharp at any scale and honoring the sub-pixel scroll so
		// motion stays smooth. Both honor the sub-pixel offset, so the scroll never needs snapping.
		const SDL_ScaleMode world_mode = settings.antialiasing ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART;
		m_world_scale_mode = static_cast<int>(world_mode);
		update_world_scale_mode();

		const char* world_mode_name = world_mode == SDL_SCALEMODE_LINEAR ? "linear (AA)" : "pixelart";
		int output_w = 0, output_h = 0;
		SDL_GetRenderOutputSize(m_renderer, &output_w, &output_h);
		log::info("display: output {}x{}, logical {}x{}, scale {:.3f}, filter {}, backend {}", output_w,
		          output_h, m_logical_width, m_logical_height, m_logical_scale, world_mode_name,
		          get_backend_name()); // "gpu (direct3d12)" - the API under it matters as much as the backend
	}

	void sdl_renderer::apply_ui_present()
	{
		// the UI logical view is m_logical_height (480) tall. It is as wide as the screen aspect - so the UI
		// FILLS the window and scales UNIFORMLY (square pixels, never stretched) - ONLY for a fill-mode screen
		// (in-game) under the stretch aspect. Otherwise it stays the classic 640 (4:3), which the letterbox
		// present centres in the window: menus, dialogs, and any letterboxed world.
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

	namespace
	{

		// The window sizes we offer, as a CURATED list rather than whatever the adapter enumerates. A raw
		// enumeration is both too long and full of oddities nobody wants to play at (1176x664, 1280x600), and
		// on a remote session it collapses to a single entry. These are the standard sizes in the three shapes
		// this game is laid out for - 4:3 (the authentic view), 16:9, and ultrawide - and the list is capped at
		// the desktop's own resolution, since a window larger than the desktop is not useful.
		struct offered_resolution
		{
			int width;
			int height;
		};
		constexpr std::array<offered_resolution, 24> offered_resolutions{{
			// 4:3
			{640, 480}, {800, 600}, {1024, 768}, {1152, 864}, {1280, 960}, {1400, 1050}, {1600, 1200}, {1920, 1440},
			// 16:9
			{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800}, {3840, 2160},
			// 21:9 and 32:9 ultrawide
			{2560, 1080}, {3440, 1440}, {3840, 1600}, {5120, 2160}, {3840, 1080}, {5120, 1440}, {7680, 2160},
			// 16:10, the one non-listed shape common enough on laptops to be worth offering
			{1280, 800}, {1920, 1200},
		}};

		// The render rates we offer, curated: the rates games and monitors actually use, from film cadence up
		// to the fastest panels. The display's own native rates are UNIONED with these at query time, so an
		// unusual panel is covered too. 0 (uncapped) is added separately by the caller as the first option.
		constexpr std::array<int, 19> offered_refresh_rates{
			{24, 30, 48, 50, 60, 70, 75, 80, 85, 90, 100, 120, 144, 165, 180, 200, 240, 300, 360}};

	} // namespace

	std::vector<std::pair<int, int>> sdl_renderer::supported_resolutions() const
	{
		SDL_Window* win = SDL_GetRenderWindow(m_renderer);
		const SDL_DisplayID display = (win != nullptr) ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay();
		// cap at the DESKTOP size, not at the largest fullscreen mode: windowed is the common case and a
		// window bigger than the desktop cannot be seen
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
			if (size.width < m_logical_width || size.height < m_logical_height) continue;
			if (size.width > max_w || size.height > max_h) continue;
			if (std::find(out.begin(), out.end(), std::pair{size.width, size.height}) == out.end())
			{
				out.emplace_back(size.width, size.height);
			}
		}
		// always offer the native 640x480 logical resolution, and the desktop's exact size when it is not
		// one of the standard shapes (so a native-resolution window is always reachable)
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
		// The GAME's render rate, not a display mode - so the monitor does not bound it (rendering at 240
		// on a 60Hz panel is a legitimate thing to ask for, and the OS owns the panel's own rate either
		// way). The display is queried ONLY to ADD rates it natively reports that our curated list misses,
		// so an unusual panel's rate is still offered.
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
			// effectively unreachable (valid renderer + stack out-params), but never mask a failure as a
			// valid coordinate - log and fall back to the clamped raw window position below
			log::warning("window_to_logical: coordinate transform failed: {}", SDL_GetError());
		}
		// clamp to the last valid pixel index (0..dim-1), not the dimension itself, so a far-edge click
		// can never yield an out-of-range logical coordinate. The UI view is ui_width() wide, so this spans the
		// whole window (no 4:3 clamp) when the UI fills.
		logical_x = std::clamp(static_cast<int>(std::lround(fx)), 0, m_ui_width - 1);
		logical_y = std::clamp(static_cast<int>(std::lround(fy)), 0, m_logical_height - 1);
	}

	void sdl_renderer::output_to_logical(int output_x, int output_y, int& logical_x, int& logical_y) const
	{
		// A screenshot is captured at the render OUTPUT resolution, so its pixels are output pixels, not window
		// points. The on-output content rect (output pixels) is where the ui_width x logical_height view lands
		// after presentation: it fills the output under STRETCH and centres a smaller rect under letterbox /
		// integer scaling. Mapping through it turns a screenshot pixel into a logical point correctly under
		// high-DPI (output px != window points) AND letterboxing - unlike window_to_logical, which takes window
		// points and mis-scales a screenshot pixel whenever the two differ.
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
		// The UI and the world now share the same fit: both fill the output when the aspect is stretch, both
		// letterbox otherwise. So the mouse maps by the pure WIDTH RATIO - the UI view is m_ui_width wide, the
		// world view is m_logical_width (640) wide, and both cover the same output. This is an identity when
		// m_ui_width == m_logical_width (a 4:3 window, or Borderless-letterbox). The vertical is 1:1 (both 480
		// tall). The camera zoom is applied downstream from this 640x480 world coordinate.
		const int wide = m_ui_width > 0 ? m_ui_width : m_logical_width;
		world_x = std::clamp(
		    static_cast<int>(std::lround(static_cast<double>(ui_x) * m_logical_width / wide)), 0, m_logical_width - 1);
		world_y = std::clamp(ui_y, 0, m_logical_height - 1);
	}

	void sdl_renderer::enter_output_space()
	{
		// Anything already queued was recorded against the CURRENT presentation, so it has to be submitted
		// before the presentation changes underneath it. The D3D11 backend applied a presentation change
		// immediately and forgave the omission; the GPU backend BATCHES, so without the flush the queued
		// draws take the new mapping and a full-window overlay comes out letterboxed and centred instead of
		// covering the output - which is exactly how this surfaced (screen transitions, after the switch).
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_logical_width, m_logical_height,
		                                 SDL_LOGICAL_PRESENTATION_DISABLED);
	}

	void sdl_renderer::leave_output_space()
	{
		// same reason in reverse: the output-space draws must be submitted while output space still applies
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_ui_width, m_logical_height,
		                                 static_cast<SDL_RendererLogicalPresentation>(m_presentation_mode));
	}

	void sdl_renderer::fill_output(const color& fill)
	{
		// drop to physical pixels so the fill covers the whole window, including letterbox bars, then
		// restore the presentation immediately (well before present / the next event poll).
		enter_output_space();
		int w = 0, h = 0;
		SDL_GetRenderOutputSize(m_renderer, &w, &h);
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
		const SDL_FRect dest{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)};
		SDL_RenderFillRect(m_renderer, &dest);
		leave_output_space();
	}

	void sdl_renderer::begin_overlay()
	{
		// drop to physical pixels so an overlay draws across the whole window, never clipped to the 4:3 view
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
		// the live mouse in window points -> output pixels (handles high-DPI, where points != pixels), so the
		// cursor tracks the true mouse anywhere in the window, including the side strips outside the 4:3 view
		float mouse_x = 0.0f, mouse_y = 0.0f;
		SDL_GetMouseState(&mouse_x, &mouse_y);
		const float to_pixels_x = static_cast<float>(out_w) / static_cast<float>(win_w);
		const float to_pixels_y = static_cast<float>(out_h) / static_cast<float>(win_h);
		// size the cursor by the UI letterbox scale (content height / logical height) so it stays the same
		// on-screen size it would be over the 4:3 interface, rather than the raw output scale
		SDL_FRect content{};
		float scale = static_cast<float>(out_h) / static_cast<float>(m_logical_height);
		if (SDL_GetRenderLogicalPresentationRect(m_renderer, &content) && content.h > 0.0f)
		{
			scale = content.h / static_cast<float>(m_logical_height);
		}
		out.width = static_cast<int>(std::lround(static_cast<float>(logical_w) * user_scale * scale));
		out.height = static_cast<int>(std::lround(static_cast<float>(logical_h) * user_scale * scale));
		out.x = static_cast<int>(std::lround(mouse_x * to_pixels_x));
		out.y = static_cast<int>(std::lround(mouse_y * to_pixels_y));
		return true;
	}

	sdl_renderer::~sdl_renderer()
	{
		// the depth shader's GPU objects, before the renderer that owns their device goes. The render state is
		// renderer-scoped; the shader and sampler belong to the device the renderer exposes.
		if (m_depth_state != nullptr)
		{
			SDL_DestroyGPURenderState(m_depth_state);
		}
#ifdef DEF_CLAUDE_TESTING
		// THE PROBE'S PAIR TOO. This block was extended for the depth trio and the probe sitting directly above
		// them in the header was missed, so a Debug session that ever enabled the probe leaked a shader and a
		// render state for the renderer's whole life and then outlived the device they belong to. Same shape as
		// the depth objects: the state is renderer-scoped, the shader belongs to the device.
		if (m_probe_state != nullptr)
		{
			SDL_DestroyGPURenderState(m_probe_state);
		}
#endif
		if (auto* const device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
				SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
		    device != nullptr)
		{
			if (m_depth_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_depth_shader);
			}
			if (m_depth_gpu_sampler != nullptr)
			{
				SDL_ReleaseGPUSampler(device, m_depth_gpu_sampler);
			}
#ifdef DEF_CLAUDE_TESTING
			if (m_probe_shader != nullptr)
			{
				SDL_ReleaseGPUShader(device, m_probe_shader);
			}
#endif
		}
		if (m_world_target != nullptr)
		{
			SDL_DestroyTexture(m_world_target);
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
		if (m_depth_target != nullptr)
		{
			SDL_DestroyTexture(m_depth_target);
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
		SDL_RenderClear(m_renderer);
	}

	void sdl_renderer::present()
	{
		// A DEPTH-COMPARE STATE MUST NOT CROSS A FRAME BOUNDARY. Nothing today leaks one - end_depth_lit always
		// runs - but the only reason is that no early return, `continue` or exception exists between the two
		// calls in the emitter loop, which is a property of code somebody else maintains rather than a
		// guarantee. A state left bound applies its fragment shader to EVERY draw that follows, so the next
		// frame's world, its light pools and the entire UI would go through the occlusion compare.
		//
		// Guarded on the flag rather than clearing unconditionally, because SDL_SetGPURenderState is
		// unsupported on every backend but `gpu` and would set an SDL error string every single frame there.
		if (m_depth_state_bound)
		{
			log::warning("depth-aware light state was still bound at present - an unbalanced begin_depth_lit");
			SDL_SetGPURenderState(m_renderer, nullptr);
			m_depth_state_bound = false;
		}
		SDL_RenderPresent(m_renderer);
	}

	void sdl_renderer::begin_world_layer(int view_width, int view_height)
	{
		// remember the requested view size so end_world_layer knows whether the world is zoomed out
		// (view larger than the 640x480 logical UI space) and must composite at its own presentation size.
		m_world_view_w = view_width;
		m_world_view_h = view_height;
		const int want_w = view_width + world_layer_margin;
		const int want_h = view_height + world_layer_margin;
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
			// the chosen magnify filter (NEAREST at integer scale, PIXELART for sharp fractional fill)
			// also smoothly honors the sub-pixel composite offset; opaque since the layer covers the view.
			SDL_SetTextureScaleMode(m_world_target, static_cast<SDL_ScaleMode>(m_world_scale_mode));
			SDL_SetTextureBlendMode(m_world_target, SDL_BLENDMODE_NONE);
		}
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("set world target failed: {}", SDL_GetError());
		}
	}

	void sdl_renderer::end_world_layer(float offset_x, float offset_y)
	{
		if (!SDL_SetRenderTarget(m_renderer, nullptr))
		{
			log::warning("reset render target failed: {}", SDL_GetError());
		}
		if (m_world_target == nullptr)
		{
			return; // target creation failed earlier; the world drew straight to the window
		}
		// Composite the whole target to the window shifted up-left by the (sub-pixel) remainder. The
		// target was drawn on the floored integer grid; under the logical-presentation magnify this single
		// blit both scales to the window (via the target's scale mode) and applies the smooth-scroll shift.
		const SDL_FRect dest{-offset_x, -offset_y,
		                     static_cast<float>(m_world_target_w), static_cast<float>(m_world_target_h)};
		// Present the world at its OWN view size, in the WORLD aspect: stretch fills the whole output
		// ("widescreen") while letterbox/integer keeps it 4:3 - this is how the aspect setting reaches ONLY the
		// world. SDL computes the fit (and applies the sub-pixel shift) from the view, avoiding a lossy
		// downscale through the 640x480 bottleneck at FAR zoom. Then restore the UI presentation (always
		// aspect-correct) so the HUD pass and the next frame's mouse mapping draw undistorted on top - even at
		// NEAR zoom (view == logical), so a stretched world fills the output behind the 4:3 HUD.
		const auto world_mode = static_cast<SDL_RendererLogicalPresentation>(m_world_presentation_mode);
		const auto ui_mode = static_cast<SDL_RendererLogicalPresentation>(m_presentation_mode);
		// The flushes bracket the presentation swap for the same reason enter/leave_output_space do: a
		// batching backend records draws against whatever presentation is live when they are SUBMITTED, not
		// when they are issued, so the world composite has to be submitted while the WORLD presentation still
		// applies. Without them the world texture can take the UI mapping and land at the wrong size.
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_world_view_w, m_world_view_h, world_mode);
		SDL_RenderTexture(m_renderer, m_world_target, nullptr, &dest);
		SDL_FlushRenderer(m_renderer);
		SDL_SetRenderLogicalPresentation(m_renderer, m_ui_width, m_logical_height, ui_mode);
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
			SDL_SetTextureScaleMode(m_light_target, SDL_SCALEMODE_NEAREST); // composited 1:1, never scaled
		}
		if (!SDL_SetRenderTarget(m_renderer, m_light_target))
		{
			log::warning("set light target failed: {}", SDL_GetError());
			return; // m_light_layer_active stays false, so end will not composite a stale buffer
		}
		// BLACK = no light at all. Every source ADDS from here - the sun and the moon through add_light_fill,
		// then the pools - so a frame with no emitters composites to black instead of to a lit scene. That is
		// the inversion: the sun can only be occluded once it is a contributor rather than the value this
		// clear used to carry.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, light_layer_dark_level, light_layer_dark_level,
		                       light_layer_dark_level, light_layer_opaque);
		SDL_RenderClear(m_renderer);
		m_light_layer_active = true;
	}

	void sdl_renderer::add_light_fill(const color& fill)
	{
		// only meaningful while the LIGHT BUFFER is the target, and this is the one draw in the whole light
		// pass that has to say so. A failed begin already sends the cloud shadows, every pool and every halo
		// onto the WORLD target - a degradation the pass has always had - but those are local glows over a
		// scene, whereas an unguarded full-view ADD of the sun would wash the entire frame to white. The
		// guard buys parity with the existing degradation, not a new safety net: the ambient used to arrive
		// as begin's own clear and could not be misdirected at all. The second test keeps a full-view fill
		// out of the pool scratch, where end_light_merge's single ADD would smear it over every pixel of the
		// layer instead of laying it down once.
		if (!m_light_layer_active || m_light_merge_active)
		{
			return;
		}
		if (fill.r == light_layer_dark_level && fill.g == light_layer_dark_level &&
		    fill.b == light_layer_dark_level)
		{
			return; // adding nothing IS nothing: the common case at both ends of the cycle (no moon at noon)
		}
		// ADD is (SRC_ALPHA, ONE) on colour and (ZERO, ONE) on alpha, so a fully opaque draw adds the fill's
		// exact 8-bit level and leaves dstA alone - which is what keeps the MUL composite a pure multiply.
		// fill.a is deliberately unused: intensity belongs pre-scaled in the RGB (see light_source's fills),
		// because a lower draw alpha would silently scale the contribution instead.
		// A null rect covers the whole target INCLUDING the world layer's smooth-scroll margin, so no unlit
		// fringe can slide into view when that composite shifts sub-pixel. Note the asymmetry with the clear
		// this replaced: a clear ignores the viewport and the clip, a fill honours both. It reaches every
		// pixel only because a render target carries its own view with no logical presentation and nothing
		// inside the light layer sets a viewport or pushes a clip - a future clipped world pass would
		// letterbox the sun without a word.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_ADD);
		SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, light_layer_opaque);
		SDL_RenderFillRect(m_renderer, nullptr);
		// back to the mode both light-scope openers leave behind. Nothing in this file would break today if
		// ADD leaked (the two unguarded draw-colour sites are SDL_RenderClear, which ignores the draw blend
		// mode), but the light path's invariant is that a scope hands back NONE, and a leaked blend mode is
		// the kind of thing that only becomes a bug once someone adds an unrelated draw.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
	}

	void sdl_renderer::end_light_layer()
	{
		// composite only a buffer this frame's begin actually redirected into and cleared - without the
		// flag, a failed begin would MUL a stale (or never-cleared) buffer over the world
		if (!m_light_layer_active)
		{
			return;
		}
		m_light_layer_active = false;
		// back to the world layer, then MULTIPLY the light buffer over it: world * light. A white field is
		// an exact no-op; darkness scales the scene's own colors, preserving contrast (no gray fog).
		if (!SDL_SetRenderTarget(m_renderer, m_world_target))
		{
			log::warning("restore world target failed: {}", SDL_GetError());
			return;
		}
		SDL_SetTextureBlendMode(m_light_target, SDL_BLENDMODE_MUL);
		SDL_RenderTexture(m_renderer, m_light_target, nullptr, nullptr);
	}

	void sdl_renderer::begin_overexpose_layer()
	{
		// mirrors the world target for a 1:1 composite, exactly as the light buffer does
		if (m_world_target == nullptr)
		{
			return; // no world layer to over-expose (its creation failed); draws fall through harmlessly
		}
		// REFUSE AN ILLEGAL NESTING, which every sibling scope already does and this one did not. Its only legal
		// position is directly inside the world layer, AFTER end_light_layer has put the multiply down - that is
		// what "added on top of a finished, already-lit frame" means, and it is why end composites onto the
		// world target. Opened inside the light layer, a merge or a mask instead, it used to move drawing off
		// that scope's buffer without a word and then hand it back to the world target, dropping the scope it
		// interrupted onto the wrong surface mid-pass. It is also not self-nestable: one buffer, one clear.
		if (m_light_layer_active || m_light_merge_active || m_shadow_mask_active || m_depth_active
		    || m_overexpose_active)
		{
			log::warning("over-expose layer opened inside another render scope - ignored");
			return; // m_overexpose_active stays as it was, so no composite is invented
		}
		if (m_overexpose_target == nullptr || m_overexpose_w != m_world_target_w
		    || m_overexpose_h != m_world_target_h)
		{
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
			SDL_SetTextureScaleMode(m_overexpose_target, SDL_SCALEMODE_NEAREST); // composited 1:1, never scaled
		}
		// remember what to hand drawing back to, the way the depth stamp does, instead of end assuming the world
		// target. The guard above means that IS the world target today; recording it keeps the restore a fact.
		m_overexpose_return = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_overexpose_target))
		{
			log::warning("set over-expose target failed: {}", SDL_GetError());
			m_overexpose_return = nullptr;
			return; // m_overexpose_active stays false, so end will not composite a stale buffer
		}
		// BLACK = nothing over-exposed. Only what is actually drawn here can push a pixel past its painted
		// value, so an empty layer must add exactly zero - which is true of black at FULL ALPHA, because the
		// ADD composite carries srcRGB * srcA. Leave dstA alone for the same reason the light layer does.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, light_layer_dark_level, light_layer_dark_level,
		                       light_layer_dark_level, light_layer_opaque);
		SDL_RenderClear(m_renderer);
		m_overexpose_active = true;
	}

	void sdl_renderer::end_overexpose_layer()
	{
		// same guard as the light layer: only composite a buffer this frame's begin actually cleared, or a
		// failed begin would ADD stale highlights over the world
		if (!m_overexpose_active)
		{
			return;
		}
		m_overexpose_active = false;
		// back to whatever this scope opened over, then ADD: the multiply has already landed, so this is the one
		// composite that can drive a pixel past its own painted colour. Black adds nothing, which is what makes
		// an empty layer a true no-op. The saved target and the world target are the same surface in the only
		// nesting begin allows, so the composite still lands on the world - the difference is that the restore
		// no longer HARD-CODES that and cannot silently redirect a scope it was opened inside of.
		SDL_Texture* const restore_to = m_overexpose_return;
		m_overexpose_return = nullptr;
		if (!SDL_SetRenderTarget(m_renderer, restore_to))
		{
			log::warning("restore target after over-expose layer failed: {}", SDL_GetError());
			return;
		}
		SDL_SetTextureBlendMode(m_overexpose_target, SDL_BLENDMODE_ADD);
		SDL_RenderTexture(m_renderer, m_overexpose_target, nullptr, nullptr);
	}

	// TRUE IF AND ONLY IF THE DEPTH BUFFER IS NOW THE RENDER TARGET - the difference between a degradation and a
	// corrupted frame. Every FAILURE exit below leaves the caller's target exactly as it found it, while the
	// stamp that follows draws a screenful of encoded red/green silhouettes into whatever is bound; as a void
	// this said "carry on" on precisely the paths where carrying on paints the depth field over the visible
	// world, immediately before the sprites go down over it. The lights always degraded correctly - m_depth_valid
	// goes false on those same paths and begin_depth_lit refuses on it - but the frame did not. Callers rely on
	// both halves of the biconditional: false means nothing was bound and there is nothing to hand back, true
	// means end_depth_stamp has a restore to do.
	bool sdl_renderer::begin_depth_stamp()
	{
		if (m_world_target == nullptr)
		{
			// INVALIDATE ON THIS PATH TOO. It is the one failure exit that used to leave m_depth_valid alone,
			// which made the promise above ("m_depth_valid goes false on those same paths") true of the other
			// two and false of this one. A frame that stamps successfully and is then followed by a frame whose
			// world target is gone would otherwise leave the flag TRUE over a buffer describing the previous
			// view - so begin_depth_lit would accept it and every light would compare against a stale depth
			// field rather than falling back to the unoccluded wash.
			m_depth_valid = false;
			return false; // no world layer to describe the depth of
		}
		if (m_depth_target == nullptr || m_depth_w != m_world_target_w || m_depth_h != m_world_target_h)
		{
			// THE STATE BINDS THIS TEXTURE, so a fresh one leaves it pointing at a destroyed handle. Dropped
			// HERE, where the texture actually changes, rather than re-derived per light: begin_depth_lit ran
			// two string-keyed SDL property lookups on EVERY emitter purely to notice this had happened, in a
			// loop that already costs a render-state bind per light.
			//
			// AND IT IS DROPPED FIRST, BEFORE THE DESTROY, which is the whole point of where these two lines
			// sit. They used to be the LAST thing in this block, below both the destroy and the create-failure
			// early return - so a create that failed took the texture with it and left the state alive, holding
			// a freed SDL_GPUTexture, all the way into the destructor. Nothing but the clause order of
			// begin_depth_lit's null test stood between that and a use-after-free, and that test is precisely
			// what the warm path is built to skip. A state can always be rebuilt; a freed handle cannot be
			// un-freed, so ordering the teardown this way makes the failure path safe by construction.
			if (m_depth_state != nullptr)
			{
				SDL_DestroyGPURenderState(m_depth_state);
				m_depth_state = nullptr;
				m_depth_state_bound = false;
			}
			// the replacement has not been cleared yet, and everything from here to the clear below can fail
			m_depth_valid = false;
			if (m_depth_target != nullptr)
			{
				SDL_DestroyTexture(m_depth_target);
				m_depth_target = nullptr;
			}
			m_depth_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
			                                   m_world_target_w, m_world_target_h);
			if (m_depth_target == nullptr)
			{
				log::error("depth stamp target {}x{} failed: {}", m_world_target_w, m_world_target_h,
				           SDL_GetError());
				return false; // non-fatal: lights simply keep washing the frame as they do today
			}
			m_depth_w = m_world_target_w;
			m_depth_h = m_world_target_h;
			// NEAREST is mandatory here, not a preference: this buffer holds an ENCODED NUMBER per pixel, and
			// a linear sample between two sort rows invents a row that nothing was drawn at.
			SDL_SetTextureScaleMode(m_depth_target, SDL_SCALEMODE_NEAREST);
		}
		// remember what to go back to, the same way the shadow mask does - this scope can open over the world
		// layer or over any other target, and it must not assume
		m_depth_return = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_depth_target))
		{
			log::warning("set depth target failed: {}", SDL_GetError());
			// AND THE BUFFER IS NOT VALID, which m_depth_active alone never said. A bind that fails right after
			// a recreate leaves a NON-NULL texture full of undefined VRAM, and begin_depth_lit's only test was
			// "is the pointer null" - which that texture passes. It would rebuild the state against it, return
			// true, and the compare would read occlusion coverage out of uninitialised memory, shredding every
			// occludable light into a fixed noise pattern. Worse, it could never recover: m_depth_w/h already
			// match the world target, so the recreate branch above never runs again for the life of the window.
			m_depth_valid = false;
			// and drop the saved target with it, the way the over-expose scope does: the member means "what an
			// OPEN scope owes a restore to", and no scope opened here
			m_depth_return = nullptr;
			return false; // m_depth_active stays false, and the caller's target is untouched
		}
		// TRANSPARENT = "no sprite stamped here", which the compare shader reads as "use the ground's own row,
		// computed from the pixel position". Clearing to a colour instead would claim every pixel is a sprite.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 0);
		// THE SCOPE IS OPEN FROM THE BIND, NOT FROM THE CLEAR, and that is why a failed clear still reports
		// success: the depth buffer is already the live target, so end_depth_stamp MUST run or the rest of the
		// frame draws into it. The two flags answer different questions - m_depth_active is "does this owe a
		// restore", m_depth_valid is "may the compare trust the contents" - and only the second is lost here.
		// The clear used to be issued unchecked with m_depth_valid set true underneath it, which asserted a
		// defined value in every pixel on the one path where that is false; the shader would then read coverage
		// out of uninitialised VRAM, the exact failure m_depth_valid exists to prevent.
		if (!SDL_RenderClear(m_renderer))
		{
			log::warning("clear depth stamp failed: {}", SDL_GetError());
			m_depth_valid = false;
		}
		else
		{
			// the buffer now holds a defined value in every pixel - the ONLY point at which that becomes true,
			// which is why the flag is set here and nowhere else
			m_depth_valid = true;
		}
		m_depth_active = true;
		return true;
	}

	void sdl_renderer::end_depth_stamp()
	{
		// SAFE AFTER A BEGIN THAT RETURNED FALSE, which is the contract renderer.h states: m_depth_active is set
		// only where the bind actually succeeded, so this leaves without touching the target instead of
		// "restoring" one that was never changed - and m_depth_return is null on exactly those paths anyway,
		// which would have sent drawing to the window.
		if (!m_depth_active)
		{
			return;
		}
		m_depth_active = false;
		// NOTHING IS COMPOSITED. The stamp is data for a later sampler, not an image to blend - the whole
		// point is that it never reaches the screen.
		if (!SDL_SetRenderTarget(m_renderer, m_depth_return))
		{
			log::warning("restore target after depth stamp failed: {}", SDL_GetError());
		}
		m_depth_return = nullptr;
		// NO FLUSH HERE. One was added on the theory that SDL could not know the light pass was about to sample
		// the texture it had just rendered to, so the transition would be missing. That theory was wrong - the
		// draws were being dropped by a D3D12 pipeline failure, not a resource state - and a forced flush every
		// frame is expensive enough to be felt (it was part of a ~600 fps to ~100 fps regression). SDL handles
		// the transition itself; do not put this back without a measurement showing it is needed.
	}

	bool sdl_renderer::depth_lit_available() const
	{
		// The three things that decide it, cheapest first. Deliberately NOT a test of whether this frame has a
		// stamp yet: a caller that skipped stamping on a false answer would remove the only thing that could
		// make the answer true. See the contract on renderer::depth_lit_available.
		if (m_depth_shader_failed)
		{
			return false; // already tried and could not; the latch is one-shot for exactly this
		}
		if (SDL_GetPointerProperty(SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER,
		                           nullptr)
		    == nullptr)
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
			// ONE line, at info: this is a machine's capability, not a fault of anything the player did. It has
			// to be said at all because the alternative symptom is a night with no lamps and a silent log.
			log::info("depth-aware light unavailable on backend '{}': SDL_GPU's D3D12 path cannot create a "
			          "graphics pipeline for a custom fragment shader and drops the draws while reporting "
			          "success, so local light falls back to the pre-shader wash",
			          backend);
		}
		return true;
	}

	bool sdl_renderer::begin_depth_lit(float light_row, float row_softness)
	{
		if (m_depth_shader_failed || m_depth_target == nullptr)
		{
			return false;
		}
		// THE BUFFER EXISTS IS NOT THE BUFFER IS USABLE. A depth target whose bind failed after a recreate is
		// non-null and full of undefined VRAM; taking it would feed the compare uninitialised coverage and cut
		// every occludable light to noise, permanently (see the note in begin_depth_stamp). Not latched into
		// m_depth_shader_failed, because unlike a backend limitation this one CAN clear itself: the next
		// successful stamp sets it true again.
		if (!m_depth_valid)
		{
			return false;
		}
		// THE READY PATH IS THE COMMON PATH, and it is the whole of the cost that matters here: this runs
		// once per emitter per frame, and a night scene declares a lot of emitters (every lamp, every lit
		// effect, up to six per tree for the fireflies). Everything below the state is built ONCE - the
		// device, the shader, the sampler, the binding - so a warm call is a uniform upload and a bind.
		if (m_depth_state != nullptr)
		{
			return set_depth_lit_uniforms(light_row, row_softness);
		}
		// REFUSE THE BACKENDS THAT LIE. Everything below here SUCCEEDS on SDL_GPU's D3D12 - the shader, the
		// sampler, the render state and the uniform upload all return true - and the draws are then dropped one
		// at a time inside SDL at pipeline creation, where no caller can see it. So the refusal cannot be based
		// on a return value; it has to happen before any of it, on the driver name, or the whole feature reports
		// itself working while the player gets a night with no lamps, no effect glow and no fireflies.
		//
		// Placed below the warm return and latched, so it costs NOTHING per emitter: the state only ever exists
		// because this test passed on the cold path, and a refusal latches m_depth_shader_failed so every later
		// call leaves at the first line of the function. A resize drops the state (begin_depth_stamp) and simply
		// re-runs this, which is correct - the driver has not changed and the check is idempotent.
		if (depth_lit_backend_blocked())
		{
			m_depth_shader_failed = true;
			return false;
		}
		auto* const device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
			SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr));
		if (device == nullptr)
		{
			// a capability report, not a fault: every backend but `gpu` renders fine and simply cannot take a
			// fragment shader, so lights keep washing the frame exactly as they did before this existed
			log::info("depth-aware light unavailable: backend '{}' exposes no GPU device", get_backend_name());
			m_depth_shader_failed = true;
			return false;
		}
		// the depth stamp's own GPU texture, which is what the shader samples at t1
		auto* const depth_gpu = static_cast<SDL_GPUTexture*>(SDL_GetPointerProperty(
			SDL_GetTextureProperties(m_depth_target), SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr));
		if (depth_gpu == nullptr)
		{
			log::warning("depth-aware light: the depth target exposes no GPU texture");
			m_depth_shader_failed = true;
			return false;
		}
		// THIS NEEDS THE VULKAN BACKEND, and that is why the renderer asks for one. SDL_GPU's D3D12 backend
		// cannot create a graphics pipeline for a custom fragment shader at all: measured 2026-07-30 with the
		// validation layer on (SDL_HINT_RENDER_GPU_DEBUG), every draw under a custom render state dies at
		//
		//     Could not create graphics pipeline state! Error Code: The parameter is incorrect. (0x80070057)
		//
		// and SDL then drops the draw while returning success from every call a caller can check - so the only
		// symptom is missing light. It is not about what this shader declares: every shape was tried, down to
		// the minimal one-sampler probe, and all failed identically. The same shader compiled to SPIR-V on
		// Vulkan creates its pipeline first time. An SDL maintainer has acknowledged a likely DX12 bug.
		//
		// The DXIL row stays in the table regardless: it costs nothing, and it is already correct for the day
		// that bug is fixed.
		if (m_depth_shader == nullptr)
		{
			// The bytecode is per-API but the HLSL is not, so supporting another backend is adding a row to
			// light_depth_blobs and nothing else.
			const SDL_GPUShaderFormat available = SDL_GetGPUShaderFormats(device);
			const shader_blob* chosen = nullptr;
			for (const shader_blob& blob : light_depth_blobs)
			{
				const SDL_GPUShaderFormat needed = blob.format == shader_format::dxil    ? SDL_GPU_SHADERFORMAT_DXIL
				                                   : blob.format == shader_format::spirv ? SDL_GPU_SHADERFORMAT_SPIRV
				                                                                         : SDL_GPU_SHADERFORMAT_MSL;
				if ((available & needed) != 0)
				{
					chosen = &blob;
					break;
				}
			}
			if (chosen == nullptr)
			{
				log::info("depth-aware light unavailable: no embedded blob matches device '{}'",
				          SDL_GetGPUDeviceDriver(device));
				m_depth_shader_failed = true;
				return false;
			}
			SDL_GPUShaderCreateInfo shader_info{};
			shader_info.code = chosen->code;
			shader_info.code_size = chosen->size;
			shader_info.entrypoint = "main";
			shader_info.format = chosen->format == shader_format::dxil    ? SDL_GPU_SHADERFORMAT_DXIL
			                     : chosen->format == shader_format::spirv ? SDL_GPU_SHADERFORMAT_SPIRV
			                                                              : SDL_GPU_SHADERFORMAT_MSL;
			shader_info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
			// TWO samplers: SDL's own sprite at t0, and the depth stamp this state binds at t1. The count must
			// match EXACTLY what is bound - SDL asserts "Missing fragment sampler binding!" when a shader
			// declares more than it is given, which is how a guess of four got caught. (SDL's three-slot
			// padding loop belongs to its YUV path and does not apply here.)
			shader_info.num_samplers = 2;
			// The shader declares its 16-byte block at b1, and uniform buffers bind at slots 0..n-1, so it must
			// be told about two even though it reads only the second.
			shader_info.num_uniform_buffers = 2;
			m_depth_shader = SDL_CreateGPUShader(device, &shader_info);
			if (m_depth_shader == nullptr)
			{
				log::warning("depth-aware light: SDL_CreateGPUShader failed: {}", SDL_GetError());
				m_depth_shader_failed = true;
				return false;
			}
			log::info("depth-aware light ready: {} bytes of {} on '{}'", chosen->size,
			          chosen->format == shader_format::dxil    ? "DXIL"
			          : chosen->format == shader_format::spirv ? "SPIR-V"
			                                                   : "MSL",
			          get_backend_name());
		}
		if (m_depth_gpu_sampler == nullptr)
		{
			// POINT filtering is mandatory: the stamp holds an encoded number, and a linear sample between two
			// rows invents a row nothing was drawn at. Clamped, so sampling at the very edge cannot wrap.
			SDL_GPUSamplerCreateInfo sampler_info{};
			sampler_info.min_filter = SDL_GPU_FILTER_NEAREST;
			sampler_info.mag_filter = SDL_GPU_FILTER_NEAREST;
			sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
			sampler_info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			sampler_info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			sampler_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
			m_depth_gpu_sampler = SDL_CreateGPUSampler(device, &sampler_info);
			if (m_depth_gpu_sampler == nullptr)
			{
				log::warning("depth-aware light: SDL_CreateGPUSampler failed: {}", SDL_GetError());
				m_depth_shader_failed = true;
				return false;
			}
		}
		{
			SDL_GPUTextureSamplerBinding binding{};
			binding.texture = depth_gpu;
			binding.sampler = m_depth_gpu_sampler;
			SDL_GPURenderStateCreateInfo state_info{};
			state_info.fragment_shader = m_depth_shader;
			state_info.num_sampler_bindings = 1;
			state_info.sampler_bindings = &binding;
			m_depth_state = SDL_CreateGPURenderState(m_renderer, &state_info);
			if (m_depth_state == nullptr)
			{
				log::warning("depth-aware light: SDL_CreateGPURenderState failed: {}", SDL_GetError());
				m_depth_shader_failed = true;
				return false;
			}
			// NOTHING IS RECORDED ABOUT WHICH TEXTURE THIS WAS BUILT AGAINST. There used to be a
			// m_depth_state_texture member here, from when the rebuild trigger was a per-emitter comparison
			// against the live depth texture; that trigger now lives in begin_depth_stamp, where the texture
			// actually changes, so the member became a write with no reader while its header comment still
			// advertised it as the live safety net. Both are gone.
		}
		return set_depth_lit_uniforms(light_row, row_softness);
	}

	bool sdl_renderer::set_depth_lit_uniforms(float light_row, float row_softness)
	{
		// the per-light constants. depth_texel turns a pixel position into a UV, which is how a screen-space
		// buffer is read from a shader whose own texcoord describes the glow quad rather than the world.
		const float params[4] = {1.0f / static_cast<float>(m_depth_w), 1.0f / static_cast<float>(m_depth_h),
		                         light_row, row_softness};
		// SLOT 1. SDL's renderer pushes its OWN fragment constants at slot 0 on every draw, so a custom state
		// using slot 0 does not get its data through - the shader reads SDL's colour-scale block instead and
		// the parameters arrive as nonsense. Nothing reports this; the light simply comes out wrong.
		if (!SDL_SetGPURenderStateFragmentUniforms(m_depth_state, 1, params, sizeof(params)))
		{
			log::warning("depth-aware light: fragment uniforms failed: {}", SDL_GetError());
			m_depth_shader_failed = true;
			return false;
		}
		if (!SDL_SetGPURenderState(m_renderer, m_depth_state))
		{
			log::warning("depth-aware light: SDL_SetGPURenderState failed: {}", SDL_GetError());
			m_depth_shader_failed = true;
			return false;
		}
		// the state is live on the renderer from here until end_depth_lit; present() sweeps it if that never
		// comes, so a compare shader can never be inherited by the next frame's world and UI
		m_depth_state_bound = true;
		return true;
	}

	void sdl_renderer::end_depth_lit()
	{
		// unconditional and cheap - SDL reads a null state as "use your own shaders". Leaving it bound would
		// put the depth compare on every draw that follows, including the UI.
		SDL_SetGPURenderState(m_renderer, nullptr);
		m_depth_state_bound = false;
	}

#ifdef DEF_CLAUDE_TESTING
	void sdl_renderer::debug_blit_depth()
	{
		if (m_depth_target == nullptr)
		{
			return;
		}
		// straight alpha blend, so the stamped footprints show over the world and the unstamped ground stays
		// visible underneath - which is what makes "did every sprite stamp?" answerable at a glance
		SDL_SetTextureBlendMode(m_depth_target, SDL_BLENDMODE_BLEND);
		SDL_RenderTexture(m_renderer, m_depth_target, nullptr, nullptr);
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
			SDL_SetTextureScaleMode(m_shadow_mask_target, SDL_SCALEMODE_NEAREST); // composited 1:1
		}
		// remember what to composite back onto: the light layer for the sky's shadows, the merge scratch for
		// a lamp's own. That choice is the difference between a shadow removing SOME light and removing THIS
		// light's contribution.
		m_shadow_mask_return = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_shadow_mask_target))
		{
			log::warning("set shadow mask target failed: {}", SDL_GetError());
			return;
		}
		// WHITE = nothing blocked. The composite is a MULTIPLY, so white is an exact identity and only what
		// is actually drawn here removes any light - the mirror image of the light layer's black start.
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
		SDL_RenderTexture(m_renderer, m_shadow_mask_target, nullptr, nullptr);
	}

	void sdl_renderer::begin_light_merge()
	{
		// the scratch one lamp's pool and its own shadow mask meet in (renderer.h, begin_light_merge);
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
				// the lamp's pool then draws straight onto the light layer, and begin_shadow_mask returns its
				// multiply there too - so that lamp's shadows darken the sky term and every other pool under
				// them instead of only its own light. Degraded, not corrupt - the scene stays readable and every
				// pool is still there, its shadows just too broad in what they take away.
				return;
			}
			m_light_merge_w = m_light_target_w;
			m_light_merge_h = m_light_target_h;
			SDL_SetTextureScaleMode(m_light_merge_target, SDL_SCALEMODE_NEAREST); // composited 1:1
		}
		if (!SDL_SetRenderTarget(m_renderer, m_light_merge_target))
		{
			log::warning("set light merge target failed: {}", SDL_GetError());
			return;
		}
		// black = "no local light": the lamp's pool is ADDED into it, the shadow mask then multiplies that pool
		// and nothing else, and the additive composite back onto the light layer leaves un-pooled pixels
		// untouched. Alpha stays opaque so the ADD carries RGB 1:1. The black start is what confines the mask:
		// the layer itself already holds the sun, the moon, the cloud shadows and every pool drawn before this
		// one, and a multiply there would darken all of them. (Were a screen or max merge ever wired back in,
		// black would also keep it hue-neutral - renderer.h, begin_light_merge, keeps that analysis.)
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
		// ONE additive blit: the lamp's pool, already masked by its own shadows, added onto the light layer -
		// the only place that pool meets the ambient and every other light
		SDL_SetTextureBlendMode(m_light_merge_target, SDL_BLENDMODE_ADD);
		SDL_RenderTexture(m_renderer, m_light_merge_target, nullptr, nullptr);
	}

	std::unique_ptr<texture> sdl_renderer::create_texture(const std::uint8_t* rgba_pixels, int width, int height,
	                                                      bool smooth)
	{
		SDL_Texture* native = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
		                                        SDL_TEXTUREACCESS_STATIC, width, height);
		if (native == nullptr)
		{
			throw std::runtime_error(std::format("SDL_CreateTexture {}x{} failed: {}", width, height, SDL_GetError()));
		}
		if (!SDL_UpdateTexture(native, nullptr, rgba_pixels, width * rgba_bytes))
		{
			SDL_DestroyTexture(native);
			throw std::runtime_error(std::format("SDL_UpdateTexture failed: {}", SDL_GetError()));
		}
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(native, smooth ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
		return std::make_unique<sdl_texture>(native);
	}

	void sdl_renderer::draw(const texture& source_texture, const rect& source, int dest_x, int dest_y)
	{
		draw_tinted(source_texture, source, dest_x, dest_y, color{255, 255, 255, 255});
	}

	void sdl_renderer::draw_scaled(const texture& source_texture, const rect& source, const rect& dest)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureColorMod(native, 255, 255, 255);
		SDL_SetTextureAlphaMod(native, 255);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest.x), static_cast<float>(dest.y),
		                    static_cast<float>(dest.width), static_cast<float>(dest.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
	}

	void sdl_renderer::draw_rotated(const texture& source_texture, const rect& source, const rect& dest,
	                                double angle_degrees)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureColorMod(native, 255, 255, 255);
		SDL_SetTextureAlphaMod(native, 255);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest.x), static_cast<float>(dest.y),
		                    static_cast<float>(dest.width), static_cast<float>(dest.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		// center = nullptr rotates about the destination's center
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
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
	}

	void sdl_renderer::draw_tinted_additive(const texture& source_texture, const rect& source, int dest_x,
	                                        int dest_y, const color& tint)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_ADD);
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, tint.a);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest_x), static_cast<float>(dest_y),
		                    static_cast<float>(source.width), static_cast<float>(source.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::draw_tinted_subtractive(const texture& source_texture, const rect& source, int dest_x,
	                                           int dest_y, const color& tint)
	{
		// dst = dst - src * src_alpha, per channel, clamped at zero by the hardware.
		//
		// IT IS REV_SUBTRACT, NOT SUBTRACT, and the two are the opposite way round from what the names
		// suggest: SDL defines SDL_BLENDOPERATION_SUBTRACT as `src - dst` and REV_SUBTRACT as `dst - src`.
		// Composing the wrong one is not a subtle error - `src - dst` INVERTS the sprite (a cold offset came
		// out orange, a green one magenta) and, because a transparent source pixel contributes zero, it wipes
		// the whole blit rectangle to black around the art. Both were on screen before this comment existed.
		//
		// The SOURCE factor carries the coverage and the DESTINATION factor is ONE, so what lands is the tint
		// colour taken out of the framebuffer in proportion to how much of the pixel the texture covers - and
		// a fully transparent source leaves `dst - 0`, which is the untouched pixel.
		if (m_sub_blend == 0)
		{
			m_sub_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_REV_SUBTRACT,
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD));
		}
		SDL_Texture* native = to_sdl(source_texture).get_native();
		if (!SDL_SetTextureBlendMode(native, static_cast<SDL_BlendMode>(m_sub_blend)))
		{
			// NOTHING is drawn, deliberately. The texture would keep BLEND and stamp the tint OPAQUELY over the
			// sprite, which is not a weaker version of taking light out - it is a solid colour where the art
			// used to be. A status that loses half its treatment still reads as that status; one that gains a
			// flat silhouette reads as a rendering fault.
			if (!m_sub_blend_unsupported)
			{
				m_sub_blend_unsupported = true;
				log::warning("subtractive blend unsupported by '{}'; a status model's down-shift is skipped",
				             get_backend_name());
			}
			SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND);
			return;
		}
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, tint.a);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{static_cast<float>(dest_x), static_cast<float>(dest_y),
		                    static_cast<float>(source.width), static_cast<float>(source.height)};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h);
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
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
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
	}

	void sdl_renderer::draw_tinted_scaled_additive(const texture& source_texture, const rect& source,
	                                               float dest_x, float dest_y, float dest_width,
	                                               float dest_height, const color& tint, bool snap)
	{
		SDL_Texture* native = to_sdl(source_texture).get_native();
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_ADD);
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, tint.a);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{dest_x, dest_y, dest_width, dest_height};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h, snap); // glowing text smooth; HD chrome snaps
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::draw_tinted_scaled_max(const texture& source_texture, const rect& source,
	                                          float dest_x, float dest_y, float dest_width,
	                                          float dest_height, const color& tint)
	{
		// per-channel max(dst, src): overlapping light pools merge like bubbles instead of adding up.
		// MAXIMUM ignores the blend factors on every backend, so the source must arrive fully formed:
		// falloff in the texture's RGB, intensity pre-scaled into the tint (alpha plays no part).
		if (m_max_blend == 0)
		{
			m_max_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM, SDL_BLENDFACTOR_ONE,
			    SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_MAXIMUM));
		}
		SDL_Texture* native = to_sdl(source_texture).get_native();
		if (!SDL_SetTextureBlendMode(native, static_cast<SDL_BlendMode>(m_max_blend)))
		{
			// a backend without MIN/MAX custom blends (the software renderer): the set fails and the
			// texture keeps BLEND, which would stamp each pool opaquely over its neighbours. Degrade to
			// additive instead - overlaps brighten rather than merge, but nothing corrupts.
			if (!m_max_blend_unsupported)
			{
				m_max_blend_unsupported = true;
				log::warning("lighten blend unsupported by '{}'; light pools fall back to additive",
				             get_backend_name());
			}
			draw_tinted_scaled_additive(source_texture, source, dest_x, dest_y, dest_width, dest_height,
			                            color{tint.r, tint.g, tint.b, 255});
			return;
		}
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, 255);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{dest_x, dest_y, dest_width, dest_height};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h, false);
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::draw_tinted_scaled_screen(const texture& source_texture, const rect& source,
	                                             float dest_x, float dest_y, float dest_width,
	                                             float dest_height, const color& tint)
	{
		// screen: dst + src * (1 - dst). Bounded at full by construction, and commutative AND associative, so
		// overlapping light pools merge into one shape at a brightness between "one source" and "their sum"
		// regardless of draw order. The colour factors leave no room for a source-alpha term, so - exactly
		// like the max blend - the source must arrive fully formed: falloff in the texture's RGB, intensity
		// pre-scaled into the tint (alpha plays no part).
		//
		// The ALPHA half is SDL_BLENDMODE_ADD's (ZERO, ONE, ADD), which leaves dstA untouched. That is not a
		// detail: the buffers this draws into are cleared OPAQUE, and the composites that read them back -
		// end_light_merge's ADD (srcRGB * srcA) and end_light_layer's MUL (its dst term is 1 - srcA) - are
		// only correct while that alpha stays 255. ONE_MINUS_DST_COLOR must NOT be reused as the alpha
		// factor: SDL takes its FOURTH component there, which is (1 - dstA), so the blend would silently
		// depend on the very clear alpha it is meant to preserve.
		if (m_screen_blend == 0)
		{
			m_screen_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD,
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD));
		}
		SDL_Texture* native = to_sdl(source_texture).get_native();
		if (!SDL_SetTextureBlendMode(native, static_cast<SDL_BlendMode>(m_screen_blend)))
		{
			// a backend with no custom blends at all (the software renderer): the set fails and the texture
			// keeps BLEND, which would stamp each pool opaquely over its neighbours. Degrade to additive -
			// overlaps then over-brighten instead of merging, but nothing corrupts, and with a premultiplied
			// source srcA is 1 so ADD carries the falloff through unchanged.
			if (!m_screen_blend_unsupported)
			{
				m_screen_blend_unsupported = true;
				log::warning("screen blend unsupported by '{}'; light pools fall back to additive",
				             get_backend_name());
			}
			draw_tinted_scaled_additive(source_texture, source, dest_x, dest_y, dest_width, dest_height,
			                            color{tint.r, tint.g, tint.b, 255});
			return;
		}
		SDL_SetTextureColorMod(native, tint.r, tint.g, tint.b);
		SDL_SetTextureAlphaMod(native, 255);
		const SDL_FRect source_rect{static_cast<float>(source.x), static_cast<float>(source.y),
		                            static_cast<float>(source.width), static_cast<float>(source.height)};
		SDL_FRect dest_rect{dest_x, dest_y, dest_width, dest_height};
		apply_ui_scale(dest_rect.x, dest_rect.y, dest_rect.w, dest_rect.h, false);
		SDL_RenderTexture(m_renderer, native, &source_rect, &dest_rect);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::draw_quad(const texture& source_texture, const rect& source,
	                             const float (&corner_xs)[4], const float (&corner_ys)[4], const color& tint)
	{
		render_quad(source_texture, source, corner_xs, corner_ys, tint, false);
	}

	void sdl_renderer::draw_quad_additive(const texture& source_texture, const rect& source,
	                                      const float (&corner_xs)[4], const float (&corner_ys)[4],
	                                      const color& tint)
	{
		render_quad(source_texture, source, corner_xs, corner_ys, tint, true);
	}

	void sdl_renderer::render_quad(const texture& source_texture, const rect& source,
	                               const float (&corner_xs)[4], const float (&corner_ys)[4],
	                               const color& tint, bool additive)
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
		const SDL_FColor vertex_color{static_cast<float>(tint.r) / 255.0f, static_cast<float>(tint.g) / 255.0f,
		                              static_cast<float>(tint.b) / 255.0f, static_cast<float>(tint.a) / 255.0f};
		// corners arrive TL, TR, BR, BL; an active UI-scale scope transforms each corner about its pivot
		// (identity in the world layer, where no scope is ever active)
		const float corner_us[4] = {u0, u1, u1, u0};
		const float corner_vs[4] = {v0, v0, v1, v1};
		SDL_Vertex vertices[4];
		for (int corner = 0; corner < 4; ++corner)
		{
			float x = corner_xs[corner];
			float y = corner_ys[corner];
			float unused_w = 0.0f;
			float unused_h = 0.0f;
			apply_ui_scale(x, y, unused_w, unused_h);
			vertices[corner].position = SDL_FPoint{x, y};
			vertices[corner].color = vertex_color;
			vertices[corner].tex_coord = SDL_FPoint{corner_us[corner], corner_vs[corner]};
		}
		constexpr int quad_indices[6] = {0, 1, 2, 0, 2, 3};
		SDL_RenderGeometry(m_renderer, native, vertices, 4, quad_indices, 6);
		SDL_SetTextureBlendMode(native, SDL_BLENDMODE_BLEND); // restore (textures are shared/cached)
	}

	void sdl_renderer::fill_rect(const rect& area, const color& fill)
	{
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(m_renderer, fill.r, fill.g, fill.b, fill.a);
		SDL_FRect dest{static_cast<float>(area.x), static_cast<float>(area.y),
		               static_cast<float>(area.width), static_cast<float>(area.height)};
		apply_ui_scale(dest.x, dest.y, dest.w, dest.h);
		SDL_RenderFillRect(m_renderer, &dest);
	}

	void sdl_renderer::push_clip(const rect& area)
	{
		// store the rect already transformed by the active UI-scale scope, so pop_clip restores it exactly and
		// it lines up with the scaled draws inside a scaled dialog's scroll view.
		float fx = static_cast<float>(area.x), fy = static_cast<float>(area.y);
		float fw = static_cast<float>(area.width), fh = static_cast<float>(area.height);
		apply_ui_scale(fx, fy, fw, fh);
		// apply_ui_scale has just snapped both edges to whole WINDOW pixels. SDL's clip rect is an INTEGER in
		// LOGICAL space - a grid coarser by m_logical_scale - so it cannot express that boundary, and rounding
		// to the NEAREST logical pixel moves the clip off the snapped draw edge and can cut the outermost
		// column of a tiled fill: the one column no neighbour covers, i.e. a visible seam. (Rounding the SIZE
		// separately from the position compounded it, so x + width no longer landed on the snapped far edge.)
		// Round OUTWARD instead, and derive the size from the two edges. A clip a pixel too generous is
		// harmless - the tiling loop already stops on its own band edge - while a pixel too tight is a gap.
		const int clip_x0 = static_cast<int>(std::floor(fx));
		const int clip_y0 = static_cast<int>(std::floor(fy));
		const int clip_x1 = static_cast<int>(std::ceil(fx + fw));
		const int clip_y1 = static_cast<int>(std::ceil(fy + fh));
		rect scaled{clip_x0, clip_y0, clip_x1 - clip_x0, clip_y1 - clip_y0};
		// nested clips INTERSECT the active one - a child clip can only restrict, never expand, its parent. So a
		// tiled fill inside a scroll view (e.g. a slider's 9-slice rail, which push_clips its own rect to tile)
		// stays inside the viewport instead of bleeding over the footer that is drawn on top of it.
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
		// the bounds may arrive inside a UI-scale scope (a scaled dialog); honour it the way push_clip does so the
		// capture/composite region matches the scaled draws.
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
		// capture target sized to the LOGICAL view: SDL applies the logical presentation only to the WINDOW, so a
		// texture target receives draws 1:1 (the world layer relies on the same). The avatar's logical-coord draws
		// therefore land directly; pop trims the disc and composites it to the window through the presentation,
		// scaling it up to the output. LINEAR so that upscale keeps the rim and figure smooth rather than blocky.
		if (m_circle_compose == nullptr || m_circle_compose_w != m_ui_width || m_circle_compose_h != m_logical_height)
		{
			if (m_circle_compose != nullptr)
			{
				SDL_DestroyTexture(m_circle_compose);
				m_circle_compose = nullptr;
			}
			m_circle_compose = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32,
			                                     SDL_TEXTUREACCESS_TARGET, m_ui_width, m_logical_height);
			if (m_circle_compose == nullptr)
			{
				log::warning("circle clip target {}x{} failed: {}", m_ui_width, m_logical_height, SDL_GetError());
				m_circle_fallback = true; // no target: degrade to a rectangular clip (corners show)
				push_clip(bounds);
				return;
			}
			m_circle_compose_w = m_ui_width;
			m_circle_compose_h = m_logical_height;
			SDL_SetTextureScaleMode(m_circle_compose, SDL_SCALEMODE_PIXELART);
			SDL_SetTextureBlendMode(m_circle_compose, SDL_BLENDMODE_BLEND);
		}

		m_circle_saved_target = SDL_GetRenderTarget(m_renderer);
		if (!SDL_SetRenderTarget(m_renderer, m_circle_compose))
		{
			log::warning("circle clip set target failed: {}", SDL_GetError());
			m_circle_fallback = true;
			push_clip(bounds);
			return;
		}
		// Zero ONLY the region this scope will use, not the whole target. SDL_RenderClear deliberately ignores
		// the viewport and clip rect, so it always clears the full capture texture - here the whole logical
		// view - to prepare a disc that is typically well under a hundred pixels across. That was cheap enough
		// on D3D11 to go unnoticed; on the GPU backend it is a large per-frame clear that showed up as a sharp
		// frame-rate drop the moment any dialog with a portrait opened (and barely worsened with more dialogs,
		// because the cost is per-scope, not per-pixel-drawn).
		//
		// BLENDMODE_NONE makes the fill WRITE rather than blend, so it genuinely zeroes the region the way a
		// clear would. Anything left outside it from an earlier frame is harmless: only this region is masked
		// and only this region is composited back.
		SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
		SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 0);
		const SDL_FRect cleared{static_cast<float>(m_circle_region.x), static_cast<float>(m_circle_region.y),
		                        static_cast<float>(m_circle_region.width),
		                        static_cast<float>(m_circle_region.height)};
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
		// (re)build the circle alpha mask at the bounds size: alpha 255 inside the inscribed disc, 0 outside, with
		// a 1px feather so the rim is clean rather than stair-stepped. RGB is unused (the blend keeps dst colour).
		if (m_circle_mask == nullptr || m_circle_mask_w != bw || m_circle_mask_h != bh)
		{
			if (m_circle_mask != nullptr)
			{
				SDL_DestroyTexture(m_circle_mask);
				m_circle_mask = nullptr;
			}
			std::vector<std::uint8_t> pixels(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh) * rgba_bytes, 0);
			const float cx = static_cast<float>(bw) / 2.0f;
			const float cy = static_cast<float>(bh) / 2.0f;
			const float radius = std::min(cx, cy);
			for (int y = 0; y < bh; ++y)
			{
				for (int x = 0; x < bw; ++x)
				{
					const float dx = (static_cast<float>(x) + 0.5f) - cx;
					const float dy = (static_cast<float>(y) + 0.5f) - cy;
					const float dist = std::sqrt(dx * dx + dy * dy);
					const float coverage = std::clamp(radius - dist + 0.5f, 0.0f, 1.0f);
					const auto alpha = static_cast<std::uint8_t>(std::lround(coverage * 255.0f));
					const std::size_t i = (static_cast<std::size_t>(y) * bw + x) * rgba_bytes;
					pixels[i + 0] = 255;
					pixels[i + 1] = 255;
					pixels[i + 2] = 255;
					pixels[i + 3] = alpha;
				}
			}
			m_circle_mask = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, bw, bh);
			if (m_circle_mask != nullptr)
			{
				SDL_UpdateTexture(m_circle_mask, nullptr, pixels.data(), bw * rgba_bytes);
				SDL_SetTextureScaleMode(m_circle_mask, SDL_SCALEMODE_NEAREST);
				m_circle_mask_w = bw;
				m_circle_mask_h = bh;
			}
		}
		// compose the alpha-multiply blend once: result.a = dst.a * src.a, result.rgb = dst.rgb (the mask only
		// trims alpha, never the captured colour).
		if (m_alpha_mult_blend == 0)
		{
			m_alpha_mult_blend = static_cast<std::uint32_t>(SDL_ComposeCustomBlendMode(
			    SDL_BLENDFACTOR_ZERO, SDL_BLENDFACTOR_ONE, SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ZERO,
			    SDL_BLENDFACTOR_SRC_ALPHA, SDL_BLENDOPERATION_ADD));
		}

		// the capture target is still active and (being a texture target) draws 1:1 in logical pixels: trim the
		// corners by multiplying the captured alpha by the circle mask over the bounds region.
		const SDL_FRect region{static_cast<float>(m_circle_region.x), static_cast<float>(m_circle_region.y),
		                       static_cast<float>(bw), static_cast<float>(bh)};
		if (m_circle_mask != nullptr && m_alpha_mult_blend != 0)
		{
			SDL_SetTextureBlendMode(m_circle_mask, static_cast<SDL_BlendMode>(m_alpha_mult_blend));
			SDL_RenderTexture(m_renderer, m_circle_mask, nullptr, &region);
		}
		// back to the window: composite the rounded disc from the capture (its pixels ARE logical coordinates)
		// to the same logical rect, which the active presentation scales up to the output.
		SDL_SetRenderTarget(m_renderer, m_circle_saved_target);
		m_circle_saved_target = nullptr;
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

	void sdl_renderer::apply_ui_scale(float& x, float& y, float& w, float& h, bool snap) const
	{
		if (!m_ui_scale_active)
		{
			return;
		}
		// scale the rect about the pivot (so the window stays anchored on its centre)
		const float left = m_ui_pivot_x + (x - m_ui_pivot_x) * m_ui_scale;
		const float top = m_ui_pivot_y + (y - m_ui_pivot_y) * m_ui_scale;
		const float right = m_ui_pivot_x + (x + w - m_ui_pivot_x) * m_ui_scale;
		const float bottom = m_ui_pivot_y + (y + h - m_ui_pivot_y) * m_ui_scale;
		if (snap)
		{
			// sliced chrome: SNAP both edges to whole WINDOW pixels (not just logical). The logical view is
			// presented to the window at m_logical_scale, so at non-integer scales (e.g. 2.5x for 1600x1200) a
			// logical-integer edge lands on a fractional window pixel and seams. Rounding (logical * scale) to a
			// whole window pixel - the same way for a piece's far edge and the next piece's near edge (the same
			// source coordinate) - makes adjacent pieces meet on a physical pixel: no seams, no gaps, any scale.
			const float to_win = m_logical_scale; // window pixels per logical pixel
			x = std::round(left * to_win) / to_win;
			y = std::round(top * to_win) / to_win;
			w = std::round(right * to_win) / to_win - x;
			h = std::round(bottom * to_win) / to_win - y;
		}
		else
		{
			// text + the panel fill: scale SMOOTHLY. Snapping each glyph quad independently would round each
			// glyph's bearing/advance differently, wobbling the baseline per character; smooth keeps a single
			// consistent baseline and even spacing (slightly soft, but stable and readable).
			x = left;
			y = top;
			w = right - left;
			h = bottom - top;
		}
	}

#ifdef DEF_CLAUDE_TESTING
	bool sdl_renderer::save_screenshot(const std::filesystem::path& output_path)
	{
		SDL_Surface* frame = SDL_RenderReadPixels(m_renderer, nullptr);
		if (frame == nullptr)
		{
			log::error("screenshot readback failed: {}", SDL_GetError());
			return false;
		}
		SDL_Surface* converted = SDL_ConvertSurface(frame, SDL_PIXELFORMAT_RGBA32);
		SDL_DestroySurface(frame);
		if (converted == nullptr)
		{
			log::error("screenshot conversion failed: {}", SDL_GetError());
			return false;
		}
		const std::string path_text = output_path.string();
		const int written = stbi_write_png(path_text.c_str(), converted->w, converted->h, 4,
		                                   converted->pixels, converted->pitch);
		SDL_DestroySurface(converted);
		if (written == 0)
		{
			log::error("screenshot encode failed: {}", path_text);
			return false;
		}
		log::info("screenshot saved: {}", path_text);
		return true;
	}

	void sdl_renderer::set_render_scale(float scale_x, float scale_y)
	{
		if (!SDL_SetRenderScale(m_renderer, scale_x, scale_y))
		{
			log::warning("set render scale failed: {}", SDL_GetError());
		}
	}
#endif // DEF_CLAUDE_TESTING

	std::string_view sdl_renderer::get_backend_name() const
	{
		// "gpu" alone is not an answer to "what is this running on" - SDL's GPU renderer sits on top of D3D12,
		// Vulkan or Metal depending on the machine, and which one it picked changes what is supported and how
		// it performs. Report both, as "gpu (direct3d12)". Cached because the readout asks every frame and the
		// device cannot change under a live renderer.
		if (m_backend_name.empty())
		{
			m_backend_name = SDL_GetRendererName(m_renderer);
			if (auto* const device = static_cast<SDL_GPUDevice*>(SDL_GetPointerProperty(
					SDL_GetRendererProperties(m_renderer), SDL_PROP_RENDERER_GPU_DEVICE_POINTER, nullptr)))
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
