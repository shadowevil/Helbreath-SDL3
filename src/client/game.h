#pragma once

#include "events.h"
#include "renderer.h"

#include "shared/util/claude_testing.h"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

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
#endif

	// Polled by the application each frame; true ends the run loop cleanly.
	[[nodiscard]] virtual bool wants_quit() const
	{
		return false;
	}
};

} // namespace hb::client
