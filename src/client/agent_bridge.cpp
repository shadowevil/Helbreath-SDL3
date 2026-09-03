#include "agent_bridge.h"

#ifdef DEF_CLAUDE_TESTING

#include "events.h"
#include "game.h"
#include "renderer.h"

#include "shared/util/log.h"
#include "shared/util/version.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace hb::client
{
namespace
{

using json = nlohmann::json;

// The receive scratch buffer is drained repeatedly per poll, so a modest size is fine.
constexpr std::size_t receive_chunk_bytes = 4096;

// A non-blocking send can report would_block if the OS buffer is momentarily full; replies are
// tiny (well under a kilobyte), so a bounded spin drains them without ever hanging the frame.
constexpr int max_would_block_spins = 100000;

// Default backspaces the set_text command sends to clear the focused field before typing - large
// enough to empty any client textbox (extra backspaces on a shorter field are harmless no-ops).
constexpr int default_field_clear_backspaces = 64;

// Maps an agent key name to the client key_code vocabulary (events.h). Unknown -> nullopt.
std::optional<key_code> key_from_name(std::string_view name)
{
	struct named_key
	{
		std::string_view name;
		key_code code;
	};
	// mirrors the key_code enum; the multi-char names are the arrows / editing keys
	static constexpr named_key table[] = {
		{"up", key_code::up},         {"down", key_code::down},
		{"left", key_code::left},     {"right", key_code::right},
		{"enter", key_code::enter},   {"escape", key_code::escape},
		{"backspace", key_code::backspace}, {"delete", key_code::del},
		{"home", key_code::home},     {"end", key_code::end},
		{"tab", key_code::tab},       {"a", key_code::a},
		{"c", key_code::c},           {"g", key_code::g},
		{"h", key_code::h},           {"m", key_code::m},
		{"o", key_code::o},           {"p", key_code::p},
		{"r", key_code::r},           {"s", key_code::s},
		{"u", key_code::u},           {"v", key_code::v},
		{"w", key_code::w},           {"x", key_code::x},
		{"z", key_code::z},           {"plus", key_code::plus},
		{"minus", key_code::minus},
	};
	for (const named_key& entry : table)
	{
		if (entry.name == name)
		{
			return entry.code;
		}
	}
	return std::nullopt;
}

// Sends the whole payload (a reply line already terminated with '\n'). Best-effort with a
// bounded spin on would_block. Returns false if the peer closed or errored.
bool send_all(hb::shared::net::tcp_socket& socket, const std::string& payload)
{
	std::size_t sent = 0;
	int spins = 0;
	while (sent < payload.size())
	{
		const std::span<const std::uint8_t> chunk(
			reinterpret_cast<const std::uint8_t*>(payload.data()) + sent, payload.size() - sent);
		const auto io = socket.send_bytes(chunk);
		switch (io.result)
		{
		case hb::shared::net::socket_result::ok:
			sent += io.bytes;
			break;
		case hb::shared::net::socket_result::would_block:
			if (++spins > max_would_block_spins)
			{
				return false;
			}
			break;
		default:  // closed / error
			return false;
		}
	}
	return true;
}

// Builds and injects one synthetic event so it runs through the exact real-input path.
void inject_mouse(game& active_game, event_type type, int x, int y, mouse_button button, bool shift, bool ctrl)
{
	event ev;
	ev.type = type;
	ev.x = x;
	ev.y = y;
	ev.button = button;
	ev.shift = shift;
	ev.ctrl = ctrl;
	active_game.handle_event(ev);
}

// Resolves a request's (x,y). "space":"window"/"output"/"screenshot" means the coords are OUTPUT-PIXEL
// positions read off a screenshot; they go through output_to_logical (NOT window_to_logical) so they map
// correctly even when output pixels != window points - the norm under high-DPI (the window is created
// HIGH_PIXEL_DENSITY). A screenshot is always captured at the output resolution, so its pixels are output
// pixels; letting the caller click what it sees regardless of DPI / letterbox / active-screen width.
// Anything else (the default) is treated as already-logical (the 640x480 / ui_width space).
void resolve_xy(const json& args, renderer& target, int& out_x, int& out_y)
{
	out_x = args.value("x", 0);
	out_y = args.value("y", 0);
	const std::string space = args.value("space", std::string{});
	if (space == "window" || space == "output" || space == "screenshot")
	{
		target.output_to_logical(out_x, out_y, out_x, out_y);
	}
}

} // namespace

bool agent_bridge::start(std::uint16_t port)
{
	if (!m_listener.listen(port))
	{
		log::warning("agent bridge: could not listen on port {} - bridge disabled", port);
		return false;
	}
	log::info("agent bridge: listening on port {} (debug testing hook)", port);
	return true;
}

void agent_bridge::poll(game& active_game, renderer& target)
{
	if (!m_listener.is_open())
	{
		return;
	}

	// accept a single client (the MCP server); further connections wait until it drops
	if (!m_client.is_open())
	{
		hb::shared::net::tcp_socket incoming;
		if (m_listener.accept(incoming) != hb::shared::net::socket_result::ok)
		{
			return;  // nobody waiting
		}
		m_client = std::move(incoming);
		m_inbound.clear();
		log::info("agent bridge: client connected");
	}

	// drain everything currently readable into the line buffer
	std::array<std::uint8_t, receive_chunk_bytes> buffer{};
	while (true)
	{
		const auto io = m_client.receive_bytes(buffer);
		if (io.result == hb::shared::net::socket_result::ok && io.bytes > 0)
		{
			m_inbound.append(reinterpret_cast<const char*>(buffer.data()), io.bytes);
			continue;
		}
		if (io.result == hb::shared::net::socket_result::would_block)
		{
			break;
		}
		// ok-with-zero-bytes, closed, or error: the peer is gone
		log::info("agent bridge: client disconnected");
		m_client.close();
		m_inbound.clear();
		return;
	}

	// dispatch each complete '\n'-terminated line, answering one reply line each
	std::size_t newline = m_inbound.find('\n');
	while (newline != std::string::npos)
	{
		std::string line = m_inbound.substr(0, newline);
		m_inbound.erase(0, newline + 1);
		if (!line.empty() && line.back() == '\r')
		{
			line.pop_back();  // tolerate CRLF from a line-oriented client
		}
		if (!line.empty())
		{
			std::string reply;
			dispatch_line(line, active_game, target, reply);
			reply.push_back('\n');
			if (!send_all(m_client, reply))
			{
				log::info("agent bridge: reply send failed - dropping client");
				m_client.close();
				m_inbound.clear();
				return;
			}
		}
		newline = m_inbound.find('\n');
	}
}

void agent_bridge::dispatch_line(const std::string& line, game& active_game, renderer& target,
                                 std::string& out_reply)
{
	json request;
	try
	{
		request = json::parse(line);
	}
	catch (const std::exception&)
	{
		out_reply = R"({"ok":false,"error":"invalid json"})";
		return;
	}

	const std::string cmd = request.value("cmd", std::string{});
	const json args = request.value("args", json::object());

	json result = json::object();
	std::string error;

	if (cmd == "ping")
	{
		result["pong"] = true;
		// structured, so automation can assert the channel and source state it is driving
		result["build"] = hb::shared::version_string(hb::shared::component::client);
		result["release"] = hb::shared::release_version(hb::shared::component::client);
		result["channel"] = hb::shared::channel_name();
		result["build_id"] = hb::shared::build_id();
		result["source_clean"] = hb::shared::source_clean();
		result["commit"] = hb::shared::commit_sha();
	}
	else if (cmd == "get_state")
	{
		// the game returns a JSON object as a string; embed it as a real object
		try
		{
			result = json::parse(active_game.agent_state_json());
		}
		catch (const std::exception&)
		{
			error = "state serialization failed";
		}
	}
	else if (cmd == "probe_point")
	{
		// diagnostic: resolve a point and report what is under it. `logical` is the window_to_logical
		// result (verifies the window->logical layer); `detail` is the active screen's answer (in-world:
		// the world tile, any attackable creature, and HUD hit-tests). Lets the harness verify translation.
		int x = 0, y = 0;
		resolve_xy(args, target, x, y);
		result["logical"] = {x, y};
		result["ui_width"] = target.ui_width();
		// coordinate-space diagnostic: output (screenshot) pixels vs window points. Equal on a 1:1 display;
		// output larger under high-DPI (the density factor). Confirms whether output_to_logical is doing work.
		int out_w = 0, out_h = 0;
		target.get_output_size(out_w, out_h);
		int win_w = 0, win_h = 0;
		target.get_window_size(win_w, win_h);
		result["output_size"] = {out_w, out_h};
		result["window_size"] = {win_w, win_h};
		try
		{
			result["detail"] = json::parse(active_game.agent_probe(x, y));
		}
		catch (const std::exception&)
		{
			result["detail"] = json::object();
		}
	}
	else if (cmd == "screenshot")
	{
		const std::string path = args.value("path", std::string{});
		if (path.empty())
		{
			error = "screenshot requires 'path'";
		}
		else if (target.save_screenshot(path))
		{
			result["path"] = path;
		}
		else
		{
			error = "save_screenshot failed";
		}
	}
	else if (cmd == "mouse_move")
	{
		int x = 0, y = 0;
		resolve_xy(args, target, x, y);
		inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other,
		             args.value("shift", false), args.value("ctrl", false));
	}
	else if (cmd == "click")
	{
		int x = 0, y = 0;
		resolve_xy(args, target, x, y);
		const bool shift = args.value("shift", false);
		const bool ctrl = args.value("ctrl", false);
		const mouse_button button = args.value("right", false) ? mouse_button::right : mouse_button::left;
		// move to the point first so hover state settles, then a full press/release
		inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
		inject_mouse(active_game, event_type::mouse_button_down, x, y, button, shift, ctrl);
		inject_mouse(active_game, event_type::mouse_button_up, x, y, button, shift, ctrl);
	}
	else if (cmd == "wheel")
	{
		int x = 0, y = 0;
		resolve_xy(args, target, x, y);
		event ev;
		ev.type = event_type::mouse_wheel;
		ev.x = x;
		ev.y = y;
		ev.wheel = args.value("notches", 0);
		active_game.handle_event(ev);
	}
	else if (cmd == "key")
	{
		const std::string name = args.value("name", std::string{});
		const std::optional<key_code> code = key_from_name(name);
		if (!code)
		{
			error = "unknown key: " + name;
		}
		else
		{
			event ev;
			ev.type = event_type::key_down;
			ev.key = *code;
			ev.shift = args.value("shift", false);
			ev.ctrl = args.value("ctrl", false);
			active_game.handle_event(ev);
		}
	}
	else if (cmd == "text")
	{
		event ev;
		ev.type = event_type::text_input;
		ev.text = args.value("value", std::string{});
		active_game.handle_event(ev);
	}
	else if (cmd == "set_text")
	{
		// replace the focused field's contents deterministically: move the caret to the end, clear with a
		// run of backspaces (extra ones on a shorter field are harmless no-ops), then type the value. Fixes
		// the append-only limitation of "text" against a prefilled field (e.g. a remembered login username).
		event to_end;
		to_end.type = event_type::key_down;
		to_end.key = key_code::end;
		active_game.handle_event(to_end);
		const int clear_count = args.value("clear", default_field_clear_backspaces);
		for (int i = 0; i < clear_count; ++i)
		{
			event backspace;
			backspace.type = event_type::key_down;
			backspace.key = key_code::backspace;
			active_game.handle_event(backspace);
		}
		event ev;
		ev.type = event_type::text_input;
		ev.text = args.value("value", std::string{});
		active_game.handle_event(ev);
	}
	else
	{
		error = "unknown cmd: " + cmd;
	}

	json reply;
	reply["id"] = request.value("id", json(nullptr));
	if (error.empty())
	{
		reply["ok"] = true;
		reply["result"] = result;
	}
	else
	{
		reply["ok"] = false;
		reply["error"] = error;
	}
	out_reply = reply.dump();
}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
