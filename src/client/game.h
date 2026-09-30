#pragma once

#include "events.h"
#include "renderer.h"

#include "shared/util/claude_testing.h"

#include "agent_widget.h" // gated internally by DEF_CLAUDE_TESTING (agent_widgets below)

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

	// Base interface for the game layer, driven by the application: events route in, update() runs at
	// the fixed simulation step (possibly several times per frame), render() runs once per frame with
	// the accumulator's interpolation alpha (0..1 between the previous and current simulation states).
	class game
	{
	public:
		virtual ~game() = default;

		// One-time setup after the renderer exists (bootstrap assets load synchronously before the first
		// frame). debug_start_screen boots directly into a named screen (agent/test tooling; empty = normal
		// splash boot). settings/game/sound are the live, mutable settings screens may flip; each persist_*
		// callback saves its pair (the application owns the config path).
		[[nodiscard]] virtual bool initialize(renderer& target, const std::filesystem::path& asset_root,
		                                      std::string_view debug_start_screen, graphics_settings& settings,
		                                      std::function<void()> persist_settings, game_settings& game,
		                                      std::function<void()> persist_game,
		                                      std::function<void()> apply_display, sound_settings& sound,
		                                      std::function<void()> persist_sound) = 0;

		virtual void handle_event(const event& incoming) = 0;
		virtual void update(double step_seconds) = 0;
		virtual void render(renderer& target, double interpolation_alpha) = 0;

		// Called once per rendered frame, after the fixed update step(s), so the active screen can service its
		// network socket at the full frame rate instead of waiting on the next sim tick. Default no-op.
		virtual void poll_network() {}

		// Called once at exit, BEFORE the socket layer shuts down, so network threads join cleanly. Default no-op.
		virtual void close_network() {}

		// Per-frame keyboard modifier state (polled by the application). Default no-op; the real game stores
		// it for screens that need "held" modifiers (e.g. hold-shift-to-run).
		virtual void set_input_modifiers(input_modifiers mods) { static_cast<void>(mods); }

		// Called by the application when the display output size changes (fullscreen toggle, resolution
		// change). The game re-bakes its vector (TrueType) fonts crisp at the new scale. Default no-op.
		virtual void on_display_changed(float logical_scale) { static_cast<void>(logical_scale); }

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge hook (agent_bridge.h get_state): a JSON object describing the live game state - active
		// screen id, transition flag, cursor, tracked mouse. Default "{}".
		[[nodiscard]] virtual std::string agent_state_json() { return "{}"; }

		// Agent-bridge coordinate probe (agent_bridge.h probe_point): forward a logical point to the active
		// screen's agent_probe so the harness can verify translation and aim clicks. Default "{}".
		[[nodiscard]] virtual std::string agent_probe(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			return "{}";
		}

		// Agent-bridge live pivot reload (agent_bridge.h reload_pivots; pivot_reload.h): re-read the loaded
		// sheets' frame pivots from a .hba on disk and write them in place. An empty argument means
		// "everything" for that field (archive/entry/dir). Default "{}" (a game holding no live sheets).
		[[nodiscard]] virtual std::string agent_reload_pivots(std::string_view archive, std::string_view entry,
		                                                      std::string_view dir)
		{
			static_cast<void>(archive);
			static_cast<void>(entry);
			static_cast<void>(dir);
			return "{}";
		}

		// Agent-bridge testing kill (agent_bridge.h kill_player): forward to the active screen, which sends
		// net::debug_kill_request so death arrives over the wire like any other lethal blow. Returns false
		// when no screen can ask (anything but the entered world). Default false.
		[[nodiscard]] virtual bool agent_debug_kill() { return false; }

		// Agent-bridge status body-visual preview (agent_bridge.h preview_status): paints the body treatment
		// authored in data/statuses.json for `internal_name` on the local player only - a render preview with
		// no status applied, nothing sent to the server, invisible to other clients (spells.md 4.50 items 18,
		// 20). An empty name releases it. Returns false when there is no entered world or no such treatment.
		[[nodiscard]] virtual bool agent_preview_status(std::string_view internal_name)
		{
			static_cast<void>(internal_name);
			return false;
		}

		// Agent-bridge widget discovery (agent_bridge.h widgets / widget_click): the active screen's
		// interactive controls, front to back in hit-test order, in logical coordinates. Default: none.
		[[nodiscard]] virtual std::vector<agent_widget> agent_widgets() { return {}; }

		// Agent-bridge held-modifier latch (agent_bridge.h modifiers): OR-ed over the hardware modifier state
		// so a held key (Alt criticals, Shift run/dash, Ctrl unsafe-attack) is reachable from a test even
		// though the event vocabulary has no key_up. nullopt leaves that key's latch unchanged; false
		// releases the latch without forcing the real key off. Returns the resolved latch, not the effective state.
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
	};

} // namespace hb::client
