#pragma once

#include "grass_gpu.h" // grass_quality
#include "light_tone.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib> // std::abs(int)
#include <filesystem>

namespace hb::client
{

	// How the window is presented; its size changes only through the resolution setting (user directive).
	enum class window_mode : std::uint8_t
	{
		windowed,              // fixed-size window = the configured resolution
		borderless_fullscreen, // borderless window filling the desktop at the desktop's own mode
		exclusive_fullscreen,  // the only mode that takes ownership of the monitor's display mode (window::apply_display_mode)
	};

	// How the 4:3 logical view fits a non-4:3 output (toggleable - some players prefer widescreen).
	enum class aspect_mode : std::uint8_t
	{
		letterbox, // preserve 4:3, bars on the unused dimension, square pixels - the default
		stretch,   // stretch to fill the whole output ("widescreen"); distorts pixels
	};

	// Object/entity shadow style: every mode projects the 1999 silhouette; the base stays sharp and only the
	// far tip softens, by increasing amounts.
	enum class shadow_mode : std::uint8_t
	{
		off,        // no shadows
		crisp,      // hard-edged projected silhouette throughout - the authentic 1999 look (the default)
		crisp_soft, // sharp base, the tip softens a little
		soft,       // sharp base, the tip fully feathers out
	};

	// Anti-aliasing strength, a percent: the steps the World and UI rows offer (HB-0396). 0 draws exactly as before
	// with no shader; the world's 100 is its plain bilinear look, the UI's the xBR bake of its art in full.
	inline constexpr std::array<int, 6> aa_strength_steps{0, 10, 25, 50, 75, 100};
	constexpr int aa_strength_off = 0;
	constexpr int aa_strength_full = 100;
	// a fresh client's UI strength: half xBR, half the sharp resample - the look the user picked (HB-0396)
	constexpr int ui_aa_strength_default = 50;

	// the step nearest a stored strength, so a hand-edited client.json still lands on an offered choice
	[[nodiscard]] inline int snap_aa_strength(int percent)
	{
		int best = aa_strength_steps[0];
		for (const int step : aa_strength_steps)
		{
			if (std::abs(step - percent) < std::abs(best - percent))
			{
				best = step;
			}
		}
		return best;
	}

	// the default output resolution: a clean 2x of the 640x480 logical view
	constexpr int default_output_scale = 2;
	constexpr int default_output_width = 640 * default_output_scale;  // 1280
	constexpr int default_output_height = 480 * default_output_scale; // 960

	// Camera zoom-out factor on the 640x480 world view (stays 4:3); the UI, HUD and minimap never zoom.
	constexpr float min_camera_zoom = 1.0f;     // close-up (640x480 view)
	constexpr float max_camera_zoom = 2.0f;     // 4x the area (1280x960 view); the maximum zoom-out
	constexpr float camera_zoom_step = 0.25f;   // quarter (linear) steps
	constexpr float default_camera_zoom = 1.25f; // locked default: the ~800x600 view (25x19 tiles)

	// World text scales with the camera, relative to the DEFAULT zoom, not 1.0 (see decisions/display-scaling.md)
	constexpr float min_world_text_scale =
		default_camera_zoom / max_camera_zoom; // 0.625 - the far zoom, five eighths of default size

	[[nodiscard]] inline float world_text_scale(float camera_zoom)
	{
		return default_camera_zoom / std::clamp(camera_zoom, min_camera_zoom, max_camera_zoom);
	}

	// The grass sliders (HB-0742): shares of the authored look, read as percentages, in 5% steps.
	constexpr float min_grass_share = 0.0f;
	constexpr float max_grass_share = 1.0f;
	constexpr float grass_share_step = 0.05f;
	constexpr float default_grass_density = 1.0f; // the authored look
	constexpr float default_grass_height = 1.0f;

	// The Snow intensity slider (HB-0905): cost only, never where snow lies; 0 is one cheap flat pass, never off (snow.md
	// sect. 6: "Maximum would be what we default to").
	constexpr float min_snow_intensity = 0.0f;
	constexpr float max_snow_intensity = 1.0f;
	constexpr float snow_intensity_step = 0.05f;
	constexpr float default_snow_intensity = 1.0f;

	// Action-bar scale, a sanctioned render-time scale about the bar's bottom-centre. Capped at 150%
	// (decisions/display-scaling.md); the status icon sheet's bake (status_icon_bar.h) depends on the cap.
	constexpr float min_action_bar_scale = 0.5f;
	constexpr float max_action_bar_scale = 1.5f;
	constexpr float action_bar_scale_step = 0.05f; // 5% increments on the slider (50/55/.../150)
	constexpr float default_action_bar_scale = 1.0f;
	constexpr float action_bar_scale_reference = 0.95f; // the bar is baked a touch large: "100%" draws at 95%

	// UI scale: the in-game dialog windows only, scaled about each window's centre. Capped at 150%
	// (plans/completed/chat_system.md).
	constexpr float min_ui_scale = 0.5f;
	constexpr float max_ui_scale = 1.5f;
	constexpr float ui_scale_step = 0.25f;
	constexpr float default_ui_scale = 1.0f;

	// the dialogs are baked large (they overflow at 640x480), so the slider's "100%" draws at 75%
	constexpr float ui_scale_reference = 0.75f;

	// chat rides the ui_scale slider at 1.0: it has no baked art, its numbers are logical px
	constexpr float chat_scale_reference = 1.0f;

	// the user-facing value the Settings dropdown shows and persists; effective_ui_scale is what draws
	[[nodiscard]] inline float clamp_ui_scale(float ui_scale)
	{
		return std::clamp(ui_scale, min_ui_scale, max_ui_scale);
	}

