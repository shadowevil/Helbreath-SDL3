#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The SHARED declaration of what settings exist AND how each one reaches the live config, so the
// in-game Settings dialog and the front-end Settings screen cannot drift apart again.
//
// They drifted because each hand-listed its own rows: the dialog had tree_sway, ground_names,
// dont_warn_drop, dont_warn_sell and seven Debug toggles that the front-end screen simply never
// grew. The one page that stayed in step was Sound - the only one both sides GENERATE from a shared
// loop instead of listing by hand. This table generalises that.
//
// It declares WHAT exists (id, control kind, label, order, category) and, since the binding landed,
// WHICH FIELD each row is: a read/write pair against the live settings structs plus the side effects a
// change asks its surface to run. Nothing about placement. Each surface still owns its own control
// instances and its own layout - the dialog stacks a narrow tabbed page, the screen fills a wide
// category panel. Adding a setting means ONE entry here (plus the config field, if it is new).
//
// SOUND is deliberately absent: its rows are per-channel and their labels come from lang.json at
// runtime, so they cannot sit in a constexpr table. Both sides already build them from the same
// sound_channel_count loop, which is why Sound never drifted.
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
		graphics,
		game,
		sound, // generated per channel, not table-driven (see the note above)
		system,
		debug,
	};

	// which control draws the row. `info` is a System read-out: a live value with no control at all.
	enum class kind : std::uint8_t
	{
		toggle,
		dropdown,
		slider,
		info,
	};

	// A named SECTION within a category - an explicit heading drawn above its rows, so a long page reads
	// as a few labelled groups instead of one undifferentiated list. Entries are stored grouped and in
	// order, so a surface simply draws a heading whenever the section changes from the previous entry
	// and never needs to know which settings belong where.
	//
	// This is a plain label rather than an enum on purpose: sections are presentation, a category may
	// have as many as it needs, and adding one should not mean touching a type.

	// Stable identity for one setting. The VALUE is never persisted - settings serialise by their own
	// names in client.json - so these may be reordered freely; they exist to bind a row to a control.
	enum class setting_id : std::uint16_t
	{
		// --- graphics ---
		resolution,
		window_mode,
		aspect_ratio,
		refresh_rate,
		vsync,
		ui_scale,
		bar_scale,
		cursor_scale,
		antialiasing,
		shadows,
		tree_sway,
		invisibility_ripple,
		ornate_damage_numbers,

		// --- game ---
		show_stat_values,
		stat_format,
		show_exp_value,
		exp_format,
		fps_readout,
		show_minimap,
		ground_names,
		chat_resizable,
		dont_warn_drop,
		dont_warn_sell,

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
		debug_overview,
		debug_free_cam,
		debug_run,
		debug_shadow,
		debug_zoom,
		debug_minimap,
		debug_light_overlay,
		debug_depth_overlay,
		debug_depth_lit,
		debug_overexpose,
		debug_cloud_occlusion,
		debug_legacy_ambient,

		count,
	};

	// The window_mode dropdown's option indices, named because two OTHER rows' availability depends on the
	// pick (the resolution does not apply borderless; the aspect does not apply windowed) and a surface must
	// be able to ask that question without re-deriving the order from the option list.
	constexpr int window_mode_option_windowed = 0;
	constexpr int window_mode_option_borderless = 1;
	constexpr int window_mode_option_exclusive = 2;

	// The live display lists the two runtime-option rows are built from. The catalog never sees a renderer
	// (see apply_flags): the SURFACE queries the display and hands the raw values in here, so the option
	// wording and the index->value mapping still live beside the rest of the table. Empty spans are legal -
	// a surface with no display rows in play simply leaves them unset.
	struct runtime_options
	{
		// (width, height) pairs, in the order the resolution dropdown lists them
		std::span<const std::pair<int, int>> resolutions;
		// whole-Hz rates, in the order the refresh dropdown lists them; the stored 0 means "unlimited"
		std::span<const int> refresh_rates;
	};

	// The live settings a binding reads and writes. Deliberately NOT one merged struct: graphics / game /
	// audio each persist to their own section of client.json and are owned by the application, not by this
	// table - a surface simply passes the three it already holds (see screen_context).
	struct settings_bundle
	{
		graphics_settings& graphics;
		game_settings& game;
		sound_settings& sound;
		runtime_options display{};
	};

	// The value of ONE setting in the single shape every control speaks: a toggle is a bool, a dropdown is
	// the INDEX of its option, a slider is a float. A tagged struct rather than std::variant so it stays
	// trivially copyable and usable from the constexpr binding table.
	//
	// `none` means "no value to show": a read that cannot resolve one (a stored resolution the display no
	// longer lists) leaves the control where it is, which is exactly what the hand-written scans it
	// replaces did.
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

	// The SIDE EFFECTS a change asks its surface to run, once the write itself has landed. The write is
	// always a plain field assignment; everything that needs a renderer, the window, the font bake or the
	// config file is declared here and performed by the surface - which is why this table needs none of
	// them. A surface runs them in one fixed order (see run_applies): window, fonts, display, audio, then
	// the persists, so "apply then save" holds however many flags a row carries.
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
	};

	[[nodiscard]] constexpr apply_flags operator|(apply_flags left, apply_flags right)
	{
		return static_cast<apply_flags>(static_cast<std::uint8_t>(left) | static_cast<std::uint8_t>(right));
	}

	[[nodiscard]] constexpr bool has_flag(apply_flags set, apply_flags one)
	{
		return (static_cast<std::uint8_t>(set) & static_cast<std::uint8_t>(one)) != 0;
	}

	// The binding itself. Captureless lambdas, so these stay plain function pointers and the whole table
	// stays constexpr - no allocation, no std::function, and a row that reads one field and writes another
	// is visible on the same line as its label.
	using read_fn = setting_value (*)(const settings_bundle&);
	using write_fn = void (*)(settings_bundle&, setting_value);
	// A dropdown whose options come from the live display rather than the static table (see options_for).
	using option_list_fn = std::vector<std::string> (*)(const runtime_options&);

	struct entry
	{
		setting_id id;
		kind control;
		// lang.json ID, not text - resolve with lang::get. Both surfaces used to hand-list literals,
		// which is how the same setting ended up reading "UI Scale" in one and "UI scale" in the other.
		std::string_view label;
		// lang.json id for the one-line explanation shown when the cursor rests on the row's label. Also an
		// id rather than text, for the same reason - and declared HERE so both surfaces show the same
		// wording. EMPTY suppresses the hint (the System read-outs, which explain themselves).
		std::string_view hint;
		// lang.json id for the heading this row sits under; EMPTY means no heading (a category whose
		// rows are all one unnamed group, like System's read-outs)
		std::string_view section;
		// --- the binding: which live field this row IS -------------------------------------------------
		// Reads the field into the control's shape / writes the control's value back. Both null for the
		// System read-outs, which are not settings at all (they resolve from the session and the renderer).
		read_fn read = nullptr;
		write_fn write = nullptr;
		// What the surface must run after a write for the change to take effect (and be remembered).
		apply_flags on_change = apply_flags::none;
		// Non-null only for a dropdown whose list is built from the live display (resolution, refresh
		// rate); everything else uses options_for's static list.
		option_list_fn options = nullptr;
		// draw a small "Preview" button after the control (the scale rows, which are easier to judge live)
		bool has_preview = false;
	};

	// Every entry of a category, in display order and grouped by section. Empty for `sound` (generated)
	// and, in release builds, for `debug`.
	[[nodiscard]] std::span<const entry> entries_of(category which);

	// The catalog row for one id, or nullptr when the id has none in this build (the Debug rows outside
	// DEF_CLAUDE_TESTING).
	[[nodiscard]] const entry* entry_of(setting_id which);

	// The lang.json ids of a dropdown's options, in the order the control lists them - so the option TEXT
	// is declared once for both surfaces, exactly like the labels. Both used to hand-list the same option
	// strings as literals; nothing kept the two copies in step, and the strings could not be translated.
	// The INDEX is the value: option i maps to the i-th enum value / preset, so these may never be
	// reordered without moving the matching preset table (which now lives beside them - see the .cpp).
	// Empty for a non-dropdown or a list built at runtime (the resolution and refresh-rate lists, which
	// come from the display and are reached through the entry's own `options` instead).
	[[nodiscard]] std::span<const std::string_view> options_for(setting_id which);

	// A dropdown's option TEXT, ready for the control: the row's runtime list when it has one, otherwise
	// options_for resolved through lang. One call, so a caller never has to know which kind a row is.
	[[nodiscard]] std::vector<std::string> option_texts(const entry& def, const runtime_options& display);

	// The category's own heading / tab label, as a lang.json id.
	[[nodiscard]] std::string_view label_of(category which);

	// Categories a build actually shows, in DISPLAY ORDER (System, Graphics, Game, Sound, Debug) -
	// omits Debug outside DEF_CLAUDE_TESTING.
	[[nodiscard]] std::span<const category> active_categories();

} // namespace hb::client::settings_catalog
