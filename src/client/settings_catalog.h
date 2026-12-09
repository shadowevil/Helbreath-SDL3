#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What settings exist and how each binds to the live config, shared by both Settings surfaces so they cannot
// drift (see .claude/design/decisions/settings-window.md). Sound rows are generated per channel, not listed.
namespace hb::client
{

	struct graphics_settings;
	struct game_settings;
	struct sound_settings;

} // namespace hb::client

namespace hb::client::settings_catalog
{

	enum class category : std::uint8_t
	{
		system,
		graphics,
		user_interface, // the UI's own size, the HUD read-outs and chat (HB-0610; never "interface", a Win32 macro)
		gameplay,
		sound, // the volume rows are generated per channel; the specific-sound toggles below them are table rows
		hotkeys, // HB-0633: the in-game window's binding page, drawn from keybindings.h (no catalog rows)
		debug,

		count, // the number of categories (a per-category table's size), never a category itself
	};

	// which control draws the row. `info` is a System read-out: a live value with no control at all.
	enum class kind : std::uint8_t
	{
		toggle,
		dropdown,
		slider,
		segmented, // one bordered field of adjacent option buttons; its options come from options_for, like a dropdown
		info,
		sky_time, // a slider in the sky look over the clock t, whole minutes, HH:MM; its value is t as a number
		action,   // a kit button: read() says whether it is enabled, a click writes true; labelled by action_label
	};

	// binds a row to a control; never persisted (client.json keys by name), so it may be reordered freely
	enum class setting_id : std::uint16_t
	{
		// --- graphics ---
		resolution,
		window_mode,
		aspect_ratio,
		refresh_rate,
		vsync,
		world_antialiasing,
		shadows,
		light_tone,
		no_effect_light_pools,
		tree_sway,
		invisibility_ripple,
		animated_water,
		ambient_fish,
		grass,
		grass_density,
		grass_height,
		grass_displacement,
		grass_quality,
		snow_intensity,

		// --- interface ---
		ui_scale,
		action_bar_scale,
		cursor_scale,
		hardware_cursor,
		reduce_input_lag,
		ui_antialiasing,
		show_minimap,
		show_stat_values,
		show_exp_value,
		stat_format,
		exp_format,
		fps_readout,
		ground_names,
		chat_resizable,
		chat_font_size,
		friend_online_notice,

		// --- gameplay ---
		run_toggle,
		tap_marker,
		dont_warn_drop,
		dont_warn_sell,

		// --- sound: specific-sound toggles, under the generated volume rows ---
		angel_summon_sounds,

		// --- system read-outs (no control; resolved live at render) ---
		info_local_time,
		info_server_time,
		info_ping,
		info_renderer,
		info_resolution,
		info_window,

		// --- debug (DEF_CLAUDE_TESTING only; entries_of omits the whole category in release) ---
		debug_perf,
		debug_grid,
		debug_path,
		debug_tints,
		debug_object_ids,
		debug_object_editor,
		debug_teleport_editor,
		debug_overview,
		debug_free_cam,
		debug_shadow,
		debug_zoom,
		debug_minimap,
		debug_light_overlay,
		debug_depth_overlay,
		debug_depth_lit,
		debug_overexpose,
		debug_cloud_occlusion,
		debug_legacy_ambient,
		debug_item_upscaler,
		debug_pathfinder,
		debug_time_of_day,
		debug_server_time,
		debug_light_shafts,
		debug_clouds,
		debug_grass_variation,
		debug_grass_look,
		debug_press_overlay,
		debug_snow_depth,
		debug_precipitation,

		count,
	};

	// the window_mode dropdown's option indices: the resolution and aspect rows' availability depends on the pick
	constexpr int window_mode_option_windowed = 0;
	constexpr int window_mode_option_borderless = 1;
	constexpr int window_mode_option_exclusive = 2;

	// the live display lists the surface hands in (the catalog never sees a renderer); empty spans are legal
	struct runtime_options
	{
		// (width, height) pairs, in the order the resolution dropdown lists them
		std::span<const std::pair<int, int>> resolutions;
		// whole-Hz rates, in the order the refresh dropdown lists them; the stored 0 means "unlimited"
		std::span<const int> refresh_rates;
	};

	// the live settings a binding reads and writes: three references, since each persists to its own section
	struct settings_bundle
	{
		graphics_settings& graphics;
		game_settings& game;
		sound_settings& sound;
		runtime_options display{};
	};

	// one setting's value in every control's shape (bool / option index / float); a tagged class, not a variant,
	// so it stays constexpr-usable. `none` = no value: the control stays where it is.
	class setting_value
	{
	public:
		enum class value_type : std::uint8_t
		{
			none,
			boolean,
			index,
			number,
		};

		constexpr setting_value() = default;

