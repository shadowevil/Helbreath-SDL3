#include "agent_bridge.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_journal.h"
#include "agent_widget.h"
#include "events.h"
#include "game.h"
#include "renderer.h"

#include "shared/util/log.h"
#include "shared/util/version.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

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

		// wait_for safety bounds. A pending wait is answered from a later poll, so every one of these
		// exists to keep a runaway caller from turning the bridge into a leak or a hang:
		//  - the count cap bounds how many waits can accumulate at once (8 is ample for one agent);
		//  - the timeout ceiling means an unbounded wait is impossible (an unbounded wait is a hung agent);
		//  - the condition cap bounds the per-frame evaluation work of a single wait.
		constexpr std::size_t max_pending_waits = 8;
		constexpr int max_wait_timeout_ms = 60000;
		constexpr int default_wait_timeout_ms = 5000;
		constexpr std::size_t max_wait_conditions = 16;

		// Reads one OPTIONAL argument of a known type. An absent or null key leaves `fallback` in place, so
		// every argument that was optional before stays optional and behaves identically; an argument that is
		// PRESENT but of the wrong JSON type is reported through `error` instead of throwing
		// nlohmann::type_error out of the command and unwinding into the frame pump.
		//
		// This is a per-argument check rather than a try/catch around each command body on purpose: a
		// catch-all would also report a genuine bug inside a command as a bad request and hide it, and it
		// could not name WHICH argument the caller got wrong. The catch in dispatch_line is a backstop for
		// what this cannot see, not the first line of defence.
		//
		// Numbers stay deliberately lenient - any JSON number is accepted for an integer argument and
		// truncated, exactly as args.value<int> did before, so a caller that computed a coordinate as 320.5
		// keeps working. Booleans are strict, because nlohmann threw on {"shift": 1} rather than coercing it,
		// and a number silently reading as "flag set" would be a worse answer than saying so.
		template <typename value_type>
		[[nodiscard]] bool read_arg(const json& args, const char* key, value_type fallback, value_type& out,
		                            std::string& error)
		{
			out = std::move(fallback);
			const auto found = args.find(key);
			if (found == args.end() || found->is_null())
			{
				return true;
			}
			bool type_ok = false;
			const char* expected = "";
			if constexpr (std::is_same_v<value_type, bool>)
			{
				type_ok = found->is_boolean();
				expected = "a boolean";
			}
			else if constexpr (std::is_same_v<value_type, std::string>)
			{
				type_ok = found->is_string();
				expected = "a string";
			}
			else
			{
				static_assert(std::is_integral_v<value_type>, "read_arg handles bool, integers and strings");
				type_ok = found->is_number();
				expected = "a number";
			}
			if (!type_ok)
			{
				error = std::string(key) + " must be " + expected;
				return false;
			}
			out = found->get<value_type>();
			return true;
		}

		// Validates the request envelope before any command reads through it. A `cmd` that is not a string
		// and an `args` that is an array or a string would each throw where they are read, ahead of the
		// per-argument checks inside the command, so they are answered here.
		[[nodiscard]] bool read_envelope(const json& request, std::string& out_cmd, json& out_args,
		                                 std::string& error)
		{
			if (!request.is_object())
			{
				error = "request must be a JSON object";
				return false;
			}
			if (!read_arg(request, "cmd", std::string{}, out_cmd, error))
			{
				return false;
			}
			const auto found = request.find("args");
			if (found == request.end() || found->is_null())
			{
				out_args = json::object();
				return true;
			}
			if (!found->is_object())
			{
				error = "args must be an object";
				return false;
			}
			out_args = *found;
			return true;
		}

		// Serializes one reply line. dump() THROWS on invalid UTF-8 anywhere in the object, and a reply
		// carries text that originated outside this file (journal payloads, echoed request fields), so the
		// replacing handler is used for every reply: a replacement character on the wire is a strictly
		// better outcome than an exception in the frame pump. The first two arguments are dump's own
		// defaults - no indent, space fill - restated only to reach the handler.
		[[nodiscard]] std::string dump_reply(const json& reply)
		{
			return reply.dump(-1, ' ', false, json::error_handler_t::replace);
		}

		// Parses an event's stored `data` text back into an object. The journal's builder is the only
		// producer and it escapes properly, so a failure here means a bug - answer with an empty object
		// rather than discarding the whole reply.
		[[nodiscard]] json parse_event_data(const std::string& text)
		{
			json parsed = json::parse(text, nullptr, false);
			if (parsed.is_discarded() || !parsed.is_object())
			{
				return json::object();
			}
			return parsed;
		}

		// One journal event in the wire envelope (.claude/design/plans/completed/agent_bridge_streaming.md).
		[[nodiscard]] json journal_event_json(const journal_event& recorded)
		{
			json out;
			out["seq"] = recorded.seq;
			out["t_ms"] = recorded.t_ms;
			out["frame"] = recorded.frame;
			out["channel"] = std::string(journal_channel_name(recorded.channel));
			out["type"] = recorded.type;
			out["data"] = parse_event_data(recorded.data);
			return out;
		}

		// A run must be at least this long before it collapses: a run of one IS a lone event and serializes
		// exactly as it always has.
		constexpr std::size_t min_coalesced_run = 2;

		// Are these two events the same REPEAT? Channel, type and payload must all match. The payload is
		// compared as the STORED TEXT rather than as parsed JSON: journal_fields is its only producer and
		// writes keys in the order the emission site added them, so two genuinely identical events always
		// produce byte-identical text - and a string compare costs nothing next to parsing both sides.
		[[nodiscard]] bool journal_events_repeat(const journal_event& first, const journal_event& second)
		{
			return first.channel == second.channel && first.type == second.type && first.data == second.data;
		}

		// The `events` array of a drain reply, with each run of CONSECUTIVE identical events collapsed into
		// one row. A collapsed row keeps the FIRST event's seq / t_ms / frame and gains `count` (how many raw
		// events it stands for), `seq_last` and `t_ms_last` (so the run's end is still addressable and its
		// real duration survives). A run of one gains none of those three and is byte-for-byte the row it has
		// always been, which is what lets a reader that knows nothing about counted rows keep working.
		//
		// This happens HERE, at serialization, and deliberately nowhere else. The ring still stores every raw
		// event and drain's `max` still counts raw events, so `cursor`, `truncated` and `dropped` keep the
		// exact meaning every existing pager was written against - only the text handed back gets denser.
		// Coalescing in the ring, or counting collapsed rows against `max`, would silently change what a
		// cursor means.
		//
		// Runs are consecutive-only: never reordered, never merged across a gap. The sequence a reader sees
		// is still the sequence that happened.
		//
		// "Consecutive" means consecutive IN THIS REPLY, i.e. after the drain's channel filter has run - two
		// identical sound events with a packet event between them collapse in an audio-only drain and stay
		// apart in an unfiltered one. That is the behaviour a filtered drain wants, and it is why `count` is
		// the only count: `seq_last - seq + 1` is NOT the run length under a filter (measured: a 104-event
		// footstep run spanning seq 751..1263), so a reader counts with `count` and uses seq_last only to
		// address the run's end.
		[[nodiscard]] json journal_events_json(const std::vector<journal_event>& drained)
		{
			json events = json::array();
			for (std::size_t start = 0; start < drained.size();)
			{
				std::size_t past_run = start + 1;
				while (past_run < drained.size() && journal_events_repeat(drained[start], drained[past_run]))
				{
					++past_run;
				}
				json row = journal_event_json(drained[start]);
				const std::size_t count = past_run - start;
				if (count >= min_coalesced_run)
				{
					const journal_event& last = drained[past_run - 1];
					row["count"] = count;
					row["seq_last"] = last.seq;
					row["t_ms_last"] = last.t_ms;
				}
				events.push_back(std::move(row));
				start = past_run;
			}
			return events;
		}

		// Reads one optional array-of-strings argument into `out`. Absent or null means "no restriction on
		// that axis"; anything that is not an array of strings is a caller error rather than something to
		// guess at. `what` names the argument so the error says which one was wrong - three arguments now
		// share this shape, and "must be an array of strings" with no name is a worse message than none.
		[[nodiscard]] bool read_string_list(const json& args, const char* key, std::string_view what,
		                                    std::vector<std::string>& out, std::string& error)
		{
			const auto found = args.find(key);
			if (found == args.end() || found->is_null())
			{
				return true;
			}
			if (!found->is_array())
			{
				error = std::string(key) + " must be an array of " + std::string(what);
				return false;
			}
			for (const json& entry : *found)
			{
				if (!entry.is_string())
				{
					error = std::string(key) + " must be an array of " + std::string(what);
					return false;
				}
				out.push_back(entry.get<std::string>());
			}
			return true;
		}

		// The full drain selector: `channels` (dotted prefixes), `types` and `exclude_types` (EXACT event
		// type strings). All three optional and independent; see journal_selector for the axis rules.
		[[nodiscard]] bool read_journal_selector(const json& args, journal_selector& out, std::string& error)
		{
			return read_string_list(args, "channels", "channel prefixes", out.channels, error) &&
			       read_string_list(args, "types", "event type names", out.types, error) &&
			       read_string_list(args, "exclude_types", "event type names", out.exclude_types, error);
		}

		// Maps an agent key name to the client key_code vocabulary (events.h). Unknown -> nullopt.
		std::optional<key_code> key_from_name(std::string_view name)
		{
			struct named_key
			{
				std::string_view name;
				key_code code;
			};
			// mirrors the key_code enum; the multi-char names are the arrows / editing keys
			static constexpr std::array<named_key, 27> table{{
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
			}};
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

		// One widget in the `widgets` reply (.claude/design/plans/completed/agent_bridge_streaming.md, phase 2). `value` is
		// present ONLY when the widget carries one, so a reader never has to tell "no value" from "the empty
		// string"; every other field is always there.
		[[nodiscard]] json agent_widget_json(const agent_widget& widget)
		{
			json out;
			out["id"] = widget.id;
			out["kind"] = std::string(widget_kind_name(widget.kind));
			out["label"] = widget.label;
			out["owner"] = widget.owner;
			out["x"] = widget.bounds.x;
			out["y"] = widget.bounds.y;
			out["w"] = widget.bounds.width;
			out["h"] = widget.bounds.height;
			out["enabled"] = widget.enabled;
			if (widget.value.has_value())
			{
				out["value"] = *widget.value;
			}
			return out;
		}

		// Reads one OPTIONAL tri-state boolean argument for the `modifiers` latch. Absent or null means "leave
		// this key's latch alone" - which is what keeps {"alt": true} from silently releasing a held shift -
		// so it cannot be expressed by a plain bool with a default.
		[[nodiscard]] bool read_optional_bool(const json& args, const char* key, std::optional<bool>& out,
		                                      std::string& error)
		{
			out.reset();
			const auto found = args.find(key);
			if (found == args.end() || found->is_null())
			{
				return true;
			}
			if (!found->is_boolean())
			{
				error = std::string(key) + " must be a boolean";
				return false;
			}
			out = found->get<bool>();
			return true;
		}

		// Reads one OPTIONAL journal-window bound (a t_ms or a seq). Absent or null leaves it unset. Read
		// signed and floored at zero for the same reason as journal_drain's `since`: a negative read as
		// unsigned would wrap far past the ring and silently answer "nothing happened".
		[[nodiscard]] bool read_optional_bound(const json& args, const char* key, std::optional<std::uint64_t>& out,
		                                       std::string& error)
		{
			out.reset();
			const auto found = args.find(key);
			if (found == args.end() || found->is_null())
			{
				return true;
			}
			if (!found->is_number())
			{
				error = std::string(key) + " must be a number";
				return false;
			}
			out = static_cast<std::uint64_t>(std::max<std::int64_t>(0, found->get<std::int64_t>()));
			return true;
		}

		// The window of a journal_query, read and checked. A bound pair that cannot hold anything is refused
		// rather than answered with an empty page, which would read as "nothing happened".
		[[nodiscard]] bool read_journal_window(const json& args, journal_window& out, std::string& error)
		{
			if (!read_optional_bound(args, "from_ms", out.from_ms, error) ||
			    !read_optional_bound(args, "to_ms", out.to_ms, error) ||
			    !read_optional_bound(args, "after_seq", out.after_seq, error) ||
			    !read_optional_bound(args, "before_seq", out.before_seq, error))
			{
				return false;
			}
			if (out.from_ms && out.to_ms && *out.from_ms > *out.to_ms)
			{
				error = "from_ms must not be later than to_ms";
				return false;
			}
			if (out.after_seq && out.before_seq && *out.after_seq >= *out.before_seq)
			{
				error = "after_seq must be below before_seq";
				return false;
			}
			return true;
		}

		// Echoes the bounds a query actually applied, so a reply always says which slice it is.
		[[nodiscard]] json journal_window_json(const journal_window& window)
		{
			json echoed = json::object();
			const auto echo = [&echoed](const char* key, const std::optional<std::uint64_t>& bound)
			{
				if (bound)
				{
					echoed[key] = *bound;
				}
			};
			echo("from_ms", window.from_ms);
			echo("to_ms", window.to_ms);
			echo("after_seq", window.after_seq);
			echo("before_seq", window.before_seq);
			return echoed;
		}

		// Resolves a request's (x,y). "space":"window"/"output"/"screenshot" means the coords are OUTPUT-PIXEL
		// positions read off a screenshot; they go through output_to_logical (NOT window_to_logical) so they map
		// correctly even when output pixels != window points - the norm under high-DPI (the window is created
		// HIGH_PIXEL_DENSITY). A screenshot is always captured at the output resolution, so its pixels are output
		// pixels; letting the caller click what it sees regardless of DPI / letterbox / active-screen width.
		// Anything else (the default) is treated as already-logical (the 640x480 / ui_width space).
		//
		// This is where x, y and space are read for every pointer command at once (probe_point, mouse_move,
		// click, mouse_down, mouse_up, wheel), so it is also the single most valuable place to check their
		// types: false here means the request named one of them wrongly and `error` says which.
		[[nodiscard]] bool resolve_xy(const json& args, renderer& target, int& out_x, int& out_y,
		                              std::string& error)
		{
			std::string space;
			if (!read_arg(args, "x", 0, out_x, error) || !read_arg(args, "y", 0, out_y, error) ||
			    !read_arg(args, "space", std::string{}, space, error))
			{
				return false;
			}
			if (space == "window" || space == "output" || space == "screenshot")
			{
				target.output_to_logical(out_x, out_y, out_x, out_y);
			}
			return true;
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

	void agent_bridge::drop_client(const char* reason)
	{
		log::info("agent bridge: {}", reason);
		m_client.close();
		m_inbound.clear();
		// every held wait dies with the socket: answering one into a closed connection is worse than
		// never answering it, because the next client would read a reply to a request it never sent
		m_pending_waits.clear();
	}

	bool agent_bridge::send_reply(const json& reply)
	{
		std::string line = dump_reply(reply);
		line.push_back('\n');
		if (send_all(m_client, line))
		{
			return true;
		}
		drop_client("reply send failed - dropping client");
		return false;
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
			m_pending_waits.clear();  // a fresh connection inherits nothing from the last one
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
			drop_client("client disconnected");
			return;
		}

		// dispatch each complete '\n'-terminated line. Every command answers here except wait_for, which
		// registers itself and is answered by settle_waits on this or a later poll.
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
				if (dispatch_line(line, active_game, target, reply))
				{
					reply.push_back('\n');
					if (!send_all(m_client, reply))
					{
						drop_client("reply send failed - dropping client");
						return;
					}
				}
			}
			newline = m_inbound.find('\n');
		}

		// one pass over the held waits: a check, never a wait. A wait registered above whose state
		// condition is already true is answered right here rather than hanging for its timeout.
		settle_waits(active_game);
	}

	bool agent_bridge::dispatch_line(const std::string& line, game& active_game, renderer& target,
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
			return true;
		}

		std::string cmd;
		json args = json::object();
		json result = json::object();
		std::string error;
		if (read_envelope(request, cmd, args, error))
		{
			try
			{
				if (!run_command(cmd, request, args, active_game, target, result, error))
				{
					return false;  // registered for a later poll (wait_for): nothing is owed yet
				}
			}
			catch (const std::exception& failure)
			{
				// Backstop, NOT the guard: every command checks its own argument types, so reaching here
				// means a conversion nobody anticipated. It still has to come back as an error REPLY,
				// because the one thing this bridge must never do is let a badly formed request unwind
				// into the frame loop and take down the client under test.
				result = json::object();
				error = "command '" + cmd + "' failed: " + failure.what();
			}
		}

		json reply;
		// a non-object request carries no id to echo, and reading one off it would throw in exactly the
		// place the checks above exist to protect
		reply["id"] = request.is_object() ? request.value("id", json(nullptr)) : json(nullptr);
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
		out_reply = dump_reply(reply);
		return true;
	}

	bool agent_bridge::run_command(const std::string& cmd, const json& request, const json& args,
	                               game& active_game, renderer& target, json& result, std::string& error)
	{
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
			if (!resolve_xy(args, target, x, y, error))
			{
				return true;
			}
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
		else if (cmd == "reload_pivots")
		{
			// LIVE PIVOT RELOAD (pivot_reload.h): re-read the frame pivots of the loaded sheets from the
			// watched .hba tree and write them into those sheets in place, so an anchor authored in the HBA
			// Workbench shows up without restarting. All three arguments are optional; empty means
			// "everything". The client's own mtime watcher calls this exact hook, so there is one
			// implementation and the command is the sanctioned surface for it.
			std::string archive;
			std::string entry;
			std::string dir;
			if (!read_arg(args, "archive", std::string{}, archive, error) ||
			    !read_arg(args, "entry", std::string{}, entry, error) ||
			    !read_arg(args, "dir", std::string{}, dir, error))
			{
				return true;
			}
			try
			{
				result = json::parse(active_game.agent_reload_pivots(archive, entry, dir));
			}
			catch (const std::exception&)
			{
				error = "pivot reload serialization failed";
			}
		}
		else if (cmd == "screenshot")
		{
			std::string path;
			if (!read_arg(args, "path", std::string{}, path, error))
			{
				return true;
			}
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
			bool shift = false, ctrl = false;
			if (!resolve_xy(args, target, x, y, error) || !read_arg(args, "shift", false, shift, error) ||
			    !read_arg(args, "ctrl", false, ctrl, error))
			{
				return true;
			}
			inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
		}
		else if (cmd == "click")
		{
			int x = 0, y = 0;
			bool shift = false, ctrl = false, right = false;
			if (!resolve_xy(args, target, x, y, error) || !read_arg(args, "shift", false, shift, error) ||
			    !read_arg(args, "ctrl", false, ctrl, error) || !read_arg(args, "right", false, right, error))
			{
				return true;
			}
			const mouse_button button = right ? mouse_button::right : mouse_button::left;
			// move to the point first so hover state settles, then a full press/release
			inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
			inject_mouse(active_game, event_type::mouse_button_down, x, y, button, shift, ctrl);
			inject_mouse(active_game, event_type::mouse_button_up, x, y, button, shift, ctrl);
		}
		// The two HALVES of a click, so a caller can hold the button across other commands:
		// mouse_down -> mouse_move (any number) -> mouse_up IS a drag. "click" presses and releases at one
		// point in one frame and can therefore never express one, which left every drag-shaped feature
		// (the chat resize grip, an item carried between windows, a tooltip dragged to a screen edge)
		// unreachable from a test. Both take the same x/y/space/right/shift/ctrl "click" does; each is
		// exactly the event "click" injects, on its own.
		//
		// The button is NOT tracked here on purpose: the game's own screens hold the drag state (they see
		// the real down/up pair), so a bridge-side mirror could only ever disagree with them. An unmatched
		// mouse_down therefore leaves the client holding the button, exactly as a real one would - the
		// caller releases it.
		else if (cmd == "mouse_down" || cmd == "mouse_up")
		{
			int x = 0, y = 0;
			bool shift = false, ctrl = false, right = false;
			if (!resolve_xy(args, target, x, y, error) || !read_arg(args, "shift", false, shift, error) ||
			    !read_arg(args, "ctrl", false, ctrl, error) || !read_arg(args, "right", false, right, error))
			{
				return true;
			}
			const mouse_button button = right ? mouse_button::right : mouse_button::left;
			const bool press = cmd == "mouse_down";
			// move first, exactly as "click" does: a press has to land on hover state that has already
			// settled at the point, and a release at a NEW point is what a drag's last leg looks like.
			inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
			inject_mouse(active_game, press ? event_type::mouse_button_down : event_type::mouse_button_up, x,
			             y, button, shift, ctrl);
		}
		else if (cmd == "wheel")
		{
			int x = 0, y = 0, notches = 0;
			if (!resolve_xy(args, target, x, y, error) || !read_arg(args, "notches", 0, notches, error))
			{
				return true;
			}
			// MOVE FIRST, then scroll - which is what a real device does, and what the game assumes. A wheel
			// event on its own leaves the TRACKED cursor wherever the last move left it, and the dialog
			// manager routes the wheel by that tracked cursor (dialog.cpp, dialog_manager::handle_event) - so
			// an injected wheel "at" a window scrolled whatever window the cursor was last over instead, and
			// read as the target window ignoring the wheel entirely. SDL never delivers a wheel without the
			// motion that put the pointer there; neither does this.
			event move;
			move.type = event_type::mouse_move;
			move.x = x;
			move.y = y;
			active_game.handle_event(move);
			event ev;
			ev.type = event_type::mouse_wheel;
			ev.x = x;
			ev.y = y;
			ev.wheel = notches;
			active_game.handle_event(ev);
		}
		// `repeat` marks the press as AUTO-REPEAT from a held key rather than a fresh one - the same flag
		// SDL sets on the presses a real held key generates (events.h). It is the only way to drive a
		// held-key rule from a test: the chat line's channel clear ignores repeats on purpose, so a
		// sequence of `repeat: true` backspaces must leave the channel exactly where it was.
		else if (cmd == "key")
		{
			std::string name;
			bool shift = false, ctrl = false, repeat = false;
			if (!read_arg(args, "name", std::string{}, name, error) ||
			    !read_arg(args, "shift", false, shift, error) || !read_arg(args, "ctrl", false, ctrl, error) ||
			    !read_arg(args, "repeat", false, repeat, error))
			{
				return true;
			}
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
				ev.shift = shift;
				ev.ctrl = ctrl;
				ev.repeat = repeat;
				active_game.handle_event(ev);
			}
		}
		else if (cmd == "text")
		{
			event ev;
			ev.type = event_type::text_input;
			if (!read_arg(args, "value", std::string{}, ev.text, error))
			{
				return true;
			}
			active_game.handle_event(ev);
		}
		else if (cmd == "set_text")
		{
			// replace the focused field's contents deterministically: move the caret to the end, clear with a
			// run of backspaces (extra ones on a shorter field are harmless no-ops), then type the value. Fixes
			// the append-only limitation of "text" against a prefilled field (e.g. a remembered login username).
			//
			// Both arguments are read BEFORE anything is injected: a bad `clear` must not leave the field
			// half-cleared with no text typed into it.
			int clear_count = default_field_clear_backspaces;
			event ev;
			ev.type = event_type::text_input;
			if (!read_arg(args, "clear", default_field_clear_backspaces, clear_count, error) ||
			    !read_arg(args, "value", std::string{}, ev.text, error))
			{
				return true;
			}
			event to_end;
			to_end.type = event_type::key_down;
			to_end.key = key_code::end;
			active_game.handle_event(to_end);
			// The clear run is ONE HELD BACKSPACE, not N deliberate presses: the first press is fresh and
			// every one after it carries the repeat flag, exactly as a real held key does. That is what
			// keeps "extra ones on a shorter field are harmless no-ops" true now that a surface can act on
			// a backspace the field had nothing left to eat - the chat line's channel clear, which is
			// reachable by two discrete presses and never by holding the key.
			for (int i = 0; i < clear_count; ++i)
			{
				event backspace;
				backspace.type = event_type::key_down;
				backspace.key = key_code::backspace;
				backspace.repeat = i > 0;
				active_game.handle_event(backspace);
			}
			active_game.handle_event(ev);
		}
		else if (cmd == "kill_player")
		{
			// TESTING KILL: ask the SERVER to kill the character being played (net::debug_kill_request), and
			// set nothing locally. Without it nothing gated on player death is reachable from a test -
			// the server's dead chat gate, the revive flow, corpse rendering for observers, the death UI -
			// because a real death needs a creature's lethal blow and the town spawn is a multi-map walk
			// from anything that can land one. The reply says only that the request went out; the death
			// itself arrives frames later as the ordinary attack_event + entity_hp, and is observed there.
			if (active_game.agent_debug_kill())
			{
				result["sent"] = true;
			}
			else
			{
				error = "kill_player needs an entered world with a live server connection";
			}
		}
		// STATUS BODY-VISUAL PREVIEW. Paint the body treatment data/statuses.json authors for a status on to
		// the local player and HOLD it; `{"status": ""}` releases it. It exists because a body visual and the
		// status that applies it land in different change sets - Berserk and Invisibility are client render
		// work (spells.md 4.50 items 18 and 20) whose server statuses are not seeded - so without this the
		// only way to look at a finished treatment is to wait for someone else's work.
		//
		// IT IS A RENDER PREVIEW, NOT A FAKE STATUS. Nothing is sent, nothing is applied, no gate and no icon
		// changes, and no other client sees a thing: it substitutes ONE record into the local body's overlay
		// fade - on the layer that record resolves on (status_body_layer, spells.md 4.76), so the other layer
		// keeps showing the server's statuses and a previewed Invisibility can be looked at over a real
		// Berserk - and then the ordinary shipping draw runs. So what it proves is exactly the pixels a real
		// status would produce, and nothing about whether the status works.
		else if (cmd == "preview_status")
		{
			std::string status;
			if (!read_arg(args, "status", std::string{}, status, error))
			{
				return true;
			}
			if (active_game.agent_preview_status(status))
			{
				result["status"] = status;
				result["held"] = !status.empty();
			}
			else
			{
				// the two failures are worth telling apart at the caller, and the message is the only place
				// they can be: an empty name always succeeds, so a failure is one of these two
				error = "preview_status needs an entered world and a status that authors a body treatment "
				        "in data/statuses.json: " +
				        status;
			}
		}
		// WIDGET DISCOVERY. The active screen (dialogs first, front to back) enumerates the controls it is
		// showing, in the LOGICAL space a click takes. ui_width / ui_height ride along because the same
		// report means different things at different view sizes, and a caller that cached a report across a
		// resize must be able to tell.
		else if (cmd == "widgets")
		{
			result["ui_width"] = target.ui_width();
			result["ui_height"] = target.ui_height();
			json list = json::array();
			for (const agent_widget& widget : active_game.agent_widgets())
			{
				list.push_back(agent_widget_json(widget));
			}
			result["widgets"] = std::move(list);
		}
		// Resolve an id and click its centre, IN THE SAME FRAME. That is the whole reason this is a client
		// command rather than an MCP-side enumerate-then-click: the coordinate cannot go stale between the
		// two halves, because there is no between. The reply names the point so a screenshot can be checked
		// against it.
		else if (cmd == "widget_click")
		{
			std::string id;
			bool shift = false, ctrl = false, right = false;
			if (!read_arg(args, "id", std::string{}, id, error) ||
			    !read_arg(args, "shift", false, shift, error) || !read_arg(args, "ctrl", false, ctrl, error) ||
			    !read_arg(args, "right", false, right, error))
			{
				return true;
			}
			if (id.empty())
			{
				error = "widget_click requires 'id'";
				return true;
			}
			const std::vector<agent_widget> widgets = active_game.agent_widgets();
			const auto found = std::find_if(widgets.begin(), widgets.end(),
			                                [&id](const agent_widget& widget) { return widget.id == id; });
			if (found == widgets.end())
			{
				// deliberately no list of what IS there: the caller calls `widgets` for that, and a reply
				// that dumped the whole surface on every typo would be unreadable
				error = "unknown widget id: " + id;
			}
			else if (!found->enabled)
			{
				// an error, NOT a silent no-op click - "I clicked it and nothing happened" is the exact
				// failure this command exists to remove
				error = "widget is disabled: " + id;
			}
			else
			{
				const int x = found->bounds.x + found->bounds.width / 2;
				const int y = found->bounds.y + found->bounds.height / 2;
				const mouse_button button = right ? mouse_button::right : mouse_button::left;
				// exactly what `click` injects, at the widget's centre
				inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
				inject_mouse(active_game, event_type::mouse_button_down, x, y, button, shift, ctrl);
				inject_mouse(active_game, event_type::mouse_button_up, x, y, button, shift, ctrl);
				result["id"] = id;
				result["x"] = x;
				result["y"] = y;
			}
		}
		// HELD-MODIFIER LATCH. A latch OR-ed over the hardware state, not a replacement for it: `false`
		// RELEASES the latch rather than forcing the key off, so a key genuinely held on the keyboard keeps
		// working. An omitted key keeps the latch it had. The reply is the resolved LATCH, not the effective
		// state, so a caller can always see what it is holding.
		else if (cmd == "modifiers")
		{
			std::optional<bool> shift;
			std::optional<bool> ctrl;
			std::optional<bool> alt;
			if (!read_optional_bool(args, "shift", shift, error) ||
			    !read_optional_bool(args, "ctrl", ctrl, error) || !read_optional_bool(args, "alt", alt, error))
			{
				return true;
			}
			const input_modifiers latch = active_game.agent_set_modifier_latch(shift, ctrl, alt);
			result["shift"] = latch.shift;
			result["ctrl"] = latch.ctrl;
			result["alt"] = latch.alt;
		}
		else if (cmd == "journal_drain")
		{
			run_journal_drain(args, result, error);
		}
		else if (cmd == "journal_query")
		{
			run_journal_query(args, result, error);
		}
		else if (cmd == "journal_config")
		{
			run_journal_config(args, result, error);
		}
		else if (cmd == "wait_for")
		{
			// registers a wait answered by settle_waits - this or a later poll. Only a rejected request
			// (a bad condition list, a bad argument type, or the pending cap) answers here and now.
			if (register_wait(request, args, error))
			{
				return false;
			}
		}
		else
		{
			error = "unknown cmd: " + cmd;
		}
		return true;
	}

	void agent_bridge::run_journal_drain(const json& args, json& result, std::string& error)
	{
		journal_selector selector;
		if (!read_journal_selector(args, selector, error))
		{
			return;
		}
		// `since` omitted means "from the oldest event still retained" - seq 0 is never assigned, so 0
		// selects everything the ring still holds. It is read SIGNED and floored at zero because reading a
		// negative cursor as unsigned would wrap it far ahead of the ring and answer "nothing happened".
		std::int64_t requested_since = 0;
		std::int64_t requested_max = static_cast<std::int64_t>(journal_default_drain_max);
		if (!read_arg(args, "since", static_cast<std::int64_t>(0), requested_since, error) ||
		    !read_arg(args, "max", static_cast<std::int64_t>(journal_default_drain_max), requested_max,
		              error))
		{
			return;
		}
		const auto since = static_cast<std::uint64_t>(std::max<std::int64_t>(0, requested_since));
		// a drain is one reply LINE, so the cap is the ring itself; the caller pages with the cursor
		const auto max_events = static_cast<std::size_t>(
			std::clamp<std::int64_t>(requested_max, 1, static_cast<std::int64_t>(journal_max_capacity)));

		std::vector<journal_event> drained;
		const agent_journal::drain_result drain = agent_journal::get().drain(
			since, max_events, selector, drained, journal_drain_accounting::consume);

		json events = journal_events_json(drained);
		result["cursor"] = drain.cursor;
		result["dropped"] = drain.dropped;
		result["truncated"] = drain.truncated;
		// How many RAW events the rows stand for. `events.size()` is ROWS and a row may be a collapsed
		// run, so without this a reader that ignores `count` silently under-reads a repetitive window and
		// concludes the events never happened - which is exactly how a working coalescer reads as a
		// missing one. Stating both numbers makes the collapse impossible to miss.
		result["raw"] = drained.size();
		result["events"] = std::move(events);
	}

	void agent_bridge::run_journal_query(const json& args, json& result, std::string& error)
	{
		journal_selector selector;
		journal_window window;
		std::int64_t requested_max = static_cast<std::int64_t>(journal_default_query_max);
		if (!read_journal_selector(args, selector, error) || !read_journal_window(args, window, error) ||
		    !read_arg(args, "max", static_cast<std::int64_t>(journal_default_query_max), requested_max, error))
		{
			return;
		}
		const auto max_events = static_cast<std::size_t>(
			std::clamp<std::int64_t>(requested_max, 1, static_cast<std::int64_t>(journal_max_capacity)));

		std::vector<journal_event> newest_first;
		const agent_journal::query_result query =
			agent_journal::get().query(window, max_events, selector, newest_first);

		// Runs collapse exactly as a drain's do, and a collapsed row keeps the drain meaning (seq is the
		// run's OLDEST event, seq_last its newest), so the rows are built oldest-first and then flipped.
		std::ranges::reverse(newest_first);
		json events = journal_events_json(newest_first);
		std::reverse(events.begin(), events.end());

		result["live"] = window.is_live();
		result["window"] = journal_window_json(window);
		result["now_ms"] = query.now_ms;
		result["newest_seq"] = query.newest_seq;
		result["oldest_seq_retained"] = query.oldest_seq_retained;
		result["oldest_t_ms_retained"] = query.oldest_t_ms_retained;
		result["more_older"] = query.more_older;
		if (query.more_older)
		{
			result["older_before_seq"] = query.older_before_seq;
		}
		result["raw"] = newest_first.size();
		result["events"] = std::move(events);
	}

	void agent_bridge::run_journal_config(const json& args, json& result, std::string& error)
	{
		agent_journal& journal = agent_journal::get();
		// A key is a PREFIX SELECTOR, so {"net": false} switches off net.packet, net.warnings and
		// net.errors in one call, and {"net": false, "net.errors": true} silences the traffic while
		// keeping the failures.
		//
		// Selectors are applied in KEY ORDER (a JSON object is a sorted map here), which is exactly the
		// order that makes a narrow selector override a broad one: a prefix always sorts before the names
		// that extend it, so "net" is applied before "net.errors" whatever order the caller wrote them in.
		if (const auto found = args.find("channels"); found != args.end() && !found->is_null())
		{
			if (!found->is_object())
			{
				error = "channels must be an object of channel prefix -> bool";
				return;
			}
			for (const auto& [selector, wanted] : found->items())
			{
				if (!wanted.is_boolean())
				{
					error = "channels must be an object of channel prefix -> bool";
					return;
				}
				bool any = false;
				for (const journal_channel channel : journal_channels)
				{
					if (journal_channel_matches(channel, selector))
					{
						journal.set_enabled(channel, wanted.get<bool>());
						any = true;
					}
				}
				if (!any)
				{
					error = "no channel matches selector: " + selector;
					return;
				}
			}
		}
		// A wrong-typed capacity is REFUSED rather than skipped: silently ignoring a config write is the
		// exact failure this command's resolved-configuration reply exists to rule out.
		if (const auto found = args.find("capacity"); found != args.end() && !found->is_null())
		{
			if (!found->is_number())
			{
				error = "capacity must be a number";
				return;
			}
			static_cast<void>(journal.set_capacity(static_cast<std::size_t>(
				std::max<std::int64_t>(0, found->get<std::int64_t>()))));
		}
		// answer with the RESOLVED configuration - concrete channel names, never the selectors we were
		// handed - so a caller never has to assume its write took
		json channels = json::object();
		for (const journal_channel channel : journal_channels)
		{
			channels[std::string(journal_channel_name(channel))] = journal.enabled(channel);
		}
		result["channels"] = std::move(channels);
		result["capacity"] = journal.capacity();
	}

	bool agent_bridge::register_wait(const json& request, const json& args, std::string& error)
	{
		if (m_pending_waits.size() >= max_pending_waits)
		{
			error = "too many pending waits (max " + std::to_string(max_pending_waits) + ")";
			return false;
		}
		const auto conditions = args.find("conditions");
		if (conditions == args.end() || !conditions->is_array() || conditions->empty())
		{
			error = "wait_for requires a non-empty 'conditions' array";
			return false;
		}
		if (conditions->size() > max_wait_conditions)
		{
			error = "too many conditions (max " + std::to_string(max_wait_conditions) + ")";
			return false;
		}

		pending_wait wait;
		int index = 0;
		for (const json& entry : *conditions)
		{
			if (!entry.is_object())
			{
				error = "condition " + std::to_string(index) + " is not an object";
				return false;
			}
			wait_condition condition;
			condition.source = entry;
			if (const auto channel = entry.find("channel"); channel != entry.end() && channel->is_string())
			{
				condition.channel = channel->get<std::string>();
				// the index is prefixed onto the read's own message, so a caller with sixteen conditions
				// is told which one it wrote wrongly rather than just what a 'type' should be
				if (!read_arg(entry, "type", std::string{}, condition.type, error))
				{
					error = "condition " + std::to_string(index) + ": " + error;
					return false;
				}
				condition.match = entry.value("match", json::object());
				if (!condition.match.is_object())
				{
					error = "condition " + std::to_string(index) + " has a non-object 'match'";
					return false;
				}
			}
			else if (const auto state = entry.find("state"); state != entry.end() && state->is_string())
			{
				const auto equals = entry.find("equals");
				if (equals == entry.end())
				{
					error = "state condition " + std::to_string(index) + " needs 'equals'";
					return false;
				}
				condition.is_state = true;
				condition.state_key = state->get<std::string>();
				condition.equals = *equals;
			}
			else
			{
				error = "condition " + std::to_string(index) + " is neither an event ('channel') nor a "
				                                               "state ('state') condition";
				return false;
			}
			wait.conditions.push_back(std::move(condition));
			++index;
		}

		int requested_timeout_ms = default_wait_timeout_ms;
		// signed and floored for the same reason as journal_drain's cursor: a negative `since` read as
		// unsigned would wrap past the end of the ring and silently produce an empty trail
		std::int64_t requested_since = 0;
		if (!read_arg(args, "timeout_ms", default_wait_timeout_ms, requested_timeout_ms, error) ||
		    !read_arg(args, "since", static_cast<std::int64_t>(0), requested_since, error))
		{
			return false;
		}
		const int timeout_ms = std::clamp(requested_timeout_ms, 0, max_wait_timeout_ms);
		wait.request_id = request.value("id", json(nullptr));
		// event conditions match what arrives from HERE on - a wait answers "did this happen next", not
		// "has this ever happened" - and the reply carries this seq back as `scan_from` so the trail
		// beside it is never mistaken for the window that was actually matched against.
		wait.scan_seq = agent_journal::get().next_seq();
		wait.match_from = wait.scan_seq;
		// The trail's start is a SEPARATE clock from the matcher's, and defaults to the same point: with
		// no `since` it used to start at 0, so a reply could time out while its own trail replayed a
		// matching event recorded minutes before the wait was ever registered. That reads as a broken
		// matcher and was reported as one. A caller that genuinely wants the earlier history back asks for
		// it by naming a `since`.
		const auto given_since = args.find("since");
		wait.trail_since = (given_since == args.end() || given_since->is_null())
			? wait.scan_seq
			: static_cast<std::uint64_t>(std::max<std::int64_t>(0, requested_since));
		wait.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
		m_pending_waits.push_back(std::move(wait));
		return true;
	}

	void agent_bridge::append_wait_trail(const pending_wait& wait, json& result)
	{
		std::vector<journal_event> drained;
		// OBSERVE, not consume: this trail is a courtesy beside the answer, not the caller's own paging
		// read, so it must not swallow the dropped counter. The MCP server fires a zero-timeout wait after
		// every single tool call to tap client errors, so a consuming trail meant an explicit
		// journal_drain essentially always reported dropped: 0 - the eviction warning that drain's own
		// contract tells a caller to always check.
		const agent_journal::drain_result drain =
			agent_journal::get().drain(wait.trail_since, journal_default_drain_max, journal_selector{},
			                           drained, journal_drain_accounting::observe);
		// same envelope, so the same collapse: a wait trail is a drain reply in every respect, and it draws
		// its own limit from journal_default_drain_max, so leaving it raw would make this reply the widest
		// uncoalesced one on the bridge
		json events = journal_events_json(drained);
		result["cursor"] = drain.cursor;
		result["dropped"] = drain.dropped;
		result["truncated"] = drain.truncated;
		result["raw"] = drained.size();
		// where MATCHING began, which is not where the trail began: a caller comparing a timeout against
		// the trail beside it needs both numbers to read the answer correctly
		result["scan_from"] = wait.match_from;
		result["events"] = std::move(events);
	}

	void agent_bridge::settle_waits(game& active_game)
	{
		if (m_pending_waits.empty())
		{
			return;
		}

		// One peek for ALL pending waits, from the oldest scan point, into reused scratch - so the
		// per-frame cost of holding waits does not scale with how many are held. The peek is bounded, and
		// what it could not reach this frame is reached on the next one.
		std::uint64_t lowest_scan = m_pending_waits.front().scan_seq;
		for (const pending_wait& wait : m_pending_waits)
		{
			lowest_scan = std::min(lowest_scan, wait.scan_seq);
		}
		m_wait_events.clear();
		const std::uint64_t scanned_through =
			agent_journal::get().peek(lowest_scan, journal_default_drain_max, m_wait_events);

		// the event payloads are parsed once here, not once per wait per condition
		std::vector<json> event_data;
		event_data.reserve(m_wait_events.size());
		for (const journal_event& recorded : m_wait_events)
		{
			event_data.push_back(parse_event_data(recorded.data));
		}

		// the state snapshot is read at most ONCE per poll - by a state condition being tested, or by a
		// settling wait including it in its reply
		bool state_read = false;
		json state = json::object();
		const auto current_state = [&]() -> const json&
		{
			if (!state_read)
			{
				state_read = true;
				state = json::parse(active_game.agent_state_json(), nullptr, false);
				if (state.is_discarded() || !state.is_object())
				{
					state = json::object();
				}
			}
			return state;
		};

		const auto now = std::chrono::steady_clock::now();
		std::vector<json> outgoing;
		for (pending_wait& wait : m_pending_waits)
		{
			int matched_index = -1;
			const wait_condition* matched = nullptr;
			// WHAT satisfied the wait, not just which condition did: an event condition hands back the
			// whole journal event, a state condition the value actually read. Mutually exclusive, so which
			// one is present also says which KIND of condition fired. Without this a satisfied caller has
			// to make a second call to learn what happened - the exact round trip this feature removes.
			const journal_event* matched_event = nullptr;
			json observed_value;
			bool observed_valid = false;
			for (std::size_t c = 0; c < wait.conditions.size() && matched == nullptr; ++c)
			{
				const wait_condition& condition = wait.conditions[c];
				if (condition.is_state)
				{
					const json& snapshot = current_state();
					const auto found = snapshot.find(condition.state_key);
					if (found != snapshot.end() && *found == condition.equals)
					{
						matched_index = static_cast<int>(c);
						matched = &condition;
						observed_value = *found;
						observed_valid = true;
					}
					continue;
				}
				for (std::size_t e = 0; e < m_wait_events.size(); ++e)
				{
					const journal_event& recorded = m_wait_events[e];
					if (recorded.seq < wait.scan_seq)
					{
						continue;  // older than this wait: another wait asked for it
					}
					if (!journal_channel_matches(recorded.channel, condition.channel))
					{
						continue;
					}
					if (!condition.type.empty() && condition.type != recorded.type)
					{
						continue;
					}
					bool fields_agree = true;
					for (const auto& [key, value] : condition.match.items())
					{
						const auto found = event_data[e].find(key);
						if (found == event_data[e].end() || *found != value)
						{
							fields_agree = false;
							break;
						}
					}
					if (fields_agree)
					{
						matched_index = static_cast<int>(c);
						matched = &condition;
						matched_event = &recorded;
						break;
					}
				}
			}

			const bool expired = now >= wait.deadline;
			if (matched == nullptr && !expired)
			{
				wait.scan_seq = std::max(wait.scan_seq, scanned_through);
				continue;  // still waiting: one check, no blocking, nothing else spent
			}

			json result = json::object();
			// a timeout is a NORMAL outcome, not an error: "this never happened" is frequently the thing
			// being verified, so it comes back ok with satisfied false
			result["satisfied"] = matched != nullptr;
			if (matched != nullptr)
			{
				json info = json::object();
				info["index"] = matched_index;
				info["condition"] = matched->source;
				if (matched_event != nullptr)
				{
					info["event"] = journal_event_json(*matched_event);
				}
				else if (observed_valid)
				{
					info["observed"] = observed_value;
				}
				result["matched"] = std::move(info);
			}
			// the state at the moment the wait SETTLED, on both outcomes: after a match the caller usually
			// wants the resulting state, and after a timeout it wants to know how far things got. Cheap
			// beside the trail, and it removes a follow-up get_state either way.
			result["state"] = current_state();
			append_wait_trail(wait, result);

			json reply;
			reply["id"] = wait.request_id;
			reply["ok"] = true;
			reply["result"] = std::move(result);
			outgoing.push_back(std::move(reply));
			wait.settled = true;
		}

		std::erase_if(m_pending_waits, [](const pending_wait& wait) { return wait.settled; });
		for (const json& reply : outgoing)
		{
			if (!send_reply(reply))
			{
				return;  // the socket is gone; drop_client already cleared the rest
			}
		}
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
