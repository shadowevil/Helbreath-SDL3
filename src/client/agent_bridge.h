#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_journal.h"
#include "agent_widget.h" // agent_world_request
#include "events.h"

#include "shared/net/tcp_socket.h"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{

	class game;
	class renderer;
	struct agent_widget;
	struct agent_front;

	// The agent test bridge: newline-delimited JSON over localhost TCP for an MCP server, pumped on the main
	// thread after render (so screenshots see the frame). `wait_for` replies frames later: correlate on "id".
	class agent_bridge
	{
	public:
		// Opens the listener on `port`. Returns false (and logs a warning) if the port is
		// unavailable; the client still runs normally, just without the bridge.
		bool start(std::uint16_t port);

		[[nodiscard]] bool is_listening() const
		{
			return m_listener.is_open();
		}

		// An MCP agent is connected right now (HB-0723: such a client tells the server it is a bot).
		[[nodiscard]] bool has_client() const
		{
			return m_client.is_open();
		}

		// Accepts a connection, dispatches complete command lines and settles pending waits. Never blocks.
		// `frame_rendered` is false when this frame drew nothing (a minimized window): the back buffer is stale.
		void poll(game& active_game, renderer& target, bool frame_rendered);

	private:
		using json = nlohmann::json;

		// The wire commands - a contract with src/tools/agent_mcp/agent_mcp.py.
		enum class command : std::uint8_t
		{
			ping,
			get_state,
			probe_point,
			reload_pivots,
			screenshot,
			mouse_move,
			click,
			mouse_down,
			mouse_up,
			wheel,
			key,
			text,
			set_text,
			kill_player,
			set_status,
			preview_status,
			widgets,
			widget_click,
			modifiers,
			journal_drain,
			journal_query,
			journal_config,
			wait_for,
			entities,
			tile_to_screen,
			walk_to,
			set_time_of_day,
			set_god,
			set_audio,
			inject_message,
			path_bench,
			set_item_tint,
			feed_push,
			fishing_auto_strike,
			reload_lights,
			light_clock,
			press_bench,
			set_staff_tags,
			set_tab_width_cap,
			close_window,
			model_atlas,
			set_player_models,
			model_bench,
			doll_probe,
			model_items_probe,
			self_tests,
			unknown,
		};
		static constexpr auto command_names = std::to_array<std::pair<std::string_view, command>>({
			{"ping", command::ping},
			{"get_state", command::get_state},
			{"probe_point", command::probe_point},
			{"reload_pivots", command::reload_pivots},
			{"screenshot", command::screenshot},
			{"mouse_move", command::mouse_move},
			{"click", command::click},
			{"mouse_down", command::mouse_down},
			{"mouse_up", command::mouse_up},
			{"wheel", command::wheel},
			{"key", command::key},
			{"text", command::text},
			{"set_text", command::set_text},
			{"kill_player", command::kill_player},
			{"set_status", command::set_status},
			{"preview_status", command::preview_status},
			{"widgets", command::widgets},
			{"widget_click", command::widget_click},
			{"modifiers", command::modifiers},
			{"journal_drain", command::journal_drain},
			{"journal_query", command::journal_query},
			{"journal_config", command::journal_config},
			{"wait_for", command::wait_for},
			{"entities", command::entities},
			{"tile_to_screen", command::tile_to_screen},
			{"walk_to", command::walk_to},
			{"set_time_of_day", command::set_time_of_day},
			{"set_god", command::set_god},
			{"set_staff_tags", command::set_staff_tags},
			{"set_audio", command::set_audio},
			{"inject_message", command::inject_message},
			{"path_bench", command::path_bench},
			{"set_item_tint", command::set_item_tint},
			{"feed_push", command::feed_push},
			{"fishing_auto_strike", command::fishing_auto_strike},
			{"reload_lights", command::reload_lights},
			{"light_clock", command::light_clock},
			{"press_bench", command::press_bench},
			{"set_tab_width_cap", command::set_tab_width_cap},
			{"close_window", command::close_window},
			{"model_atlas", command::model_atlas},
			{"set_player_models", command::set_player_models},
			{"model_bench", command::model_bench},
			{"doll_probe", command::doll_probe},
			{"model_items_probe", command::model_items_probe},
			{"self_tests", command::self_tests},
		});

		// Agent key names -> the client key_code vocabulary (events.h); the same tokens client.json's hotkeys use.
		static constexpr auto key_names = std::to_array<std::pair<std::string_view, key_code>>({
			{"up", key_code::up},
			{"down", key_code::down},
			{"left", key_code::left},
			{"right", key_code::right},
			{"enter", key_code::enter},
			{"escape", key_code::escape},
			{"backspace", key_code::backspace},
			{"delete", key_code::del},
			{"home", key_code::home},
			{"end", key_code::end},
			{"tab", key_code::tab},
			{"a", key_code::a},
			{"b", key_code::b},
			{"c", key_code::c},
			{"d", key_code::d},
			{"e", key_code::e},
			{"f", key_code::f},
			{"g", key_code::g},
			{"h", key_code::h},
			{"i", key_code::i},
			{"j", key_code::j},
			{"k", key_code::k},
			{"l", key_code::l},
			{"m", key_code::m},
			{"n", key_code::n},
			{"o", key_code::o},
			{"p", key_code::p},
			{"q", key_code::q},
			{"r", key_code::r},
			{"s", key_code::s},
			{"t", key_code::t},
			{"u", key_code::u},
			{"v", key_code::v},
			{"w", key_code::w},
			{"x", key_code::x},
			{"y", key_code::y},
			{"z", key_code::z},
			{"0", key_code::digit_0},
			{"1", key_code::digit_1},
			{"2", key_code::digit_2},
			{"3", key_code::digit_3},
			{"4", key_code::digit_4},
			{"5", key_code::digit_5},
			{"6", key_code::digit_6},
			{"7", key_code::digit_7},
			{"8", key_code::digit_8},
			{"9", key_code::digit_9},
			{"f1", key_code::f1},
			{"f2", key_code::f2},
			{"f3", key_code::f3},
			{"f4", key_code::f4},
			{"f5", key_code::f5},
			{"f6", key_code::f6},
			{"f7", key_code::f7},
			{"f8", key_code::f8},
			{"f9", key_code::f9},
			{"f10", key_code::f10},
			{"f11", key_code::f11},
			{"f12", key_code::f12},
			{"space", key_code::space},
			{"insert", key_code::insert},
			{"page_up", key_code::page_up},
			{"page_down", key_code::page_down},
			{"plus", key_code::plus},
			{"minus", key_code::minus},
			{"shift", key_code::shift},
			{"ctrl", key_code::ctrl},
			{"alt", key_code::alt},
		});

		// A request "space" naming OUTPUT pixels read off a screenshot (mapped through output_to_logical).
		static constexpr std::array<std::string_view, 3> output_space_names{"window", "output", "screenshot"};
		// The `button` argument's values, in mouse_button order (left, right, middle).
		static constexpr std::array<std::string_view, 3> button_names{"left", "right", "middle"};

		// The bridge is a local test surface: loopback only, so it never listens off-box or trips the firewall.
		static constexpr std::string_view loopback_bind_address = "127.0.0.1";

		// The receive scratch buffer is drained repeatedly per poll, so a modest size is fine.
		static constexpr std::size_t receive_chunk_bytes = 4096;
		// Replies are tiny, so a bounded would_block spin drains them without ever hanging the frame.
		static constexpr int max_would_block_spins = 100000;
		// Enough backspaces to empty any client textbox; extras on a shorter field are harmless no-ops.
		static constexpr int default_field_clear_backspaces = 64;

		// model_bench's bounds (wave 9): a crowd past a full screen, and a window inside a test's patience
		static constexpr int max_model_bench_count = 256;
		static constexpr int min_model_bench_seconds = 1; // whole seconds
		static constexpr int max_model_bench_seconds = 60;
		static constexpr int default_model_bench_seconds = 10;
		static constexpr std::string_view model_bench_mode_sprite = "sprite";
		static constexpr std::string_view model_bench_mode_model = "model";

		// wait_for bounds, so a runaway caller cannot turn the bridge into a leak or a hang.
		static constexpr std::size_t max_pending_waits = 8;
		static constexpr int max_wait_timeout_ms = 60000;
		static constexpr int default_wait_timeout_ms = 5000;
		static constexpr std::size_t max_wait_conditions = 16;

		// set_time_of_day's word for "follow the server again"; any other string is refused.
		static constexpr std::string_view time_of_day_off = "off";
		// The sky clock's range: t01 runs [0, 1) and wraps.
		static constexpr double time_of_day_min = 0.0;
		static constexpr double time_of_day_max = 1.0;
		// light_clock's pin range, seconds on the ambient-life clock: any time a session could have reached (a day).
		static constexpr double light_clock_min_seconds = 0.0;
		static constexpr double light_clock_max_seconds = 86400.0;

		// inject_message's `type` names (HB-0395) - a wire contract with the MCP bridge, like the command names.
		static constexpr std::string_view inject_type_script_strings = "script_strings";
		static constexpr std::string_view inject_type_subtitle_changed = "entity_subtitle_changed";
		static constexpr std::string_view inject_type_script_text = "script_text";
		static constexpr std::string_view inject_type_raw = "raw";
		// raw's payload is hex, two digits a byte; the cap keeps one injection inside a sane message size
		static constexpr std::size_t hex_digits_per_byte = 2;
		static constexpr int hex_base = 16;
		static constexpr std::size_t max_inject_raw_bytes = 65535;
		// script_text's `audience` words, in script_text_audience order (notify = 0, announce = 1).
		static constexpr std::array<std::string_view, 2> inject_audience_names{"notify", "announce"};
		// A subtitle `colour` is [r, g, b].
		static constexpr std::size_t inject_colour_channels = 3;

		// path_bench's timed runs per request (HB-0398): the first is cold, the rest give the warm median. A bench
		// holds one frame for every run, so the cap keeps a Debug client inside the world server's patience.
		static constexpr int default_path_bench_repeats = 3;
		static constexpr int max_path_bench_repeats = 20;
		// press_bench's timed runs per shape and build (HB-0748), the median reported; one creature per request, so a
		// Debug brute force of the largest stays inside the world server's patience
		static constexpr int default_press_bench_repeats = 3;
		static constexpr int max_press_bench_repeats = 20;
		static constexpr int max_display_id = 0xFFFF;
		// fishing_auto_strike's delay cap (HB-0715): past the longest pull window plus the server's allowance, a
		// strike is a miss anyway
		static constexpr int max_fishing_auto_delay_ms = 5000;

		// A journal run collapses into one counted row from this length; a run of one is a lone event.
		static constexpr std::size_t min_coalesced_run = 2;

		// dump()'s own defaults (compact, space fill, UTF-8 kept), restated only to reach the replace handler.
		static constexpr int compact_dump_indent = -1;
		static constexpr char dump_indent_char = ' ';
		static constexpr bool dump_ensure_ascii = false;
		static constexpr std::string_view invalid_json_reply = R"({"ok":false,"error":"invalid json"})";

		// One wait_for condition: an EVENT form (channel prefix, optional type, and `match` keys that must
		// agree with the event's data) or a STATE form (a get_state key that must equal a value).
		struct wait_condition
		{
			bool is_state = false;
			std::string channel;        // event form: dotted prefix selector ("" / "*" = any channel)
			std::string type;           // event form: empty matches any type on the channel
			json match;                 // event form: the required data keys (an object; may be empty)
			journal_data_filter data;   // event form: `object_id` / `message_contains`, as a journal read takes them
			std::string state_key;      // state form: the get_state key to read
			json equals;                // state form: the value that key must equal
			json source;                // the caller's own condition object, echoed back in `matched`
		};

		// A wait_for held across frames, answered on a match or its deadline; dropped if the client leaves.
		struct pending_wait
		{
			json request_id;
			std::vector<wait_condition> conditions;
			std::uint64_t trail_since = 0;  // the `since` the reply's journal trail is drained from
			std::uint64_t scan_seq = 0;     // the next journal seq this wait has yet to examine
			std::uint64_t match_from = 0;   // where matching STARTED; scan_seq walks on from it, this does not
			std::chrono::steady_clock::time_point deadline{};
			bool settled = false;           // answered this pass; retired after the sweep
		};

		// Argument readers. Each reports a wrong-typed argument through `error` (naming it) instead of
		// letting nlohmann throw into the frame pump; absent or null keeps the fallback.
		template <typename value_type>
		[[nodiscard]] static bool read_arg(const json& args, std::string_view key, value_type fallback,
		                                   value_type& out, std::string& error);
		// Tri-state: absent leaves that modifier's latch alone, which a plain bool with a default cannot say.
		[[nodiscard]] static bool read_optional_bool(const json& args, std::string_view key,
		                                             std::optional<bool>& out, std::string& error);
		// A whole-number argument: absent or null leaves it unset, a non-integer is refused.
		[[nodiscard]] static bool read_optional_int(const json& args, std::string_view key, std::optional<int>& out,
		                                            std::string& error);
		// A journal-window bound, read signed and floored at zero (a negative would wrap past the ring).
		[[nodiscard]] static bool read_optional_bound(const json& args, std::string_view key,
		                                              std::optional<std::uint64_t>& out, std::string& error);
		// Absent or null = no restriction on that axis; `what` names the element type in the error.
		[[nodiscard]] static bool read_string_list(const json& args, std::string_view key, std::string_view what,
		                                           std::vector<std::string>& out, std::string& error);
		[[nodiscard]] static bool read_envelope(const json& request, std::string& out_cmd, json& out_args,
		                                        std::string& error);
		[[nodiscard]] static bool read_journal_selector(const json& args, journal_selector& out, std::string& error);
		// `object_id` (any entity-id key equals it) and `message_contains` (a substring of the `message` string).
		[[nodiscard]] static bool read_data_filter(const json& args, journal_data_filter& out, std::string& error);
		// A bound pair that can hold nothing is refused rather than answered with an empty page.
		[[nodiscard]] static bool read_journal_window(const json& args, journal_window& out, std::string& error);
		// Reads x / y / space for every pointer command; screenshot spaces map through output_to_logical.
		[[nodiscard]] static bool resolve_xy(const json& args, renderer& target, int& out_x, int& out_y,
		                                     std::string& error);
		// The shift / ctrl flags and the button every click-shaped command shares: `button` left|right|middle,
		// or the older `right` bool (both given and disagreeing is refused).
		[[nodiscard]] static bool read_click_modifiers(const json& args, bool& shift, bool& ctrl, mouse_button& button,
		                                               std::string& error);
		// The wire name of a pressable button ("left", "right", "middle").
		[[nodiscard]] static std::string_view button_name(mouse_button button);
		// A requested event max, clamped to [1, the ring capacity].
		[[nodiscard]] static std::size_t clamp_event_max(std::int64_t requested);

		// Reply building.
		// dump() with the replace handler: text from outside this file may be invalid UTF-8, never an exception.
		[[nodiscard]] static std::string dump_reply(const json& reply);
		// An event's stored `data` as an object; the journal escapes properly, so a failure is a bug -> {}.
		[[nodiscard]] static json parse_event_data(const std::string& text);
		[[nodiscard]] static json journal_event_json(const journal_event& recorded);
		// Same channel, type and payload TEXT (journal_fields writes keys in a fixed order).
		[[nodiscard]] static bool journal_events_repeat(const journal_event& first, const journal_event& second);
		// Runs of CONSECUTIVE identical events collapse into one row with count / seq_last / t_ms_last. Only
		// the text is denser: the ring and `max` still count raw events, so cursors keep their meaning.
		[[nodiscard]] static json journal_events_json(const std::vector<journal_event>& drained);
		[[nodiscard]] static json journal_window_json(const journal_window& window);
		// `value` is present only when the widget carries one.
		[[nodiscard]] static json agent_widget_json(const agent_widget& widget);
		[[nodiscard]] static command command_from_name(std::string_view name);
		[[nodiscard]] static std::optional<key_code> key_from_name(std::string_view name);

		// Input injection, through the exact real-input path.
		static void inject_mouse(game& active_game, event_type type, int x, int y, mouse_button button, bool shift,
		                         bool ctrl);
		// Move, press and release at one point - the whole of `click`.
		static void inject_click(game& active_game, int x, int y, mouse_button button, bool shift, bool ctrl);
		// Sends a '\n'-terminated reply whole, with a bounded spin on would_block. False if the peer is gone.
		static bool send_all(hb::shared::net::tcp_socket& socket, const std::string& payload);

		// Parses one request line and builds the reply. False when the command registered for a later poll
		// (wait_for). Never throws: a malformed request is answered.
		bool dispatch_line(const std::string& line, game& active_game, renderer& target, std::string& out_reply);

		// Runs one command; false only when it registered for a later poll (wait_for). Split out so ONE catch
		// in dispatch_line backstops every command as an error reply rather than an exception in the pump.
		bool run_command(const std::string& cmd, const json& request, const json& args, game& active_game,
		                 renderer& target, json& result, std::string& error);

		// The commands: each fills `result` or sets `error`.
		static void run_ping(json& result);
		void run_get_state(game& active_game, json& result, std::string& error) const;
		// The window->logical mapping, output vs window size, and the active screen's answer at a point.
		static void run_probe_point(const json& args, game& active_game, renderer& target, json& result,
		                            std::string& error);
		// LIVE PIVOT RELOAD (pivot_reload.h) - the same hook the client's own watcher calls.
		static void run_reload_pivots(const json& args, game& active_game, json& result, std::string& error);
		// LIVE LIGHT RELOAD (light_reload.h) - the same reload the client's own override poll runs.
		static void run_reload_lights(game& active_game, json& result, std::string& error);
		// 3D player models: the model pre-pass's showcase written to args.path as a PNG (wave 5)
		static void run_model_atlas(const json& args, game& active_game, renderer& target, json& result,
		                            std::string& error);
		// 3D player models: {on: bool} switches every player body between sprite and model, live (wave 6)
		static void run_set_player_models(const json& args, game& active_game, const renderer& target, json& result,
		                                  std::string& error);
		// the character sheet's 3D doll: {time_ms?: int} holds its breath and sway there (absent: the live clock),
		// {morph?: bool} turns its corrective shape key off / on, {underwear?: bool} hides / shows the underwear (the skin
		// under it drawn); the reply is the last draw's placement and its
		// hands' grips in doll art px
		static void run_doll_probe(const json& args, game& active_game, json& result, std::string& error);
		// 3D items: per body drawn from a model last frame, the worn pieces drawn as meshes (key, display id) and the
		// ones left to the sprites, the hidden cover zones and the overlay count; takes no arguments
		static void run_model_items_probe(game& active_game, json& result, std::string& error);
		static void run_self_tests(game& active_game, json& result, std::string& error);
		// refused while no frame is being rendered, so a stale frame can never pass as evidence (HB-0118)
		void run_screenshot(const json& args, renderer& target, json& result, std::string& error) const;
		static void run_mouse_move(const json& args, game& active_game, renderer& target, std::string& error);
		// Replies `consumed_by` {kind, owner}: what took the click (see front_kind), measured before it lands.
		static void run_click(const json& args, game& active_game, renderer& target, json& result, std::string& error);
		// Half a click, so a button can be held across commands (down -> moves -> up IS a drag). The button is
		// not tracked here: the screens own the drag state, and an unmatched down stays held.
		static void run_mouse_button(const json& args, game& active_game, renderer& target, bool press,
		                             json& result, std::string& error);
		// Names the front surface in the reply and, for anything but the world, journals `click_consumed`.
		static void report_click_front(const agent_front& front, int x, int y, std::string_view button, json& result);
		// MOVE, then scroll: the dialog manager routes the wheel by the tracked cursor, as a real device does.
		static void run_wheel(const json& args, game& active_game, renderer& target, std::string& error);
		// `repeat` marks an AUTO-REPEAT press, the only way to drive a held-key rule from a test.
		static void run_key(const json& args, game& active_game, std::string& error);
		static void run_text(const json& args, game& active_game, std::string& error);
		// Replaces the focused field: caret to the end, one HELD backspace (repeats after the first), then the
		// value. Both arguments are read before anything is injected.
		static void run_set_text(const json& args, game& active_game, std::string& error);
		// Asks the SERVER to kill the played character (net::debug_kill_request); nothing is set locally.
		static void run_kill_player(game& active_game, json& result, std::string& error);
		// A local RENDER preview of a status's body treatment (statuses.json), held until "" - not a status.
		// Asks the SERVER to put a status on the player or a creature in view (net::debug_status_request); the name
		// resolves through the client's status cache and an unknown one is refused.
		static void run_set_status(const json& args, game& active_game, json& result, std::string& error);
		static void run_preview_status(const json& args, game& active_game, json& result, std::string& error);
		// The active screen's controls (dialogs first), in the logical click space, with the view size.
		static void run_widgets(game& active_game, renderer& target, json& result);
		// Resolves an id and clicks its centre IN THE SAME FRAME, so the coordinate cannot go stale.
		static void run_widget_click(const json& args, game& active_game, renderer& target, json& result,
		                             std::string& error);
		// set_audio {master_muted?, master?, music?, effects?, persist?}: the mixer, live on any screen; saved to
		// client.json only with persist:true. No mixer argument = a read-back.
		static void run_set_audio(const json& args, game& active_game, json& result, std::string& error);
		// set_item_tint {display_id?, mode?: "luminance" | "add", rgb: [r, g, b] | "off"} (HB-0441, HB-0569): forces an item display's tint (every
		// display when display_id is omitted) until "off", so the recolor can be seen before items carry colours.
		static void run_set_item_tint(const json& args, json& result, std::string& error);
		// set_tab_width_cap {width?}: caps the width every dialog's tab strip may use (logical px), so the overflow
		// arrows can be exercised with today's dialogs; omit width to lift the cap.
		static void run_set_tab_width_cap(const json& args, json& result, std::string& error);
		// A held-modifier latch OR-ed over the hardware: false releases it, omitted keeps it.
		static void run_modifiers(const json& args, game& active_game, json& result, std::string& error);

		// The world commands: each reads its arguments into a request, and the active screen answers it.
		// entities {kinds?, radius?, max?, on_screen?}; tile_to_screen / walk_to {x, y} (a map TILE);
		// set_time_of_day {t01: 0..1 | "off"}; set_god {on: bool} (HB-0724);
		// fishing_auto_strike {on: pull | nibble | off, delay_ms?} (HB-0715).
		static void run_world(const json& args, command which, game& active_game, json& result, std::string& error);
		[[nodiscard]] static bool read_world_request(const json& args, command which, agent_world_request& out,
		                                             std::string& error);
		[[nodiscard]] static bool read_entities_filter(const json& args, agent_world_request& out, std::string& error);
		[[nodiscard]] static bool read_time_of_day(const json& args, agent_world_request& out, std::string& error);
		[[nodiscard]] static bool read_god(const json& args, agent_world_request& out, std::string& error);
		// set_staff_tags {visible: bool} (HB-0871): hides or shows the GM / bot tags for clean screenshots.
		[[nodiscard]] static bool read_staff_tags(const json& args, agent_world_request& out, std::string& error);
		// light_clock {seconds}: a number pins the fixture-light clock, null follows the ambient clock again.
		[[nodiscard]] static bool read_light_clock(const json& args, agent_world_request& out, std::string& error);
		// press_bench {display_id?, repeats?, live_path?}: no display_id lists the creatures to bench; live_path
		// "old" / "new" switches the world's press path instead of benching.
		[[nodiscard]] static bool read_press_bench(const json& args, agent_world_request& out, std::string& error);
		[[nodiscard]] static bool read_fishing_auto_strike(const json& args, agent_world_request& out,
		                                                   std::string& error);
		// path_bench {fixture?, repeats?} (HB-0398): the pathfinder candidates timed on the live map; ixture (an
		// absolute path) also saves what was timed, for the path_bench tool to replay in any configuration.
		[[nodiscard]] static bool read_path_bench(const json& args, agent_world_request& out, std::string& error);
		// inject_message {type, ...}: builds the server message(s) with the real protocol serializers (HB-0395).
		// script_strings {rows: [{id, text}]} -> cache_update(script_strings) replacing the whole table, as the server's;
		// entity_subtitle_changed {object_id, slot, subtitle_id, colour?: [r,g,b]} (no colour = the default gold);
		// script_text {string_id, audience: "notify" | "announce"};
		// raw {id, payload?: "hex"} -> message id `id` (u16) then the payload bytes as given, unchecked, so a
		// malformed message (a bad count, a trailing byte) reaches the same pump and parser a real one does.
		[[nodiscard]] static bool read_injected_messages(const json& args, agent_world_request& out,
		                                                 std::string& error);
		[[nodiscard]] static bool read_injected_script_strings(const json& args, agent_world_request& out,
		                                                       std::string& error);
		[[nodiscard]] static bool read_injected_subtitle(const json& args, agent_world_request& out,
		                                                 std::string& error);
		[[nodiscard]] static bool read_injected_script_text(const json& args, agent_world_request& out,
		                                                    std::string& error);
		[[nodiscard]] static bool read_injected_raw(const json& args, agent_world_request& out, std::string& error);
		// A REQUIRED whole number in [0, max]; the error names the key and the range.
		[[nodiscard]] static bool read_required_bounded(const json& args, std::string_view key, std::uint32_t max,
		                                                std::uint32_t& out, std::string& error);

		// The journal commands: the CONSUMING pager the MCP pump runs on, the non-consuming event-log read
		// (newest first), and channel / capacity config.
		void run_journal_drain(const json& args, json& result, std::string& error);
		void run_journal_query(const json& args, json& result, std::string& error);
		void run_journal_config(const json& args, json& result, std::string& error);

		// wait_for: true when registered (no reply owed yet); false when rejected (`error` says why).
		bool register_wait(const json& request, const json& args, std::string& error);
		// model_bench {count, mode: "sprite" | "model", seconds?, lineup?}: true when started (answered by settle_bench when its
		// window closes); false when refused (`error` says why).
		bool start_model_bench(const json& request, const json& args, game& active_game, std::string& error);
		// One pass per frame: the started bench's reply, once the game has it.
		void settle_bench(game& active_game);
		// Does this event satisfy an event condition (channel, type and every `match` key)?
		[[nodiscard]] static bool event_satisfies(const wait_condition& condition, const journal_event& recorded,
		                                          const json& data);
		// One non-blocking pass per frame: answers the waits that matched or ran out of time.
		void settle_waits(game& active_game);
		// The common tail of a wait reply: the journal trail from `since` plus cursor/dropped.
		void append_wait_trail(const pending_wait& wait, json& result);

		// Sends one already-built reply object as a line. Drops the client on failure.
		bool send_reply(const json& reply);
		// Closes the client and forgets everything tied to it, pending waits included.
		void drop_client(std::string_view reason);

		hb::shared::net::tcp_listener m_listener;
		hb::shared::net::tcp_socket m_client;  // one client at a time (the MCP server bridge process)
		std::string m_inbound;                 // accumulates bytes until a full '\n'-terminated line arrives
		std::vector<pending_wait> m_pending_waits;
		std::optional<json> m_pending_bench; // the running model_bench's request id, its reply owed
		std::vector<journal_event> m_wait_events; // settle_waits scratch, so a held wait allocates nothing
		bool m_frame_rendered = true; // this frame drew (false while minimized); poll's argument, kept for the commands
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
