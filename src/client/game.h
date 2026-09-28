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

	// Base interface for the game layer. The application layer drives it: events are routed
	// in, update() runs at the fixed simulation step (possibly several times per frame),
	// render() runs once per frame with the accumulator's interpolation alpha (0..1, how far
	// between the previous and current simulation states the frame falls).
	class game
	{
	public:
		virtual ~game() = default;

		// One-time setup after the renderer exists: bootstrap assets (loading screen,
		// cursor, fonts) load here, synchronously, before the first frame.
		// debug_start_screen (agent/test tooling) boots directly into a named screen;
		// empty = the normal splash boot. settings is the live, mutable graphics settings (screens may
		// flip e.g. the camera zoom); persist_settings saves them (the application owns the config path).
		// sound/persist_sound mirror that pair for the audio mixer.
		[[nodiscard]] virtual bool initialize(renderer& target, const std::filesystem::path& asset_root,
		                                      std::string_view debug_start_screen, graphics_settings& settings,
		                                      std::function<void()> persist_settings, game_settings& game,
		                                      std::function<void()> persist_game,
		                                      std::function<void()> apply_display, sound_settings& sound,
		                                      std::function<void()> persist_sound) = 0;

		virtual void handle_event(const event& incoming) = 0;
		virtual void update(double step_seconds) = 0;
		virtual void render(renderer& target, double interpolation_alpha) = 0;

		// Called once per rendered frame (after the fixed update step(s), before render) - decoupled from the
		// 60Hz sim so the active screen can service its network socket at the full frame rate: requests go out
		// and replies are read promptly rather than waiting on the next simulation tick. Default no-op.
		virtual void poll_network() {}

		// Per-frame keyboard modifier state (polled by the application). Default no-op; the real game stores
		// it for screens that need "held" modifiers (e.g. hold-shift-to-run).
		virtual void set_input_modifiers(input_modifiers mods) { static_cast<void>(mods); }

		// Called by the application when the display output size changes (fullscreen toggle, resolution
		// change). The game re-bakes its vector (TrueType) fonts crisp at the new scale. Default no-op.
		virtual void on_display_changed(float logical_scale) { static_cast<void>(logical_scale); }

#ifdef DEF_CLAUDE_TESTING
		// Agent-bridge hook (agent_bridge.h): a JSON OBJECT (as a string) describing the live game state -
		// active screen id, transition flag, cursor, tracked mouse. The external MCP server reads it through
		// the bridge's get_state command to see what the client is doing. Default "{}".
		[[nodiscard]] virtual std::string agent_state_json() { return "{}"; }

		// Agent-bridge coordinate probe (agent_bridge.h probe_point command): forward a LOGICAL point to the
		// active screen's agent_probe so the harness can verify translation and aim clicks. Default "{}".
		[[nodiscard]] virtual std::string agent_probe(int logical_x, int logical_y)
		{
			static_cast<void>(logical_x);
			static_cast<void>(logical_y);
			return "{}";
		}

		// Agent-bridge live pivot reload (agent_bridge.h reload_pivots command; pivot_reload.h): re-read the
		// frame PIVOTS of the loaded sheets from a .hba on disk and write them into those sheets in place,
		// so an anchor authored in the HBA Workbench appears without restarting the client. An empty
		// argument means "everything": archive = every .hba in the watched directory, entry = every sheet,
		// dir = the directory already resolved. Returns a JSON OBJECT (as a string) saying what it applied,
		// so a caller can tell a no-op from a real reload. Default "{}" (a game holding no live sheets).
		[[nodiscard]] virtual std::string agent_reload_pivots(std::string_view archive, std::string_view entry,
		                                                      std::string_view dir)
		{
			static_cast<void>(archive);
			static_cast<void>(entry);
			static_cast<void>(dir);
			return "{}";
		}

		// Agent-bridge testing kill (agent_bridge.h kill_player command): forward "kill the character I am
		// playing" to the active screen, which SENDS net::debug_kill_request and changes nothing locally.
		// Death then arrives over the wire exactly as a creature's lethal blow does, so the client and the
		// server can never disagree about whether the player is dead. Returns false when there is no screen
		// that can ask (anything but the entered world). Default false.
		[[nodiscard]] virtual bool agent_debug_kill() { return false; }

		// Agent-bridge STATUS BODY-VISUAL PREVIEW (agent_bridge.h `preview_status` command): paint the body
		// treatment authored in data/statuses.json for `internal_name` on to the LOCAL player, as if a status
		// of that name were on them, and hold it until the name is cleared (an empty name releases it).
		//
		// IT IS A RENDER PREVIEW AND NOTHING ELSE. It applies no status, tells the server nothing, changes no
		// gameplay and is not seen by any other client - it reaches exactly one field, the local body's
		// overlay fade, and the fade's own ramps still run. That is the point: a body visual can be built and
		// looked at before the status that will apply it exists server-side, which is the position Berserk
		// and Invisibility are in (spells.md 4.50 items 18 and 20 - the render half is client-only work, the
		// statuses are not seeded).
		//
		// It is NOT a way to fake a status: the icon bar, the aura and every gate read the server's list and
		// are untouched by this, so a preview looks exactly like what it is. Returns false when there is no
		// entered world, or when statuses.json authors no body treatment under that name. Default false.
		[[nodiscard]] virtual bool agent_preview_status(std::string_view internal_name)
		{
			static_cast<void>(internal_name);
			return false;
		}

		// Agent-bridge WIDGET DISCOVERY (agent_bridge.h `widgets` / `widget_click`): the active screen's
		// interactive controls, front to back in hit-test order, in LOGICAL coordinates. Default: none.
		[[nodiscard]] virtual std::vector<agent_widget> agent_widgets() { return {}; }

		// Agent-bridge HELD-MODIFIER LATCH (agent_bridge.h `modifiers` command). set_input_modifiers
		// overwrites the shared modifier state from the hardware EVERY frame, so a held modifier is not
		// injectable at all through the event path - there is no key_up in the event vocabulary, so a `key`
		// command can never express one either. The latch is OR-ed over the hardware state instead, which is
		// what makes Alt criticals, Shift run/dash and the held-Ctrl unsafe-attack override reachable from a
		// test.
		//
		// A nullopt leaves that key's latch exactly as it was, so {"alt": true} does not silently release a
		// held shift. `false` RELEASES the latch rather than forcing the key off: someone holding the key on
		// the real keyboard is a legitimate second input source and must keep working. Returns the resolved
		// LATCH (not the effective state), so a caller can always see what it is holding.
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
