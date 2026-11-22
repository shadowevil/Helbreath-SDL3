#pragma once

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)
#include "events.h"
#include "renderer.h"

#include "shared/util/claude_testing.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	struct game_settings;
	struct sound_settings;

	// The game layer the application drives: update() at the fixed simulation step, render() once per frame
	// with the interpolation alpha (0..1 between the previous and current simulation states).
	class game
	{
	public:
		virtual ~game() = default;

		// One-time setup after the renderer exists. debug_start_screen names a boot screen (empty = splash);
		// each persist_* callback saves its live settings object.
		[[nodiscard]] virtual bool initialize(renderer& target, const std::filesystem::path& asset_root,
		                                      std::string_view debug_start_screen, graphics_settings& settings,
		                                      std::function<void()> persist_settings, game_settings& game,
		                                      std::function<void()> persist_game,
		                                      std::function<void()> apply_display, sound_settings& sound,
		                                      std::function<void()> persist_sound) = 0;

		virtual void handle_event(const event& incoming) = 0;
		virtual void update(double step_seconds) = 0;
		virtual void render(renderer& target, double interpolation_alpha) = 0;

		// once per rendered frame after the update step(s), so the socket is serviced at the full frame rate
		virtual void poll_network() {}

		// called at exit BEFORE the socket layer shuts down, so network threads join cleanly
		virtual void close_network() {}

		// the per-frame keyboard modifier state, for screens that need held modifiers (hold-shift-to-run)
		virtual void set_input_modifiers(input_modifiers mods) { static_cast<void>(mods); }

		// the display output size changed; the game re-bakes its TrueType fonts at the new scale
		virtual void on_display_changed(float logical_scale) { static_cast<void>(logical_scale); }

#ifdef DEF_CLAUDE_TESTING
		// agent_bridge get_state: the live game state as a JSON object
		[[nodiscard]] virtual std::string agent_state_json() { return std::string(empty_json_object); }

		// agent_bridge probe_point: forwards a logical point to the active screen's agent_probe
		[[nodiscard]] virtual std::string agent_probe(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			return std::string(empty_json_object);
		}

		// agent_bridge click: what a click at a logical point reaches first (window, bar, minimap, world, ...)
		[[nodiscard]] virtual agent_front agent_front_at(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			return {};
		}

		// agent_bridge reload_pivots (pivot_reload.h): re-reads loaded sheets' pivots from a .hba on disk;
		// an empty argument means every archive / entry / dir
		[[nodiscard]] virtual std::string agent_reload_pivots(std::string_view archive, std::string_view entry,
		                                                      std::string_view dir)
		{
			static_cast<void>(archive);
			static_cast<void>(entry);
			static_cast<void>(dir);
			return std::string(empty_json_object);
		}

		// agent_bridge reload_lights (light_reload.h): re-reads light_emitters.json (the dev override, else the
		// archive's copy) and swaps it in on success; the reply carries the entry counts and every warning
		[[nodiscard]] virtual std::string agent_reload_lights()
		{
			return std::string(empty_json_object);
		}

		// HB-0723: whether an MCP agent is connected to the bridge, told every frame; the entered world tells the
		// server (agent_flags) and clears it again on disconnect
		virtual void agent_attached(bool attached) { static_cast<void>(attached); }

		// agent_bridge kill_player: the entered world sends net::debug_kill_request; false anywhere else
		[[nodiscard]] virtual bool agent_debug_kill() { return false; }

		// agent_bridge set_status: asks the server to put a status on the player or a creature in view
		// (net::debug_status_request); `detail` names what went out, or why it did not
		[[nodiscard]] virtual bool agent_debug_status(std::string_view status, std::uint32_t duration_ms,
		                                              std::uint32_t target_object_id, std::string& detail)
		{
			static_cast<void>(status);
			static_cast<void>(duration_ms);
			static_cast<void>(target_object_id);
			detail = "no world to ask";
			return false;
		}

		// agent_bridge preview_status: paints a status's body treatment on the local player only, nothing
		// sent (spells.md 4.50); an empty name releases it
		[[nodiscard]] virtual bool agent_preview_status(std::string_view internal_name)
		{
			static_cast<void>(internal_name);
			return false;
		}

		// agent_bridge widgets: the active screen's controls, front to back, in logical coordinates
		[[nodiscard]] virtual std::vector<agent_widget> agent_widgets() { return {}; }

		// agent_bridge world commands (entities, tile_to_screen, walk_to, set_time_of_day): the reply as a JSON
		// object, or false with `error`
		[[nodiscard]] virtual bool agent_world(const agent_world_request& request, std::string& reply_json,
		                                       std::string& error)
		{
			static_cast<void>(request);
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge model_atlas (3D player models, wave 5): poses both models in a fixed showcase, runs the model
		// pre-pass and writes the atlas to output_path as a PNG; the reply names each cell, or false with `error`
		[[nodiscard]] virtual bool agent_model_atlas(renderer& target, const std::filesystem::path& output_path,
		                                             std::string& reply_json, std::string& error)
		{
			static_cast<void>(target);
			static_cast<void>(output_path);
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge set_player_models (wave 6): sprite (off) or 3D (on) player bodies, switched live; the reply says
		// whether the models can run here, what the last frame drew and the atlas and composite's state (`target`)
		[[nodiscard]] virtual bool agent_set_player_models(bool on, const renderer& target, std::string& reply_json,
		                                                   std::string& error)
		{
			static_cast<void>(on);
			static_cast<void>(target);
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge doll_probe: the character sheet's 3D doll held at `time_ms` of its breath and sway (nullopt: the
		// live clock), its shape key switched by `morph` (nullopt: unchanged), and the last draw's placement and grips
		[[nodiscard]] virtual bool agent_doll_probe(std::optional<int> time_ms, std::optional<bool> morph,
		                                            std::optional<bool> underwear, std::string& reply_json,
		                                            std::string& error)
		{
			static_cast<void>(time_ms);
			static_cast<void>(morph);
			static_cast<void>(underwear);
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge model_items_probe (3D items): for each body drawn from a model last frame, the worn pieces drawn
		// as meshes and those left to the sprites, its hidden cover zones and overlay count
		[[nodiscard]] virtual bool agent_model_items_probe(std::string& reply_json, std::string& error)
		{
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge self_tests: the content-cache, item-affix and player-model suites, run once each; the reply is
		// {suites:[{name, passed, total, ok, fails:[...]}], ok}
		[[nodiscard]] virtual bool agent_self_tests(std::string& reply_json, std::string& error)
		{
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge model_bench (wave 9): `count` client-side dummy players around the local one, bodies drawn as
		// sprites or models, timed over `seconds` of frames after a warm-up; false (with `error`) when it cannot start.
		// The reply is collected by agent_model_bench_result once the window closes. `lineup`: every dummy stands, its
		// look and facing walked in order (in_game_screen::agent_bench_spawn), so a sprite run and a model run compare.
		[[nodiscard]] virtual bool agent_model_bench_start(int count, bool models, double seconds, bool lineup,
		                                                   std::string& error)
		{
			static_cast<void>(count);
			static_cast<void>(lineup);
			static_cast<void>(models);
			static_cast<void>(seconds);
			error = "no game";
			return false;
		}
		// True once, with the finished bench's reply (a JSON object); false while one runs or none has finished.
		[[nodiscard]] virtual bool agent_model_bench_result(std::string& reply_json)
		{
			static_cast<void>(reply_json);
			return false;
		}

		// agent_bridge markers: called by the application after every present, so the first present of a new screen
		// can be journalled (ui.screen / first_frame_presented)
		virtual void agent_frame_presented() {}

		// agent_bridge set_audio: applies the mixer change live on any screen, saves it only when asked; the reply is
		// the resulting mixer as a JSON object, or false with `error`
		[[nodiscard]] virtual bool agent_set_audio(const agent_audio_request& request, std::string& reply_json,
		                                           std::string& error)
		{
			static_cast<void>(request);
			static_cast<void>(reply_json);
			error = "no game";
			return false;
		}

		// agent_bridge modifiers: a latch OR-ed over the hardware state (the event vocabulary has no key_up);
		// nullopt leaves a key unchanged. Returns the latch, not the effective state.
		virtual input_modifiers agent_set_modifier_latch(std::optional<bool> shift, std::optional<bool> ctrl,
		                                                 std::optional<bool> alt)
		{
			static_cast<void>(shift);
			static_cast<void>(ctrl);
			static_cast<void>(alt);
			return {};
		}
#endif

		// Polled by the application each frame; true ends the run loop cleanly.
		[[nodiscard]] virtual bool wants_quit() const
		{
			return false;
		}

#ifdef DEF_CLAUDE_TESTING
	private:
		static constexpr std::string_view empty_json_object = "{}"; // the agent hooks' "nothing to report"
#endif
	};

} // namespace hb::client
