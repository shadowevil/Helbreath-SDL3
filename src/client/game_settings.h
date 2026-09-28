#pragma once

#include "graphics_settings.h" // default_camera_zoom (the debug camera-zoom default)

#include <cstdint>
#include <filesystem>

namespace hb::client
{

	// How the HUD vital-bar value text reads when shown (the format dropdown beside the show-values toggle).
	enum class stat_value_format : std::uint8_t
	{
		numeric,     // "84"       - the current value alone
		current_max, // "84 / 120" - current over maximum
		percentage,  // "70%"      - current as a percent of maximum
	};

	// How the HUD experience-bar value text reads when shown (the format dropdown beside the show-exp toggle).
	// Drawn centered over the exp bar (unlike the right-aligned HP/MP value). "next" is the experience the next
	// level requires; "current" is the experience earned into the current level.
	enum class exp_value_format : std::uint8_t
	{
		percentage,   // "42%"           - progress into the current level as a percent
		next_level,   // "31623"         - the experience the next level requires
		current_next, // "12345 / 31623" - current experience into the level over that requirement
	};

	// Which FPS read-out lines the on-screen counter shows: the eight combinations of the three independent
	// lines (current framerate / running average / 1% low), in the settings dropdown's order (None first).
	enum class fps_display : std::uint8_t
	{
		none,            // nothing shown
		fps,             // current
		fps_average,     // current + average
		fps_average_low, // current + average + 1% low
		fps_low,         // current + 1% low
		average_low,     // average + 1% low
		average,         // average
		low,             // 1% low
	};

	// Which of the three lines a given fps_display includes (so the counter does only the work it needs).
	[[nodiscard]] constexpr bool fps_shows_current(fps_display mode)
	{
		return mode == fps_display::fps || mode == fps_display::fps_average ||
		       mode == fps_display::fps_average_low || mode == fps_display::fps_low;
	}

	[[nodiscard]] constexpr bool fps_shows_average(fps_display mode)
	{
		return mode == fps_display::fps_average || mode == fps_display::fps_average_low ||
		       mode == fps_display::average_low || mode == fps_display::average;
	}

	[[nodiscard]] constexpr bool fps_shows_one_percent(fps_display mode)
	{
		return mode == fps_display::fps_average_low || mode == fps_display::fps_low ||
		       mode == fps_display::average_low || mode == fps_display::low;
	}

	// minimap LOD modes as an int (mirrors minimap_zoom in minimap.h): 0 full-out, 1 mid, 2 zoomed-in. Stored
	// as an int here so this lightweight settings struct does not pull in the minimap (renderer) headers.
	constexpr int default_minimap_zoom = 1; // minimap_zoom::mid

	// How the Alt key reveals ground-item name labels: hold to show them only while held, or toggle on/off with
	// each press (the Settings Game-tab dropdown picks between them).
	enum class ground_names_mode : std::uint8_t
	{
		hold,   // labels show only while Alt is held
		toggle, // each Alt press flips the labels on/off
	};