		[[nodiscard]] static constexpr setting_value from_bool(bool on)
		{
			setting_value made;
			made.m_type = value_type::boolean;
			made.m_whole = on ? 1 : 0;
			return made;
		}

		[[nodiscard]] static constexpr setting_value from_index(int index)
		{
			setting_value made;
			made.m_type = value_type::index;
			made.m_whole = index;
			return made;
		}

		[[nodiscard]] static constexpr setting_value from_number(float number)
		{
			setting_value made;
			made.m_type = value_type::number;
			made.m_number = number;
			return made;
		}

		[[nodiscard]] constexpr value_type type() const { return m_type; }
		[[nodiscard]] constexpr bool empty() const { return m_type == value_type::none; }
		[[nodiscard]] constexpr bool as_bool() const { return m_whole != 0; }
		[[nodiscard]] constexpr int as_index() const { return m_whole; }
		[[nodiscard]] constexpr float as_number() const { return m_number; }

	private:
		value_type m_type = value_type::none;
		int m_whole = 0;
		float m_number = 0.0f;
	};

	// the side effects a surface runs after a write, in run_applies' fixed order: window, fonts, display, audio,
	// then the persists
	enum class apply_flags : std::uint8_t
	{
		none = 0,
		persist_graphics = 1 << 0, // save client.json's "graphics" section
		persist_game = 1 << 1,     // save its "game" section
		persist_sound = 1 << 2,    // save its "audio" section
		reapply_display = 1 << 3,  // renderer::apply_settings - push presentation state to the renderer
		reapply_audio = 1 << 4,    // push the mixer values into the sound engine so playing voices adopt them
		rebake_fonts = 1 << 5,     // re-bake the dialog fonts at the new UI scale
		resize_window = 1 << 6,    // resize / re-mode the real window (a display-mode change)
		rebake_item_icons = 1 << 7, // re-apply the Debug tab's item-upscaler pick to the icon sheet (HB-0396)
	};

	[[nodiscard]] constexpr apply_flags operator|(apply_flags left, apply_flags right)
	{
		return static_cast<apply_flags>(static_cast<std::uint8_t>(left) | static_cast<std::uint8_t>(right));
	}

	[[nodiscard]] constexpr bool has_flag(apply_flags set, apply_flags one)
	{
		return (static_cast<std::uint8_t>(set) & static_cast<std::uint8_t>(one)) != 0;
	}

	// captureless-lambda function pointers, so the whole table stays constexpr with no allocation
	using read_fn = setting_value (*)(const settings_bundle&);
	using write_fn = void (*)(settings_bundle&, setting_value);
	// A dropdown whose options come from the live display rather than the static table (see options_for).
	using option_list_fn = std::vector<std::string> (*)(const runtime_options&);

	struct entry
	{
		setting_id id{};
		kind control{};
		// lang.json id, not text - resolve with lang::get, so both surfaces show the same wording.
		std::string_view label;
		// lang.json id for the hover hint; empty suppresses it (the System read-outs, which explain themselves).
		std::string_view hint;
		// lang.json id of the heading drawn when the section changes; empty = no heading (System's read-outs)
		std::string_view section;

		// the binding: both null for the System read-outs, which are not settings
		read_fn read = nullptr;
		write_fn write = nullptr;
		// What the surface must run after a write for the change to take effect (and be remembered).
		apply_flags on_change = apply_flags::none;
		// only for a dropdown built from the live display (resolution, refresh rate); else options_for's list
		option_list_fn options = nullptr;
		// draw a small "Preview" button after the control (the scale rows, which are easier to judge live)
		bool has_preview = false;
		// an action row's button text, as a lang.json id (the row's label names what the button is for)
		std::string_view action_label;
	};

	// a category's entries in display order, grouped by section; sound lists only its toggles, release no debug
	[[nodiscard]] std::span<const entry> entries_of(category which);

	// a dropdown's or segmented row's option lang ids; the index IS the value, so never reorder without the matching
	// preset table. Empty for any other row or a runtime-built list.
	[[nodiscard]] std::span<const std::string_view> options_for(setting_id which);

	// a dropdown's option text: the runtime list when the row has one, else options_for through lang
	[[nodiscard]] std::vector<std::string> option_texts(const entry& def, const runtime_options& display);

	// The category's own heading / tab label, as a lang.json id.
	[[nodiscard]] std::string_view label_of(category which);

	// the categories this build shows, in display order (Debug only under DEF_CLAUDE_TESTING)
	[[nodiscard]] std::span<const category> active_categories();
	// the in-game window's list: active_categories plus Hotkeys, which only an entered world can use (HB-0633)
	[[nodiscard]] std::span<const category> in_game_categories();

} // namespace hb::client::settings_catalog
