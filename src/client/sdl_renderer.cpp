#include "sdl_renderer.h"

#include "graphics_settings.h"
#include "light_shaders.h" // the in-code fragment shaders - there are no shader files to ship

#include "shared/util/log.h"

#include <SDL3/SDL.h>
#ifdef DEF_CLAUDE_TESTING
#include <stb/stb_image_write.h>
#endif

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <string>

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
	const char* requested = preferred_render_driver;
#ifdef DEF_CLAUDE_TESTING
	// Debug-only override so a backend can be trialled without a rebuild: HB_RENDER_DRIVER=direct3d11
	// puts the old pick back, and an empty value hands the choice to SDL.
	if (const char* override_driver = SDL_getenv("HB_RENDER_DRIVER"); override_driver != nullptr)
	{
		requested = *override_driver == '\0' ? nullptr : override_driver;
	}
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
	// what decides whether per-pixel lighting is available at all - see design/plans/lighting-rework.md.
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
	// present blocks on vblank when on - the main loop's only blocking point (design/decisions.md)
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
	m_world_presentation_mode = static_cast<int>(settings.aspect == aspect_mode::stretch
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

std::vector<std::pair<int, int>> sdl_renderer::supported_resolutions() const
{
	std::vector<std::pair<int, int>> out;
	SDL_Window* win = SDL_GetRenderWindow(m_renderer);
	const SDL_DisplayID display = (win != nullptr) ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay();
	int count = 0;
	SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count);
	if (modes != nullptr)
	{
		for (int i = 0; i < count; ++i)
		{
			const int w = modes[i]->w;
			const int h = modes[i]->h;
			// never below the 640x480 logical view; dedupe (the display repeats sizes per refresh rate /
			// pixel format, which we don't expose)
			if (w < m_logical_width || h < m_logical_height)
			{
				continue;
			}
			if (std::find(out.begin(), out.end(), std::pair{w, h}) == out.end())
			{
				out.emplace_back(w, h);
			}
		}
		SDL_free(modes);
	}
	// always offer the native 640x480 logical resolution, even if the display did not enumerate it
	if (std::find(out.begin(), out.end(), std::pair{m_logical_width, m_logical_height}) == out.end())
	{
		out.emplace_back(m_logical_width, m_logical_height);
	}
	std::sort(out.begin(), out.end()); // ascending by width, then height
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
	// the scratch the pools screen-merge in; meaningless without an active light layer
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
			// pools then screen straight onto the COLORED ambient, which costs them a per-channel gain
			// of (1 - ambient): against the far-night ambient that is 0.78 / 0.73 / 0.61, so the pools
			// come out dimmer AND warm-biased (blue loses most). Degraded, not corrupt - the scene stays
			// readable and every pool is still there, just weaker and slightly off-hue.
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
	// black = "no local light": screen-merged pools rise from it, and the additive composite back onto
	// the light layer leaves un-pooled pixels untouched. Alpha stays opaque so the ADD carries RGB 1:1.
	// The black start is also what makes the merge FIELD-INDEPENDENT: screen attenuates the source by
	// (1 - dst), so screening onto the celestial fill would scale each channel differently, while
	// screening onto 0 is the identity - the pools come out at exactly their authored color. The layer's
	// own black start does NOT make this redundant: by the time the pools merge it holds the sun, the
	// moon, the cloud shadows and the player's pool, so the destination here would be far from zero.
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
	// ONE additive blit: the pools merged among THEMSELVES in the scratch (screen, hue-neutral against
	// black), and this single ADD is the only place the ambient enters - so the falloff fades warmly
	// into the night instead of picking up the per-channel bias that merging directly onto a colored
	// ambient would impose on every pool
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
	rect scaled{static_cast<int>(std::lround(fx)), static_cast<int>(std::lround(fy)),
	            static_cast<int>(std::lround(fw)), static_cast<int>(std::lround(fh))};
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