	// Player-facing gameplay/UI preferences, the non-graphics counterpart to graphics_settings. Persisted to
	// the "game" section of client.json (graphics owns the "graphics" section); a missing section falls back
	// to these defaults. Read by the in-game HUD and the FPS counter; written by the settings dialog.
	struct game_settings
	{
		// HUD vital-bar value text: whether the HP/MP bars show their numeric value, and in which format.
		bool show_stat_values = false;
		stat_value_format stat_format = stat_value_format::numeric;
		// HUD experience-bar value text: whether the exp bar shows its value (centered), and in which format.
		bool show_exp_value = false;
		exp_value_format exp_format = exp_value_format::percentage;
		// FPS read-out: which of the three lines (current / average / 1% low) the on-screen counter shows.
		fps_display fps = fps_display::none;
		// the corner minimap widget: shown when on AND the current map actually has minimap data. Toggled from the
		// Game tab and by Ctrl+M.
		bool show_minimap = true;
		// how the Alt key reveals ground-item name labels (hold while pressed, or toggle on each press).
		ground_names_mode ground_names = ground_names_mode::hold;
		// whether to show a confirmation before dropping an item on the ground (the "Don't warn me before
		// dropping items" Game-tab toggle stores its INVERSE: checked = warn_before_dropping false).
		bool warn_before_dropping = true;
		// whether the shop's sell confirmation is skipped ("Skip this dialog" ticked on a sell confirm);
		// persisted like the drop warning so the choice survives the session.
		bool shop_skip_sell_confirm = false;
		// whether the chat log offers its bottom-right RESIZE GRIP. Default on. Turning it off hides the grip
		// and LOCKS the log at whatever size it currently has - it deliberately does NOT snap back to the
		// default, because losing a size someone set on purpose is worse than keeping one they cannot change
		// (.claude/design/plans/completed/chat_system.md).
		bool chat_resizable = true;
		// The chat log's SIZE in LOGICAL px, as the grip left it. 0 means "never set" and the overlay uses its
		// own default (375 x 104) - which is why the numbers are not repeated here: chat_overlay.h owns the
		// default and the 200-512 x 39-260 bounds, and clamps whatever it reads back out of this on LOAD, so
		// a hand-edited or stale value can never produce a box the grip could not have made.
		//
		// Written when a resize drag ENDS and on the double-click reset, never per frame while dragging.
		// Independent of chat_resizable above: turning resizing off locks the size, and the stored size still
		// applies at boot, so "off" preserves the player's choice instead of reverting it.
		int chat_log_width = 0;
		int chat_log_height = 0;
		// SAFE ATTACK MODE, the Ctrl+A latch: true PROTECTS allies and the caster from your own swings and
		// area spells. It lives here rather than in in_game_screen because it has to SURVIVE A LOGIN - it was
		// a bare member re-seeded from a literal at every construction, so a player who turned it off got it
		// back on their next character select and read that (correctly) as the setting not being retained
		// (user, 2026-09-08). It is a combat preference, not a graphics one, which is why it is in this
		// section beside warn_before_dropping and the shop confirm rather than in "graphics".
		//
		// It is a bool, so it has no third state to range-check into: a JSON value of any other type throws
		// inside load_game_settings' try and takes the whole section back to these defaults with a warning,
		// which is the same protection the other flags here get.
		//
		// DEFAULT FALSE (user, 2026-09-08). It shipped true and that made notice_code::safe_mode_forbids the
		// first thing a new player met - every field spell refused on the first cast until they found Ctrl+A -
		// rather than the explanation for an unusual refusal it is meant to be. The notice is unchanged; it is
		// now reached by latching protection ON, which is the deliberate act it should follow.
		bool safe_attack = false;

		// STUDYING with a teacher (.claude/design/plans/completed/magic-shop.md sect. 5c.1, PM amendment 2026-09-15): once the
		// circle the player is reading no longer holds a row in spell_study_state::learnable, move to the
		// next circle that does (searching upward, then wrapping to the lowest; staying put when nothing
		// anywhere is learnable) - the same scan begin_study's OPENING page already runs, reused rather than
		// duplicated. OFF leaves a studying book exactly where a learn left it, which is sect. 5c.1's
		// original line. The toggle lives in the study dialog's own footer, beside the circle strip - it
		// means nothing outside an open study session, unlike the confirmations the Settings screen lists,
		// so it does not belong in that catalog (settings_catalog.h).
		//
		// DEFAULT ON (user, 2026-09-15: "let's go ahead and implement it... default on").
		bool spell_study_auto_advance = true;