	// The one scale the dialog render, the cursor mapping and the drag icon all use, so they cannot drift.
	[[nodiscard]] inline float effective_ui_scale(float ui_scale)
	{
		return clamp_ui_scale(ui_scale) * ui_scale_reference;
	}

	// Cursor scale: the mouse cursor sprite, the same render-time exception as the other scales.
	constexpr float min_cursor_scale = 0.7f;
	constexpr float max_cursor_scale = 2.0f;
	constexpr float cursor_scale_step = 0.05f; // 5% increments on the slider (70/75/.../200)
	constexpr float default_cursor_scale = 1.0f;
	constexpr float cursor_scale_reference = 0.5f; // "100%" renders at half the native bake; render only, no rebake

	// the chat overlay's live scale: the dialogs' clamped value times chat's own reference
	[[nodiscard]] inline float effective_chat_scale(float ui_scale)
	{
		return clamp_ui_scale(ui_scale) * chat_scale_reference;
	}

	[[nodiscard]] inline float effective_action_bar_scale(float action_bar_scale)
	{
		return std::clamp(action_bar_scale, min_action_bar_scale, max_action_bar_scale) * action_bar_scale_reference;
	}

	[[nodiscard]] inline float effective_cursor_scale(float cursor_scale)
	{
		return std::clamp(cursor_scale, min_cursor_scale, max_cursor_scale) * cursor_scale_reference;
	}

	// A centre-anchored cursor frame's hotspot along one axis, in drawn pixels: the authored pivot (negative, the
	// hotspot's offset into the atlas rect) when set, else the middle of the drawn box.
	[[nodiscard]] inline int cursor_hotspot(std::int16_t pivot, std::uint16_t atlas_extent, int drawn_extent)
	{
		if (pivot == 0 || atlas_extent == 0)
		{
			return drawn_extent / 2;
		}
		return static_cast<int>(std::lround(static_cast<double>(-pivot) * drawn_extent / atlas_extent));
	}

	// The "graphics" section of client.json. The 640x480 logical size is an engine constant (application.h).
	struct graphics_settings
	{
		window_mode mode = window_mode::windowed;
		int output_width = default_output_width;
		int output_height = default_output_height;
		// whole Hz to request in fullscreen; 0 = keep the display's current rate. Also the fps cap
		// without vsync (the retired "fps_cap" key still loads into it).
		int refresh_rate = 0;
		bool vsync = true;
		aspect_mode aspect = aspect_mode::letterbox;
		shadow_mode shadow = shadow_mode::crisp; // object/entity shadow style (default = the authentic crisp look)
		light_tone light_tone_choice = light_tone::warm; // the sun's colour set (client.json "light_tone")
		// HB-0884: effects, spells and ability auras throw no light pool (nor its shadows); their own art still glows
		bool no_effect_light_pools = false;
		// anti-aliasing strength in percent (one of aa_strength_steps): the magnified world's seams, and the UI's
		// enlarged art (xBR blended over the sharp resample) and magnified pixel-art seams
		int world_antialiasing = aa_strength_off;
		int ui_antialiasing = ui_aa_strength_default;
		// the trees' wind animation; off = each tree finishes its cycle and rests on its first wind frame
		bool tree_sway = true;
		// the ripple an invisible body's rows move in, never its translucency (spells.md 4.80)
		bool invisibility_ripple = true;
		// the glowing ring on the ground where a walk click lands (HB-0400); off = no ring, nothing baked
		bool tap_marker = true;
		// the water's ripple, shore foam and sparkle (HB-0714); off = the still water of the tile art
		bool animated_water = true;
		// the ambient fish under the animated water (HB-0721); they need animated_water, so off with it too
		bool ambient_fish = true;
		// the grass blades (HB-0742); off = the flat grass of the tile art, nothing baked
		bool grass = true;
		// the share of the authored grass tufts kept, 0..1; lowering it drops whole tufts, never reshuffles the rest
		float grass_density = default_grass_density;
		// the blades' average height, 0..1 over grass_height_floor..1 of the authored heights (0 is short, never off)
		float grass_height = default_grass_height;
		// the blades bend away from bodies and placed objects (HB-0742); off = no presses and none of their cost
		bool grass_displacement = true;
		// the blades' look and cost (HB-0745): Standard at the world's resolution, High at the window's (client.json
		// "grass_quality")
		grass_quality grass_quality_choice = grass_quality::standard;
		// the ground snow's detail and cost, 0..1 (HB-0905; client.json "snow_intensity")
		float snow_intensity = default_snow_intensity;
		// user scale of the in-game action bar, applied at render time (the sanctioned draw-scale exception).
		float action_bar_scale = default_action_bar_scale;
		// user scale of the in-game dialog windows only, applied at render time
		float ui_scale = default_ui_scale;
		// user scale of the mouse cursor sprite, applied at render time (the same draw-scale exception).
		float cursor_scale = default_cursor_scale;
		// the OS draws the cursor at the monitor's refresh rate, whatever the frame rate (HB-0835); off = the game draws it
		bool hardware_cursor = false;
		// HB-0838: one frame queued ahead on the GPU, and input polled again just before the frame is drawn
		bool reduce_input_lag = false;
	};

	// Writes the defaults when the file is missing. Never throws: a parse failure logs and returns defaults.
	[[nodiscard]] graphics_settings load_graphics_settings(const std::filesystem::path& config_path);

	// Writes the settings to config_path as pretty-printed JSON. Returns false on failure (logged).
	bool save_graphics_settings(const graphics_settings& settings, const std::filesystem::path& config_path);

	// never below the 640x480 logical view nor absurdly large, so no config can break the window
	void clamp_output_resolution(int& width, int& height);

} // namespace hb::client