		// --- dev-only (DEF_CLAUDE_TESTING) view-state, session-only (never persisted to client.json) ---
		// The Settings Debug tab and the keyboard shortcuts both drive these; the in-game screen reads them
		// each frame and applies the effects, so the tab and the keys stay a single source of truth.
		bool debug_perf = false;     // the on-screen performance overlay (draw cost + tile count)
		bool debug_grid = false;     // the tile-boundary lattice (key g)
		bool debug_path = false;     // the planned-path overlay (key p)
		bool debug_tints = false;    // teleport/object/non-walkable tile tints (key h)
		bool debug_object_ids = false; // a display-id label at each map object's art corner
		bool debug_overview = false; // whole-map overview - every tile (key v)
		bool debug_free_cam = false; // detach the camera and pan it with the arrow keys (key c)
		float debug_camera_zoom = default_camera_zoom; // the camera zoom-out factor (key z)
		int debug_minimap_zoom = default_minimap_zoom; // minimap LOD mode (keys +/- and the wheel)
		// the in-world light diagnostics: the ray toward the sun, its ground marker, and the text read-out.
		// The sky itself is SERVER-owned - the client steering fields that once sat here (time, wobble,
		// cloud density, weather) went with the Debug-tab sliders and dropdowns that drove them.
		bool debug_light_overlay = false;
		// Shows the DEPTH STAMP over the world: red is the tile row, green the column, and anywhere the world
		// shows through is ground nothing stamped. It exists because the stamp is a buffer nobody ever sees -
		// the compare shader reads it - so without a way to look at it a wrong row is invisible until the
		// lighting built on top of it looks subtly wrong for reasons that do not point back here.
		bool debug_depth_overlay = false;
		// The A/B gate for depth-aware light, ON by default because that is the shipping behaviour. Turning it
		// off makes every light wash the frame the way it did before the depth compare existed, IN THE SAME
		// FRAME - which is the only honest comparison available, since the world clock is server-driven and
		// never stops, so the same night moment cannot be captured twice across two builds.
		// ON IS A REQUEST, NOT A GUARANTEE: in_game_screen ands this with renderer::depth_lit_available(), so
		// on a backend that cannot attach a fragment shader every light washes the frame with this left on.
		bool debug_depth_lit = true;
		// A/B for the OVER-EXPOSE LAYER, on by default because it is the shipping behaviour.
		//
		// IT GATES THREE FEATURES, NOT JUST THE LAYER, which is what anyone reading a frame time off it has to
		// know. Everything in_game_screen draws between begin_overexpose_layer and its matching end sits in the
		// same `if`: the sun and moon LIGHT SHAFTS, every effect's and spell's CORE tier, and every path
		// emitter's CHANNEL CORE (the lightning bolt's). Off, all three are skipped outright rather than
		// redirected anywhere; the one pass that draws either way is the lamp halo/core loop below that block,
		// which then lands straight on the composited world - arithmetically where the layer put it anyway,
		// since saturating addition is associative. So the switch measures three features plus one full-screen
		// clear+composite against none of them, not the buffer on its own. Separating the gate from the
		// features is a change in in_game_screen, not a wording problem here.
		//
		// It exists to make the layer's COST measurable. Each lit effect now runs its lightmap twice - spill
		// into the multiply layer, core into this one - and each spends its amount as whole additive passes,
		// so a screen full of bright effects multiplies the light draws rather than adding to them. Whether
		// that is what costs frames is a measurement, not a guess.
		bool debug_overexpose = true;
		// A/B for cloud OCCLUSION. It compares the two OPERATORS, and only those: the same puffs land in the
		// same places at the same alpha either way. On, they go into a shadow mask and multiply, so coverage a
		// leaves S * (1 - a) of the sky's light. Off, they alpha-blend a coloured shade over the light buffer,
		// which is S * (1 - a) + T * a - the identical fraction removed, plus a floor of the shade's authored
		// colour. That floor is the whole difference, and losing it is the thing worth judging side by side:
		// what remains under a cloud with this on is whatever the moon and the skyglow give.
		//
		// OFF IS NOT THE OLD FRAME, and the two claims that used to stand here were both false. That frame also
		// carried a flat per-cover ambient dimming (weather's cloud_tuning::gloom, 0.03 / 0.08 / 0.14 across
		// light / cloudy / dense) which is now gone from BOTH branches - see the note in draw_cloud_shadows for
		// why it cannot be restored from that side. And neither branch dims a lamp: in_game_screen runs both at
		// the same point, after the celestial fills and before the first local pool, so no local light is on
		// the buffer for either operator to touch. Lamps punching through an overcast is that ordering's doing,
		// not this setting's.
		bool debug_cloud_occlusion = true;
		// A/B gate for the lighting rework: when the light layer stops being CLEARED to one blended ambient
		// and starts BLACK with the sun and the moon adding into it, this flips a frame back to the old
		// model so the two can be judged side by side without a rebuild. The world clock is server-driven
		// and never stops, so the same dawn moment cannot be captured twice across two builds - a flip
		// inside one session is the only comparison the clock cannot confound.
		// NOTHING READS THIS YET. The branch it gates arrives with the inversion itself; it lands ahead of
		// that change so the instrument is never behind the thing it measures.
		// It is compiled into release builds like the rest of this block (the dev-only heading above is a
		// convention, not an #ifdef) - only the Debug-tab row and the render branch are gated.
		bool debug_legacy_ambient = false;

		// the run latch (Ctrl+R): walk vs run when no shift is held. Gameplay state, session-only.
		bool run_toggle = false;
	};

	// Loads the "game" section from config_path (client.json). Never throws: a parse failure logs and falls
	// back to defaults. Does not provision the file (graphics owns first-run creation).
	[[nodiscard]] game_settings load_game_settings(const std::filesystem::path& config_path);

	// Writes the settings into the "game" section of config_path, preserving every other section (the
	// "graphics" block) via read-modify-write. Returns false on failure (logged). Only the persisted
	// preferences are written; the session-only dev view-state above is never saved.
	bool save_game_settings(const game_settings& settings, const std::filesystem::path& config_path);

} // namespace hb::client
