#include "agent_bridge.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_journal.h"
#include "agent_widget.h"
#include "frame_timing.h"
#include "events.h"
#include "game.h"
#include "item_art.h" // set_item_tint
#include "ui_controls.h" // tab_strip - set_tab_width_cap
#include "renderer.h"

#include "shared/net/protocol.h" // inject_message builds real server messages
#include "shared/util/hash.h"    // ...and stamps an injected cache resource with its true hash
#include "shared/util/log.h"
#include "shared/util/units.h" // a raw inject's little-endian message id
#include "shared/util/version.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace hb::client
{
	//-----------------------------------------------------------------------------
	// argument readers
	//-----------------------------------------------------------------------------

	// Numbers stay lenient (any JSON number truncates to an integer argument, so 320.5 still works); booleans
	// are strict, since a number silently reading as "flag set" would be worse than saying so.
	template <typename value_type>
	bool agent_bridge::read_arg(const json& args, std::string_view key, value_type fallback, value_type& out,
	                            std::string& error)
	{
		out = std::move(fallback);
		const auto found = args.find(key);
		if (found == args.end() || found->is_null())
		{
			return true;
		}
		bool type_ok = false;
		std::string_view expected;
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
			error = std::format("{} must be {}", key, expected);
			return false;
		}
		out = found->get<value_type>();
		return true;
	}

	bool agent_bridge::read_optional_bool(const json& args, std::string_view key, std::optional<bool>& out,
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

	bool agent_bridge::read_optional_int(const json& args, std::string_view key, std::optional<int>& out,
	                                     std::string& error)
	{
		out.reset();
		const auto found = args.find(key);
		if (found == args.end() || found->is_null())
		{
			return true;
		}
		if (!found->is_number_integer())
		{
			error = std::string(key) + " must be a whole number";
			return false;
		}
		out = found->get<int>();
		return true;
	}

	bool agent_bridge::read_optional_bound(const json& args, std::string_view key, std::optional<std::uint64_t>& out,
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

	bool agent_bridge::read_string_list(const json& args, std::string_view key, std::string_view what,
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

	// `cmd` must be a string and `args` an object, or each would throw where it is read.
	bool agent_bridge::read_envelope(const json& request, std::string& out_cmd, json& out_args, std::string& error)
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

	bool agent_bridge::read_journal_selector(const json& args, journal_selector& out, std::string& error)
	{
		return read_string_list(args, "channels", "channel prefixes", out.channels, error) &&
		       read_string_list(args, "types", "event type names", out.types, error) &&
		       read_string_list(args, "exclude_types", "event type names", out.exclude_types, error) &&
		       read_data_filter(args, out.data, error);
	}

	bool agent_bridge::read_data_filter(const json& args, journal_data_filter& out, std::string& error)
	{
		std::optional<std::uint64_t> object_id;
		std::string message_contains;
		if (!read_optional_bound(args, "object_id", object_id, error) ||
		    !read_arg(args, "message_contains", std::string{}, message_contains, error))
		{
			return false;
		}
		if (object_id)
		{
			out.set_object_id(static_cast<std::int64_t>(*object_id));
		}
		out.set_message_contains(std::move(message_contains));
		return true;
	}

	bool agent_bridge::read_journal_window(const json& args, journal_window& out, std::string& error)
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

	// Output pixels are mapped with output_to_logical (not window_to_logical), so a click on what a
	// screenshot shows lands under high-DPI and letterboxing too; any other space is already logical.
	bool agent_bridge::resolve_xy(const json& args, renderer& target, int& out_x, int& out_y, std::string& error)
	{
		std::string space;
		if (!read_arg(args, "x", 0, out_x, error) || !read_arg(args, "y", 0, out_y, error) ||
		    !read_arg(args, "space", std::string{}, space, error))
		{
			return false;
		}
		if (std::ranges::find(output_space_names, space) != output_space_names.end())
		{
			target.output_to_logical(out_x, out_y, out_x, out_y);
		}
		return true;
	}

	bool agent_bridge::read_click_modifiers(const json& args, bool& shift, bool& ctrl, mouse_button& button,
	                                        std::string& error)
	{
		bool right = false;
		std::string name;
		if (!read_arg(args, "shift", false, shift, error) || !read_arg(args, "ctrl", false, ctrl, error) ||
		    !read_arg(args, "right", false, right, error) || !read_arg(args, "button", std::string{}, name, error))
		{
			return false;
		}
		button = right ? mouse_button::right : mouse_button::left;
		if (name.empty())
		{
			return true;
		}
		const auto found = std::ranges::find(button_names, name);
		if (found == button_names.end())
		{
			error = "unknown button '" + name + "' (left, right or middle)";
			return false;
		}
		const mouse_button named = static_cast<mouse_button>(std::distance(button_names.begin(), found));
		if (right && named != mouse_button::right)
		{
			error = "'right':true contradicts 'button':'" + name + "'";
			return false;
		}
		button = named;
		return true;
	}

	std::string_view agent_bridge::button_name(mouse_button button)
	{
		const auto index = static_cast<std::size_t>(button);
		if (index < button_names.size())
		{
			return button_names[index];
		}
		return "other";
	}

	std::size_t agent_bridge::clamp_event_max(std::int64_t requested)
	{
		return static_cast<std::size_t>(
			std::clamp<std::int64_t>(requested, 1, static_cast<std::int64_t>(journal_max_capacity)));
	}

	//-----------------------------------------------------------------------------
	// reply building
	//-----------------------------------------------------------------------------

	std::string agent_bridge::dump_reply(const json& reply)
	{
		return reply.dump(compact_dump_indent, dump_indent_char, dump_ensure_ascii, json::error_handler_t::replace);
	}

	nlohmann::json agent_bridge::parse_event_data(const std::string& text)
	{
		json parsed = json::parse(text, nullptr, false);
		if (parsed.is_discarded() || !parsed.is_object())
		{
			return json::object();
		}
		return parsed;
	}

	nlohmann::json agent_bridge::journal_event_json(const journal_event& recorded)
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

	bool agent_bridge::journal_events_repeat(const journal_event& first, const journal_event& second)
	{
		return first.channel == second.channel && first.type == second.type && first.data == second.data;
	}

	// Runs are consecutive IN THIS REPLY (after the filter), never reordered or merged across a gap, so under
	// a filter `seq_last - seq + 1` is not the run length - a reader counts with `count`.
	nlohmann::json agent_bridge::journal_events_json(const std::vector<journal_event>& drained)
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

	// Echoes the bounds a query actually applied, so a reply always says which slice it is.
	nlohmann::json agent_bridge::journal_window_json(const journal_window& window)
	{
		json echoed = json::object();
		const auto echo = [&echoed](std::string_view key, const std::optional<std::uint64_t>& bound)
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

	nlohmann::json agent_bridge::agent_widget_json(const agent_widget& widget)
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
		if (!widget.covered_by.empty())
		{
			out["covered_by"] = widget.covered_by;
		}
		// reported only when false, so a plain widget's row stays exactly as it was
		if (!widget.visible)
		{
			out["visible"] = false;
		}
		const auto rect_json = [](const rect& box)
		{
			return json{{"x", box.x}, {"y", box.y}, {"w", box.width}, {"h", box.height}};
		};
		if (!widget.options.empty())
		{
			out["options"] = widget.options;
		}
		if (widget.selected.has_value())
		{
			out["selected"] = *widget.selected;
		}
		if (!widget.option_rects.empty())
		{
			json rects = json::array();
			for (const rect& box : widget.option_rects)
			{
				rects.push_back(rect_json(box));
			}
			out["option_rects"] = std::move(rects);
			out["option_first"] = widget.option_first.value_or(0);
		}
		if (widget.track.has_value())
		{
			out["track"] = rect_json(*widget.track);
		}
		if (widget.thumb.has_value())
		{
			out["thumb"] = rect_json(*widget.thumb);
		}
		if (widget.aim.has_value())
		{
			out["aim"] = {{"x", widget.aim->x}, {"y", widget.aim->y}};
		}
		if (widget.slot.has_value())
		{
			out["slot"] = *widget.slot;
			// an empty slot says so: item_id is simply absent
			out["quantity"] = widget.quantity.value_or(0);
			if (widget.item_id.has_value())
			{
				out["item_id"] = *widget.item_id;
			}
		}
		return out;
	}

	agent_bridge::command agent_bridge::command_from_name(std::string_view name)
	{
		for (const auto& [known, which] : command_names)
		{
			if (known == name)
			{
				return which;
			}
		}
		return command::unknown;
	}

	std::optional<key_code> agent_bridge::key_from_name(std::string_view name)
	{
		for (const auto& [known, code] : key_names)
		{
			if (known == name)
			{
				return code;
			}
		}
		return std::nullopt;
	}

	//-----------------------------------------------------------------------------
	// input injection and the socket
	//-----------------------------------------------------------------------------

	void agent_bridge::inject_mouse(game& active_game, event_type type, int x, int y, mouse_button button, bool shift,
	                                bool ctrl)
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

	void agent_bridge::inject_click(game& active_game, int x, int y, mouse_button button, bool shift, bool ctrl)
	{
		// move first so hover state settles, then a full press/release
		inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
		inject_mouse(active_game, event_type::mouse_button_down, x, y, button, shift, ctrl);
		inject_mouse(active_game, event_type::mouse_button_up, x, y, button, shift, ctrl);
	}

	bool agent_bridge::send_all(hb::shared::net::tcp_socket& socket, const std::string& payload)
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

	bool agent_bridge::start(std::uint16_t port)
	{
		if (!m_listener.listen(port, loopback_bind_address))
		{
			log::warning("agent bridge: could not listen on port {} - bridge disabled", port);
			return false;
		}
		log::info("agent bridge: listening on {}:{} (debug testing hook)", loopback_bind_address, port);
		return true;
	}

	void agent_bridge::drop_client(std::string_view reason)
	{
		log::info("agent bridge: {}", reason);
		m_client.close();
		m_inbound.clear();
		// a wait answered into a closed socket would reach the NEXT client as a reply it never asked for
		m_pending_waits.clear();
		m_pending_bench.reset(); // the bench still ends and cleans up; its reply is never collected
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

	void agent_bridge::poll(game& active_game, renderer& target, bool frame_rendered)
	{
		if (!m_listener.is_open())
		{
			return;
		}
		m_frame_rendered = frame_rendered;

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

		// dispatch each complete line; wait_for alone registers and is answered by settle_waits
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

		// a wait registered above whose state condition already holds is answered right here
		settle_waits(active_game);
		settle_bench(active_game);
	}

	//-----------------------------------------------------------------------------
	// dispatch
	//-----------------------------------------------------------------------------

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
			out_reply = std::string(invalid_json_reply);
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
				// the backstop, not the guard: a badly formed request must never unwind into the frame loop
				result = json::object();
				error = "command '" + cmd + "' failed: " + failure.what();
			}
		}

		json reply;
		// a non-object request carries no id to echo, and reading one off it would throw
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
		const command which = command_from_name(cmd);
		switch (which)
		{
		case command::ping:
			run_ping(result);
			break;
		case command::get_state:
			run_get_state(active_game, result, error);
			break;
		case command::probe_point:
			run_probe_point(args, active_game, target, result, error);
			break;
		case command::reload_pivots:
			run_reload_pivots(args, active_game, result, error);
			break;
		case command::reload_lights:
			run_reload_lights(active_game, result, error);
			break;
		case command::model_atlas:
			run_model_atlas(args, active_game, target, result, error);
			break;
		case command::set_player_models:
			run_set_player_models(args, active_game, target, result, error);
			break;
		case command::doll_probe:
			run_doll_probe(args, active_game, result, error);
			break;
		case command::model_items_probe:
			run_model_items_probe(active_game, result, error);
			break;
		case command::self_tests:
			run_self_tests(active_game, result, error);
			break;
		case command::screenshot:
			run_screenshot(args, target, result, error);
			break;
		case command::mouse_move:
			run_mouse_move(args, active_game, target, error);
			break;
		case command::click:
			run_click(args, active_game, target, result, error);
			break;
		case command::mouse_down:
			run_mouse_button(args, active_game, target, true, result, error);
			break;
		case command::mouse_up:
			run_mouse_button(args, active_game, target, false, result, error);
			break;
		case command::wheel:
			run_wheel(args, active_game, target, error);
			break;
		case command::key:
			run_key(args, active_game, error);
			break;
		case command::text:
			run_text(args, active_game, error);
			break;
		case command::set_text:
			run_set_text(args, active_game, error);
			break;
		case command::kill_player:
			run_kill_player(active_game, result, error);
			break;
		case command::set_status:
			run_set_status(args, active_game, result, error);
			break;
		case command::preview_status:
			run_preview_status(args, active_game, result, error);
			break;
		case command::widgets:
			run_widgets(active_game, target, result);
			break;
		case command::widget_click:
			run_widget_click(args, active_game, target, result, error);
			break;
		case command::modifiers:
			run_modifiers(args, active_game, result, error);
			break;
		case command::set_audio:
			run_set_audio(args, active_game, result, error);
			break;
		case command::set_item_tint:
			run_set_item_tint(args, result, error);
			break;
		case command::set_tab_width_cap:
			run_set_tab_width_cap(args, result, error);
			break;
		case command::journal_drain:
			run_journal_drain(args, result, error);
			break;
		case command::journal_query:
			run_journal_query(args, result, error);
			break;
		case command::journal_config:
			run_journal_config(args, result, error);
			break;
		case command::entities:
		case command::tile_to_screen:
		case command::walk_to:
		case command::set_time_of_day:
		case command::set_god:
		case command::set_staff_tags:
		case command::close_window:
		case command::inject_message:
		case command::path_bench:
		case command::feed_push:
		case command::fishing_auto_strike:
		case command::light_clock:
		case command::press_bench:
			run_world(args, which, active_game, result, error);
			break;
		case command::wait_for:
			// registered = answered by settle_waits later; only a rejected request answers now
			return !register_wait(request, args, error);
		case command::model_bench:
			// started = answered by settle_bench when its window closes; only a refused request answers now
			return !start_model_bench(request, args, active_game, error);
		case command::unknown:
		default:
			error = "unknown cmd: " + cmd;
			break;
		}
		return true;
	}

	//-----------------------------------------------------------------------------
	// the commands
	//-----------------------------------------------------------------------------

	void agent_bridge::run_ping(json& result)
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

	void agent_bridge::run_get_state(game& active_game, json& result, std::string& error) const
	{
		// the game returns a JSON object as a string; embed it as a real object
		try
		{
			result = json::parse(active_game.agent_state_json());
			// false while minimized: nothing is drawn, and hb_screenshot refuses rather than return a stale frame
			result["frame_rendered"] = m_frame_rendered;
		}
		catch (const std::exception&)
		{
			error = "state serialization failed";
		}
	}

	void agent_bridge::run_probe_point(const json& args, game& active_game, renderer& target, json& result,
	                                   std::string& error)
	{
		int x = 0;
		int y = 0;
		if (!resolve_xy(args, target, x, y, error))
		{
			return;
		}
		result["logical"] = {x, y};
		result["ui_width"] = target.ui_width();
		// output (screenshot) pixels vs window points: equal on a 1:1 display, output larger under high-DPI
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		int win_w = 0;
		int win_h = 0;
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
		// HB-0349: the frame-time window (p50 / p99 / max per section, the worst frames), on any screen
		result["frame_times"] = json::parse(frame_timing::get().report_json());
		// HB-0546: textured draws and texture changes in the last presented frame; the draw ms is frame_times' render row
		const renderer::draw_stats draws = target.last_draw_stats();
		result["draw_stats"] = {{"world_draws", draws.world_draws},
		                        {"world_texture_changes", draws.world_texture_changes},
		                        {"ui_draws", draws.ui_draws},
		                        {"ui_texture_changes", draws.ui_texture_changes},
		                        {"fills", draws.fills},
		                        {"quad_batches", draws.quad_batches}};
	}

	void agent_bridge::run_reload_pivots(const json& args, game& active_game, json& result, std::string& error)
	{
		std::string archive;
		std::string entry;
		std::string dir;
		if (!read_arg(args, "archive", std::string{}, archive, error) ||
		    !read_arg(args, "entry", std::string{}, entry, error) ||
		    !read_arg(args, "dir", std::string{}, dir, error))
		{
			return;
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

	void agent_bridge::run_reload_lights(game& active_game, json& result, std::string& error)
	{
		try
		{
			result = json::parse(active_game.agent_reload_lights());
		}
		catch (const std::exception&)
		{
			error = "light reload serialization failed";
		}
	}

	void agent_bridge::run_model_atlas(const json& args, game& active_game, renderer& target, json& result,
	                                   std::string& error)
	{
		std::string path;
		if (!read_arg(args, "path", std::string{}, path, error))
		{
			return;
		}
		if (path.empty())
		{
			error = "model_atlas requires 'path'";
			return;
		}
		std::string reply;
		if (!active_game.agent_model_atlas(target, path, reply, error))
		{
			return;
		}
		try
		{
			result = json::parse(reply);
		}
		catch (const std::exception&)
		{
			error = "model atlas reply serialization failed";
		}
	}

	bool agent_bridge::start_model_bench(const json& request, const json& args, game& active_game, std::string& error)
	{
		if (m_pending_bench.has_value())
		{
			error = "a model_bench is already running";
			return false;
		}
		int count = 0;
		std::string mode;
		int seconds = default_model_bench_seconds;
		bool lineup = false;
		if (!read_arg(args, "count", 0, count, error) || !read_arg(args, "mode", std::string(), mode, error) ||
		    !read_arg(args, "seconds", default_model_bench_seconds, seconds, error) ||
		    !read_arg(args, "lineup", false, lineup, error))
		{
			return false;
		}
		if (count < 1 || count > max_model_bench_count)
		{
			error = std::format("model_bench count must be 1..{}", max_model_bench_count);
			return false;
		}
		if (mode != model_bench_mode_sprite && mode != model_bench_mode_model)
		{
			error = "model_bench mode must be \"sprite\" or \"model\"";
			return false;
		}
		if (seconds < min_model_bench_seconds || seconds > max_model_bench_seconds)
		{
			error = std::format("model_bench seconds must be {}..{}", min_model_bench_seconds, max_model_bench_seconds);
			return false;
		}
		if (!active_game.agent_model_bench_start(count, mode == model_bench_mode_model, static_cast<double>(seconds),
		                                         lineup, error))
		{
			return false;
		}
		m_pending_bench = request.is_object() ? request.value("id", json(nullptr)) : json(nullptr);
		return true;
	}

	void agent_bridge::settle_bench(game& active_game)
	{
		std::string reply_json;
		if (!m_pending_bench.has_value() || !m_client.is_open() || !active_game.agent_model_bench_result(reply_json))
		{
			return;
		}
		json reply;
		reply["id"] = *m_pending_bench;
		m_pending_bench.reset();
		const json parsed = json::parse(reply_json, nullptr, false);
		if (parsed.is_discarded())
		{
			reply["ok"] = false;
			reply["error"] = "model bench reply serialization failed";
		}
		else if (parsed.is_object() && parsed.contains("error"))
		{
			reply["ok"] = false; // ended early (the world was left); the dummies are gone either way
			reply["error"] = parsed["error"];
		}
		else
		{
			reply["ok"] = true;
			reply["result"] = parsed;
		}
		static_cast<void>(send_reply(reply)); // a failed send drops the client itself
	}

	void agent_bridge::run_doll_probe(const json& args, game& active_game, json& result, std::string& error)
	{
		std::optional<int> time_ms;
		std::optional<bool> morph;
		std::optional<bool> underwear;
		if (!read_optional_int(args, "time_ms", time_ms, error) || !read_optional_bool(args, "morph", morph, error)
		    || !read_optional_bool(args, "underwear", underwear, error))
		{
			return;
		}
		std::string reply;
		if (!active_game.agent_doll_probe(time_ms, morph, underwear, reply, error))
		{
			return;
		}
		try
		{
			result = json::parse(reply);
		}
		catch (const std::exception&)
		{
			error = "doll probe reply serialization failed";
		}
	}

	void agent_bridge::run_model_items_probe(game& active_game, json& result, std::string& error)
	{
		std::string reply;
		if (!active_game.agent_model_items_probe(reply, error))
		{
			return;
		}
		try
		{
			result = json::parse(reply);
		}
		catch (const std::exception&)
		{
			error = "model items probe reply serialization failed";
		}
	}

	void agent_bridge::run_self_tests(game& active_game, json& result, std::string& error)
	{
		std::string reply;
		if (!active_game.agent_self_tests(reply, error))
		{
			return;
		}
		try
		{
			result = json::parse(reply);
		}
		catch (const std::exception&)
		{
			error = "self tests reply serialization failed";
		}
	}

	void agent_bridge::run_set_player_models(const json& args, game& active_game, const renderer& target, json& result,
	                                         std::string& error)
	{
		bool on = false;
		if (!read_arg(args, "on", false, on, error))
		{
			return;
		}
		std::string reply;
		if (!active_game.agent_set_player_models(on, target, reply, error))
		{
			return;
		}
		try
		{
			result = json::parse(reply);
		}
		catch (const std::exception&)
		{
			error = "player models reply serialization failed";
		}
	}

	static bool region_outside_output(const rect& region, const renderer& target)
	{
		int out_w = 0;
		int out_h = 0;
		target.get_output_size(out_w, out_h);
		return region.width > 0 && region.height > 0 &&
		       (region.x < 0 || region.y < 0 || region.width > out_w - region.x || region.height > out_h - region.y);
	}

	void agent_bridge::run_screenshot(const json& args, renderer& target, json& result, std::string& error) const
	{
		std::string path;
		rect region{};
		bool return_early = false;
		if (!read_arg(args, "path", std::string{}, path, error) || !read_arg(args, "async", false, return_early, error) ||
		    !read_arg(args, "region_x", 0, region.x, error) ||
		    !read_arg(args, "region_y", 0, region.y, error) || !read_arg(args, "region_w", 0, region.width, error) ||
		    !read_arg(args, "region_h", 0, region.height, error))
		{
			return;
		}
		if (path.empty())
		{
			error = "screenshot requires 'path'";
		}
		else if (!m_frame_rendered)
		{
			error = "window is minimized: no frame is being rendered, so a screenshot would be stale";
		}
		else if (region_outside_output(region, target))
		{
			int out_w = 0;
			int out_h = 0;
			target.get_output_size(out_w, out_h);
			error = std::format("screenshot region {{x:{}, y:{}, w:{}, h:{}}} lies outside the {}x{} capture", region.x,
			                    region.y, region.width, region.height, out_w, out_h);
		}
		else if (target.save_screenshot(path, region, return_early))
		{
			// with 'async' the file lands a moment later (encoded off the main thread, renamed into place)
			result["path"] = path;
			if (region.width > 0 && region.height > 0)
			{
				// echoed so a caller knows THIS client cropped; an older client that ignores region_* does not
				result["region"] = json{{"x", region.x}, {"y", region.y}, {"w", region.width}, {"h", region.height}};
			}
		}
		else
		{
			error = "save_screenshot failed";
		}
	}

	void agent_bridge::run_mouse_move(const json& args, game& active_game, renderer& target, std::string& error)
	{
		int x = 0;
		int y = 0;
		bool shift = false;
		bool ctrl = false;
		if (!resolve_xy(args, target, x, y, error) || !read_arg(args, "shift", false, shift, error) ||
		    !read_arg(args, "ctrl", false, ctrl, error))
		{
			return;
		}
		target.agent_set_cursor(x, y);
		inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
	}

	void agent_bridge::report_click_front(const agent_front& front, int x, int y, std::string_view button, json& result)
	{
		result["consumed_by"] = {{"kind", front.kind}, {"owner", front.owner}};
		// the world and a menu are where a click is MEANT to land; anything else took it from the world
		if (front.kind == front_kind::world || front.kind == front_kind::screen)
		{
			return;
		}
		journal_record(journal_channel::ui_window, "click_consumed", [&](journal_fields& fields)
		{
			fields.add("x", x).add("y", y).add("button", button).add("kind", front.kind).add("owner", front.owner);
		});
	}

	void agent_bridge::run_click(const json& args, game& active_game, renderer& target, json& result,
	                             std::string& error)
	{
		int x = 0;
		int y = 0;
		bool shift = false;
		bool ctrl = false;
		mouse_button button = mouse_button::left;
		if (!resolve_xy(args, target, x, y, error) || !read_click_modifiers(args, shift, ctrl, button, error))
		{
			return;
		}
		// asked BEFORE the click lands: a window the click closes would otherwise answer "world"
		target.agent_set_cursor(x, y);
		report_click_front(active_game.agent_front_at(x, y), x, y, button_name(button), result);
		inject_click(active_game, x, y, button, shift, ctrl);
	}

	void agent_bridge::run_mouse_button(const json& args, game& active_game, renderer& target, bool press,
	                                    json& result, std::string& error)
	{
		int x = 0;
		int y = 0;
		bool shift = false;
		bool ctrl = false;
		mouse_button button = mouse_button::left;
		if (!resolve_xy(args, target, x, y, error) || !read_click_modifiers(args, shift, ctrl, button, error))
		{
			return;
		}
		target.agent_set_cursor(x, y);
		if (press)
		{
			report_click_front(active_game.agent_front_at(x, y), x, y, button_name(button), result);
		}
		// move first, as click does: a press lands on settled hover, and a release at a NEW point ends a drag
		inject_mouse(active_game, event_type::mouse_move, x, y, mouse_button::other, shift, ctrl);
		inject_mouse(active_game, press ? event_type::mouse_button_down : event_type::mouse_button_up, x, y, button,
		             shift, ctrl);
	}

	void agent_bridge::run_wheel(const json& args, game& active_game, renderer& target, std::string& error)
	{
		int x = 0;
		int y = 0;
		int notches = 0;
		if (!resolve_xy(args, target, x, y, error) || !read_arg(args, "notches", 0, notches, error))
		{
			return;
		}
		target.agent_set_cursor(x, y);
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

	void agent_bridge::run_key(const json& args, game& active_game, std::string& error)
	{
		std::string name;
		bool shift = false;
		bool ctrl = false;
		bool alt = false;
		bool repeat = false;
		if (!read_arg(args, "name", std::string{}, name, error) ||
		    !read_arg(args, "shift", false, shift, error) || !read_arg(args, "ctrl", false, ctrl, error) ||
		    !read_arg(args, "alt", false, alt, error) || !read_arg(args, "repeat", false, repeat, error))
		{
			return;
		}
		const std::optional<key_code> code = key_from_name(name);
		if (!code)
		{
			error = "unknown key: " + name;
			return;
		}
		event ev;
		ev.type = event_type::key_down;
		ev.key = *code;
		ev.shift = shift;
		ev.ctrl = ctrl;
		ev.alt = alt;
		ev.repeat = repeat;
		active_game.handle_event(ev);
		// a press is a press and a release (HB-0633: bound actions fire on the release); an auto-repeat has none
		if (!repeat)
		{
			ev.type = event_type::key_up;
			active_game.handle_event(ev);
		}
	}

	void agent_bridge::run_text(const json& args, game& active_game, std::string& error)
	{
		event ev;
		ev.type = event_type::text_input;
		if (!read_arg(args, "value", std::string{}, ev.text, error))
		{
			return;
		}
		active_game.handle_event(ev);
	}

	void agent_bridge::run_set_text(const json& args, game& active_game, std::string& error)
	{
		int clear_count = default_field_clear_backspaces;
		event ev;
		ev.type = event_type::text_input;
		if (!read_arg(args, "clear", default_field_clear_backspaces, clear_count, error) ||
		    !read_arg(args, "value", std::string{}, ev.text, error))
		{
			return;
		}
		event to_end;
		to_end.type = event_type::key_down;
		to_end.key = key_code::end;
		active_game.handle_event(to_end);
		// ONE HELD backspace, as a real held key: a surface acting on a spare backspace (the chat line's
		// channel clear) must still treat the extras as no-ops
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

	void agent_bridge::run_kill_player(game& active_game, json& result, std::string& error)
	{
		// the reply says only that the request went out; the death arrives later as attack_event + entity_hp
		if (active_game.agent_debug_kill())
		{
			result["sent"] = true;
		}
		else
		{
			error = "kill_player needs an entered world with a live server connection";
		}
	}

	void agent_bridge::run_set_status(const json& args, game& active_game, json& result, std::string& error)
	{
		// `status` is a name or an id, so it is read raw: a JSON number is an id, a string a name (or digits, an id).
		std::string status;
		if (const auto found = args.find("status"); found != args.end() && found->is_number_integer())
		{
			status = std::to_string(found->get<long long>());
		}
		else if (!read_arg(args, "status", std::string{}, status, error))
		{
			return;
		}
		if (status.empty())
		{
			error = "set_status requires 'status' (an internal name or an id)";
			return;
		}
		double seconds = 0.0; // 0 = until cleared
		if (const auto found = args.find("seconds"); found != args.end() && !found->is_null())
		{
			if (!found->is_number() || found->get<double>() < 0.0)
			{
				error = "seconds must be a number >= 0 (0 = until cleared)";
				return;
			}
			seconds = found->get<double>();
		}
		std::optional<int> target_id;
		if (!read_optional_int(args, "target_id", target_id, error))
		{
			return;
		}
		if (target_id.has_value() && *target_id < 0)
		{
			error = "target_id must be a non-negative object id (omit it for the played character)";
			return;
		}
		constexpr double milliseconds_per_second = 1000.0;
		const auto duration_ms = static_cast<std::uint32_t>(std::lround(seconds * milliseconds_per_second));
		const auto target = static_cast<std::uint32_t>(target_id.value_or(0));
		std::string detail;
		if (active_game.agent_debug_status(status, duration_ms, target, detail))
		{
			// only the request left; the status reaches the screen on the server's ordinary messages
			result["sent"] = true;
			result["status"] = detail;
			result["duration_ms"] = duration_ms;
			result["target_id"] = target;
		}
		else
		{
			error = "set_status: " + detail;
		}
	}

	void agent_bridge::run_set_item_tint(const json& args, json& result, std::string& error)
	{
		std::optional<int> display_id;
		if (!read_optional_int(args, "display_id", display_id, error))
		{
			return;
		}
		const int target = display_id.value_or(item_art::any_display);
		const auto rgb = args.find("rgb");
		if (rgb != args.end() && rgb->is_string() && rgb->get<std::string>() == "off")
		{
			item_art::force_tint(target, std::nullopt);
			result["display_id"] = target;
			result["tint"] = "off";
			return;
		}
		std::string mode_name;
		if (!read_arg(args, "mode", std::string{"luminance"}, mode_name, error))
		{
			return;
		}
		if (mode_name != "luminance" && mode_name != "add")
		{
			error = "set_item_tint 'mode' is \"luminance\" or \"add\"";
			return;
		}
		const bool add = mode_name == "add";
		constexpr std::size_t rgb_channels = 3;
		constexpr int channel_max = 255;
		const int channel_min = add ? -channel_max : 0; // add takes signed offsets
		const bool valid = rgb != args.end() && rgb->is_array() && rgb->size() == rgb_channels &&
		                   std::ranges::all_of(*rgb, [&](const json& c)
		                   {
			                   return c.is_number_integer() && c.get<int>() >= channel_min && c.get<int>() <= channel_max;
		                   });
		if (!valid)
		{
			error = "set_item_tint needs 'rgb': [r, g, b] (0..255, or -255..255 in add mode) or \"off\"";
			return;
		}
		const appearance::palette_tint tint{add ? hb::shared::game::tint_blend::add : hb::shared::game::tint_blend::luminance,
		                                    static_cast<std::int16_t>((*rgb)[0].get<int>()),
		                                    static_cast<std::int16_t>((*rgb)[1].get<int>()),
		                                    static_cast<std::int16_t>((*rgb)[2].get<int>())};
		item_art::force_tint(target, tint);
		result["display_id"] = target;
		result["mode"] = mode_name;
		result["tint"] = *rgb;
	}

	void agent_bridge::run_set_tab_width_cap(const json& args, json& result, std::string& error)
	{
		std::optional<int> width;
		if (!read_optional_int(args, "width", width, error))
		{
			return;
		}
		if (width.has_value() && *width < tab_strip::forced_width_cap_min)
		{
			error = std::format("set_tab_width_cap 'width' must be at least {} px, room for both arrows and a tab "
			                    "(omit it to lift the cap)", tab_strip::forced_width_cap_min);
			return;
		}
		tab_strip::force_width_cap(width);
		result["width"] = width.has_value() ? json(*width) : json(nullptr);
	}

	void agent_bridge::run_preview_status(const json& args, game& active_game, json& result, std::string& error)
	{
		std::string status;
		if (!read_arg(args, "status", std::string{}, status, error))
		{
			return;
		}
		if (active_game.agent_preview_status(status))
		{
			result["status"] = status;
			result["held"] = !status.empty();
		}
		else
		{
			// an empty name always succeeds, so a failure is one of these two
			error = "preview_status needs an entered world and a status that authors a body treatment "
			        "in data/statuses.json: " +
			        status;
		}
	}

	namespace
	{
		// An open dropdown's visible rows become widgets of their own (`<id>.option<N>`, N = the option index), so a
		// test clicks a NAMED row; the dropdown keeps its option_rects for readers of the old shape (HB-0718).
		std::vector<agent_widget> with_option_rows(std::vector<agent_widget> widgets)
		{
			std::vector<agent_widget> rows;
			for (const agent_widget& widget : widgets)
			{
				const int first = widget.option_first.value_or(0);
				for (std::size_t i = 0; i < widget.option_rects.size(); ++i)
				{
					const std::size_t index = static_cast<std::size_t>(first) + i;
					agent_widget row;
					row.id = std::format("{}.option{}", widget.id, index);
					row.kind = widget_kind::list_item;
					row.label = index < widget.options.size() ? widget.options[index] : std::string{};
					row.owner = widget.owner;
					row.bounds = widget.option_rects[i];
					row.enabled = widget.enabled;
					row.covered_by = widget.covered_by;
					row.visible = widget.visible;
					row.value = std::string(checkbox_value(widget.selected.has_value() &&
					                                       static_cast<std::size_t>(*widget.selected) == index));
					rows.push_back(std::move(row));
				}
			}
			widgets.insert(widgets.end(), std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
			return widgets;
		}
	}

	void agent_bridge::run_widgets(game& active_game, renderer& target, json& result)
	{
		result["ui_width"] = target.ui_width();
		result["ui_height"] = target.ui_height();
		json list = json::array();
		for (const agent_widget& widget : with_option_rows(active_game.agent_widgets()))
		{
			list.push_back(agent_widget_json(widget));
		}
		result["widgets"] = std::move(list);
	}

	void agent_bridge::run_widget_click(const json& args, game& active_game, renderer& target, json& result,
	                                    std::string& error)
	{
		std::string id;
		bool shift = false;
		bool ctrl = false;
		mouse_button button = mouse_button::left;
		if (!read_arg(args, "id", std::string{}, id, error) || !read_click_modifiers(args, shift, ctrl, button, error))
		{
			return;
		}
		if (id.empty())
		{
			error = "widget_click requires 'id'";
			return;
		}
		const std::vector<agent_widget> widgets = with_option_rows(active_game.agent_widgets());
		const auto found = std::find_if(widgets.begin(), widgets.end(),
		                                [&id](const agent_widget& widget) { return widget.id == id; });
		if (found == widgets.end())
		{
			// no list of what IS there: `widgets` answers that, and a typo should not dump the surface
			error = "unknown widget id: " + id;
		}
		else if (!found->enabled)
		{
			// an error, never a silent no-op click - "nothing happened" is what this command removes
			error = "widget is disabled: " + id;
		}
		else if (!found->covered_by.empty())
		{
			// the click would land on whatever is in front, and reporting ok would be false evidence (HB-0122)
			error = "widget is covered by " + found->covered_by + ": " + id;
		}
		else if (!found->visible)
		{
			// a row scrolled out of its window's viewport takes no press; scroll it into view first
			error = "widget is scrolled out of view: " + id;
		}
		else
		{
			const int x = found->bounds.x + found->bounds.width / 2;
			const int y = found->bounds.y + found->bounds.height / 2;
			target.agent_set_cursor(x, y);
			inject_click(active_game, x, y, button, shift, ctrl);
			result["consumed_by"] = {{"kind", std::string(front_kind::widget)}, {"owner", found->owner}};
			result["id"] = id;
			// journalled as a plain click on another surface is, so a widget click is visible in the trail too
			journal_record(journal_channel::ui_window, "click_consumed", [&](journal_fields& fields)
			{
				fields.add("x", x)
					.add("y", y)
					.add("button", button_name(button))
					.add("kind", front_kind::widget)
					.add("owner", found->owner)
					.add("id", id);
			});
			result["x"] = x;
			result["y"] = y;
		}
	}

	void agent_bridge::run_set_audio(const json& args, game& active_game, json& result, std::string& error)
	{
		agent_audio_request request;
		if (!read_optional_bool(args, "master_muted", request.master_muted, error) ||
		    !read_optional_int(args, "master", request.master, error) ||
		    !read_optional_int(args, "music", request.music, error) ||
		    !read_optional_int(args, "effects", request.effects, error) ||
		    !read_arg(args, "persist", false, request.persist, error))
		{
			return;
		}
		std::string reply;
		if (!active_game.agent_set_audio(request, reply, error))
		{
			return;
		}
		try
		{
			result = json::parse(reply);
		}
		catch (const std::exception&)
		{
			error = "set_audio serialization failed";
		}
	}

	void agent_bridge::run_modifiers(const json& args, game& active_game, json& result, std::string& error)
	{
		std::optional<bool> shift;
		std::optional<bool> ctrl;
		std::optional<bool> alt;
		if (!read_optional_bool(args, "shift", shift, error) ||
		    !read_optional_bool(args, "ctrl", ctrl, error) || !read_optional_bool(args, "alt", alt, error))
		{
			return;
		}
		// the reply is the resolved LATCH, not the effective state, so a caller sees what it is holding
		const input_modifiers latch = active_game.agent_set_modifier_latch(shift, ctrl, alt);
		result["shift"] = latch.shift;
		result["ctrl"] = latch.ctrl;
		result["alt"] = latch.alt;
	}

	//-----------------------------------------------------------------------------
	// the world commands
	//-----------------------------------------------------------------------------

	bool agent_bridge::read_entities_filter(const json& args, agent_world_request& out, std::string& error)
	{
		bool on_screen = false;
		if (!read_string_list(args, "kinds", "entity kind names", out.kinds, error) ||
		    !read_arg(args, "on_screen", false, on_screen, error))
		{
			return false;
		}
		for (const std::string& kind : out.kinds)
		{
			if (std::ranges::find(entity_kind_names, kind) == entity_kind_names.end())
			{
				error = "unknown entity kind: " + kind + " (player, npc, creature, item, object, fish)";
				return false;
			}
		}
		out.on_screen_only = on_screen;
		std::optional<std::uint64_t> radius;
		std::optional<std::uint64_t> max_count;
		if (!read_optional_bound(args, "radius", radius, error) || !read_optional_bound(args, "max", max_count, error))
		{
			return false;
		}
		if (radius)
		{
			out.radius_tiles = static_cast<int>(std::min<std::uint64_t>(*radius, std::numeric_limits<int>::max()));
		}
		if (max_count)
		{
			out.max_count = static_cast<std::size_t>(*max_count);
		}
		return true;
	}

	bool agent_bridge::read_time_of_day(const json& args, agent_world_request& out, std::string& error)
	{
		const auto found = args.find("t01");
		if (found == args.end() || found->is_null())
		{
			error = "set_time_of_day needs 't01': a number in [0, 1], or \"off\"";
			return false;
		}
		if (found->is_string() && found->get<std::string>() == time_of_day_off)
		{
			out.time01.reset();
			return true;
		}
		if (!found->is_number())
		{
			error = "t01 must be a number in [0, 1], or \"off\"";
			return false;
		}
		const double time01 = found->get<double>();
		if (!(time01 >= time_of_day_min && time01 <= time_of_day_max))
		{
			error = "t01 must be in [0, 1]";
			return false;
		}
		// 1.0 is midnight again: the sky clock lives in [0, 1)
		out.time01 = time01 >= time_of_day_max ? time_of_day_min : time01;
		return true;
	}

	bool agent_bridge::read_light_clock(const json& args, agent_world_request& out, std::string& error)
	{
		const auto found = args.find("seconds");
		if (found == args.end())
		{
			error = "light_clock needs 'seconds': a number to pin the light clock, or null to follow it again";
			return false;
		}
		if (found->is_null())
		{
			out.light_clock_seconds.reset();
			return true;
		}
		if (!found->is_number())
		{
			error = "seconds must be a number, or null";
			return false;
		}
		const double seconds = found->get<double>();
		if (!(seconds >= light_clock_min_seconds && seconds <= light_clock_max_seconds))
		{
			error = std::format("seconds must be in [{}, {}]", light_clock_min_seconds, light_clock_max_seconds);
			return false;
		}
		out.light_clock_seconds = seconds;
		return true;
	}

	bool agent_bridge::read_press_bench(const json& args, agent_world_request& out, std::string& error)
	{
		if (!read_arg(args, "repeats", default_press_bench_repeats, out.press_repeats, error) ||
		    !read_arg(args, "live_path", std::string{}, out.press_live_path, error))
		{
			return false;
		}
		if (out.press_repeats < 1 || out.press_repeats > max_press_bench_repeats)
		{
			error = std::format("repeats must be 1..{}", max_press_bench_repeats);
			return false;
		}
		if (!out.press_live_path.empty() && out.press_live_path != press_live_path::old_path &&
		    out.press_live_path != press_live_path::new_path)
		{
			error = std::format("live_path must be '{}' or '{}'", press_live_path::old_path, press_live_path::new_path);
			return false;
		}
		if (args.contains("display_id") && !args["display_id"].is_null())
		{
			int display_id = 0;
			if (!read_arg(args, "display_id", 0, display_id, error))
			{
				return false;
			}
			if (display_id < 0 || display_id > max_display_id)
			{
				error = std::format("display_id must be 0..{}", max_display_id);
				return false;
			}
			out.press_display_id = display_id;
		}
		return true;
	}

	bool agent_bridge::read_god(const json& args, agent_world_request& out, std::string& error)
	{
		const auto found = args.find("on");
		if (found == args.end() || !found->is_boolean())
		{
			error = "set_god needs 'on': true or false";
			return false;
		}
		out.god = found->get<bool>();
		return true;
	}

	bool agent_bridge::read_staff_tags(const json& args, agent_world_request& out, std::string& error)
	{
		const auto found = args.find("visible");
		if (found == args.end() || !found->is_boolean())
		{
			error = "set_staff_tags needs 'visible': true or false";
			return false;
		}
		out.staff_tags_visible = found->get<bool>();
		return true;
	}

	bool agent_bridge::read_fishing_auto_strike(const json& args, agent_world_request& out, std::string& error)
	{
		if (!read_arg(args, "on", std::string{}, out.fishing_on, error) ||
		    !read_arg(args, "delay_ms", 0, out.fishing_delay_ms, error))
		{
			return false;
		}
		if (out.fishing_on != "pull" && out.fishing_on != "nibble" && out.fishing_on != "off")
		{
			error = "fishing_auto_strike needs 'on': pull, nibble or off";
			return false;
		}
		if (out.fishing_delay_ms < 0 || out.fishing_delay_ms > max_fishing_auto_delay_ms)
		{
			error = std::format("delay_ms must be 0..{}", max_fishing_auto_delay_ms);
			return false;
		}
		return true;
	}

	bool agent_bridge::read_path_bench(const json& args, agent_world_request& out, std::string& error)
	{
		if (!read_arg(args, "fixture", std::string{}, out.fixture_path, error) ||
		    !read_arg(args, "repeats", default_path_bench_repeats, out.bench_repeats, error))
		{
			return false;
		}
		if (out.bench_repeats < 1 || out.bench_repeats > max_path_bench_repeats)
		{
			error = std::format("repeats must be 1..{}", max_path_bench_repeats);
			return false;
		}
		return true;
	}

	bool agent_bridge::read_world_request(const json& args, command which, agent_world_request& out, std::string& error)
	{
		switch (which)
		{
		case command::entities:
			out.command = agent_world_command::entities;
			return read_entities_filter(args, out, error);
		case command::tile_to_screen:
		case command::walk_to:
			out.command = which == command::walk_to ? agent_world_command::walk_to : agent_world_command::tile_to_screen;
			if (!args.contains("x") || !args.contains("y"))
			{
				error = "needs the map tile 'x' and 'y'";
				return false;
			}
			return read_arg(args, "x", 0, out.tile_x, error) && read_arg(args, "y", 0, out.tile_y, error);
		case command::set_time_of_day:
			out.command = agent_world_command::set_time_of_day;
			return read_time_of_day(args, out, error);
		case command::set_god:
			out.command = agent_world_command::set_god;
			return read_god(args, out, error);
		case command::set_staff_tags:
			out.command = agent_world_command::set_staff_tags;
			return read_staff_tags(args, out, error);
		case command::close_window:
			out.command = agent_world_command::close_window;
			return read_arg(args, "name", std::string{}, out.window_name, error);
		case command::inject_message:
			out.command = agent_world_command::inject_message;
			return read_injected_messages(args, out, error);
		case command::path_bench:
			out.command = agent_world_command::path_bench;
			return read_path_bench(args, out, error);
		case command::feed_push:
			// feed_push {text, kind?, font?}: the text is parsed as a template with every syntax allowed (HB-0481)
			out.command = agent_world_command::feed_push;
			return read_arg(args, "text", std::string{}, out.feed_text, error) &&
			       read_arg(args, "kind", std::string{"info"}, out.feed_kind, error) &&
			       read_arg(args, "font", std::string{"body"}, out.feed_font, error);
		case command::fishing_auto_strike:
			out.command = agent_world_command::fishing_auto_strike;
			return read_fishing_auto_strike(args, out, error);
		case command::light_clock:
			out.command = agent_world_command::light_clock;
			return read_light_clock(args, out, error);
		case command::press_bench:
			out.command = agent_world_command::press_bench;
			return read_press_bench(args, out, error);
		default:
			error = "not a world command";
			return false;
		}
	}

	bool agent_bridge::read_required_bounded(const json& args, std::string_view key, std::uint32_t max,
	                                         std::uint32_t& out, std::string& error)
	{
		const auto found = args.find(key);
		if (found == args.end() || found->is_null())
		{
			error = std::format("needs '{}'", key);
			return false;
		}
		if (!found->is_number_integer() || found->get<std::int64_t>() < 0 || found->get<std::int64_t>() > max)
		{
			error = std::format("{} must be a whole number 0..{}", key, max);
			return false;
		}
		out = static_cast<std::uint32_t>(found->get<std::int64_t>());
		return true;
	}

	bool agent_bridge::read_injected_messages(const json& args, agent_world_request& out, std::string& error)
	{
		if (!read_arg(args, "type", std::string{}, out.message_type, error))
		{
			return false;
		}
		if (out.message_type == inject_type_script_strings)
		{
			return read_injected_script_strings(args, out, error);
		}
		if (out.message_type == inject_type_subtitle_changed)
		{
			return read_injected_subtitle(args, out, error);
		}
		if (out.message_type == inject_type_script_text)
		{
			return read_injected_script_text(args, out, error);
		}
		if (out.message_type == inject_type_raw)
		{
			return read_injected_raw(args, out, error);
		}
		error = std::format("inject_message type must be {}, {}, {} or {}", inject_type_script_strings,
		                    inject_type_subtitle_changed, inject_type_script_text, inject_type_raw);
		return false;
	}

	bool agent_bridge::read_injected_raw(const json& args, agent_world_request& out, std::string& error)
	{
		std::uint32_t id = 0;
		std::string hex;
		if (!read_required_bounded(args, "id", std::numeric_limits<std::uint16_t>::max(), id, error) ||
		    !read_arg(args, "payload", std::string{}, hex, error))
		{
			return false;
		}
		if (hex.size() % hex_digits_per_byte != 0 || hex.size() / hex_digits_per_byte > max_inject_raw_bytes)
		{
			error = std::format("payload must be hex, two digits a byte, at most {} bytes", max_inject_raw_bytes);
			return false;
		}
		// the wire's own framing: the u16 message id, little-endian, then the body
		hb::shared::net::message raw;
		raw.payload.reserve(hb::shared::net::message_id_size + hex.size() / hex_digits_per_byte);
		raw.payload.push_back(static_cast<std::uint8_t>(id & std::numeric_limits<std::uint8_t>::max()));
		raw.payload.push_back(static_cast<std::uint8_t>(id >> hb::shared::units::bits_per_byte));
		for (std::size_t at = 0; at < hex.size(); at += hex_digits_per_byte)
		{
			const char* first = hex.data() + at;
			const char* last = first + hex_digits_per_byte;
			std::uint32_t value = 0;
			const auto [stopped, failure] = std::from_chars(first, last, value, hex_base);
			if (failure != std::errc{} || stopped != last)
			{
				error = std::format("payload is not hex at character {}", at);
				return false;
			}
			raw.payload.push_back(static_cast<std::uint8_t>(value));
		}
		out.messages.push_back(std::move(raw));
		return true;
	}

	bool agent_bridge::read_injected_script_strings(const json& args, agent_world_request& out, std::string& error)
	{
		using hb::shared::net::script_string_row;
		const auto found = args.find("rows");
		if (found == args.end() || !found->is_array())
		{
			error = "script_strings needs 'rows': [{id, text}, ...] (the WHOLE table, as the server sends it)";
			return false;
		}
		std::vector<script_string_row> rows;
		for (const json& entry : *found)
		{
			if (!entry.is_object())
			{
				error = "each row must be an object {id, text}";
				return false;
			}
			std::uint32_t id = 0;
			script_string_row row;
			if (!read_required_bounded(entry, "id", std::numeric_limits<std::uint16_t>::max(), id, error) ||
			    !read_arg(entry, "text", std::string{}, row.text, error))
			{
				return false;
			}
			row.id = static_cast<std::uint16_t>(id);
			rows.push_back(std::move(row));
		}
		// the blob is sorted by id, as the server serializes it
		std::ranges::sort(rows, {}, &script_string_row::id);
		hb::shared::net::cache_update update;
		update.resource = static_cast<std::uint16_t>(hb::shared::net::cache_resource::script_strings);
		update.bytes = hb::shared::net::serialize_script_strings_blob(rows);
		update.server_hash = hb::shared::util::fnv1a_64(update.bytes);
		out.messages.push_back(update.serialize());
		return true;
	}

	bool agent_bridge::read_injected_subtitle(const json& args, agent_world_request& out, std::string& error)
	{
		std::uint32_t object_id = 0;
		std::uint32_t slot = 0;
		std::uint32_t subtitle_id = 0;
		if (!read_required_bounded(args, "object_id", std::numeric_limits<std::uint32_t>::max(), object_id, error) ||
		    !read_required_bounded(args, "slot", std::numeric_limits<std::uint8_t>::max(), slot, error) ||
		    !read_required_bounded(args, "subtitle_id", std::numeric_limits<std::uint16_t>::max(), subtitle_id, error))
		{
			return false;
		}
		hb::shared::net::entity_subtitle_changed changed;
		changed.object_id = object_id;
		changed.slot = static_cast<std::uint8_t>(slot);
		changed.line.subtitle_id = static_cast<std::uint16_t>(subtitle_id);
		const auto colour = args.find("colour");
		if (colour != args.end() && !colour->is_null())
		{
			if (!colour->is_array() || colour->size() != inject_colour_channels)
			{
				error = "colour must be [r, g, b] (omit it for the default gold)";
				return false;
			}
			std::array<std::uint32_t, inject_colour_channels> channel{};
			for (std::size_t index = 0; index < inject_colour_channels; ++index)
			{
				const json& value = (*colour)[index];
				if (!value.is_number_integer() || value.get<std::int64_t>() < 0 ||
				    value.get<std::int64_t>() > std::numeric_limits<std::uint8_t>::max())
				{
					error = "each colour channel must be a whole number 0..255";
					return false;
				}
				channel[index] = static_cast<std::uint32_t>(value.get<std::int64_t>());
			}
			changed.line.has_colour = 1;
			changed.line.r = static_cast<std::uint8_t>(channel[0]);
			changed.line.g = static_cast<std::uint8_t>(channel[1]);
			changed.line.b = static_cast<std::uint8_t>(channel[2]);
		}
		out.messages.push_back(changed.serialize());
		return true;
	}

	bool agent_bridge::read_injected_script_text(const json& args, agent_world_request& out, std::string& error)
	{
		std::uint32_t string_id = 0;
		std::string audience;
		if (!read_required_bounded(args, "string_id", std::numeric_limits<std::uint16_t>::max(), string_id, error) ||
		    !read_arg(args, "audience", std::string(inject_audience_names[0]), audience, error))
		{
			return false;
		}
		const auto named = std::ranges::find(inject_audience_names, audience);
		if (named == inject_audience_names.end())
		{
			error = "audience must be notify or announce";
			return false;
		}
		hb::shared::net::script_text line;
		line.string_id = static_cast<std::uint16_t>(string_id);
		line.audience = static_cast<std::uint8_t>(named - inject_audience_names.begin());
		out.messages.push_back(line.serialize());
		return true;
	}

	void agent_bridge::run_world(const json& args, command which, game& active_game, json& result, std::string& error)
	{
		agent_world_request request;
		if (!read_world_request(args, which, request, error))
		{
			return;
		}
		std::string reply;
		if (!active_game.agent_world(request, reply, error))
		{
			return;
		}
		result = json::parse(reply, nullptr, false);
		if (result.is_discarded() || !result.is_object())
		{
			result = json::object();
			error = "world reply serialization failed";
		}
	}

	//-----------------------------------------------------------------------------
	// the journal commands
	//-----------------------------------------------------------------------------

	void agent_bridge::run_journal_drain(const json& args, json& result, std::string& error)
	{
		journal_selector selector;
		if (!read_journal_selector(args, selector, error))
		{
			return;
		}
		// `since` 0 = everything retained (seq 0 is never assigned); read signed and floored at zero so a
		// negative cannot wrap far past the ring and answer "nothing happened"
		std::int64_t requested_since = 0;
		std::int64_t requested_max = static_cast<std::int64_t>(journal_default_drain_max);
		if (!read_arg(args, "since", static_cast<std::int64_t>(0), requested_since, error) ||
		    !read_arg(args, "max", static_cast<std::int64_t>(journal_default_drain_max), requested_max,
		              error))
		{
			return;
		}
		const auto since = static_cast<std::uint64_t>(std::max<std::int64_t>(0, requested_since));
		const std::size_t max_events = clamp_event_max(requested_max);

		std::vector<journal_event> drained;
		const agent_journal::drain_result drain = agent_journal::get().drain(
			since, max_events, selector, drained, journal_drain_accounting::consume);

		json events = journal_events_json(drained);
		result["cursor"] = drain.cursor;
		result["dropped"] = drain.dropped;
		result["truncated"] = drain.truncated;
		// RAW events behind the rows, so a reader ignoring `count` cannot mistake a collapse for a loss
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
		const std::size_t max_events = clamp_event_max(requested_max);

		std::vector<journal_event> newest_first;
		const agent_journal::query_result query =
			agent_journal::get().query(window, max_events, selector, newest_first);

		// runs collapse as a drain's do (seq = the run's OLDEST event), so build oldest-first, then flip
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
		// keys are PREFIX selectors applied in sorted key order, so a narrow one ("net.errors") always
		// overrides the broad one ("net") it extends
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
		// a wrong-typed capacity is REFUSED: a silently ignored config write is what this reply rules out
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

	//-----------------------------------------------------------------------------
	// wait_for
	//-----------------------------------------------------------------------------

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
				// the index is prefixed onto the read's own message, so the caller learns WHICH condition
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
				if (!read_data_filter(entry, condition.data, error))
				{
					error = "condition " + std::to_string(index) + ": " + error;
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
		// signed and floored, as journal_drain's cursor: a negative `since` would wrap into an empty trail
		std::int64_t requested_since = 0;
		if (!read_arg(args, "timeout_ms", default_wait_timeout_ms, requested_timeout_ms, error) ||
		    !read_arg(args, "since", static_cast<std::int64_t>(0), requested_since, error))
		{
			return false;
		}
		const int timeout_ms = std::clamp(requested_timeout_ms, 0, max_wait_timeout_ms);
		wait.request_id = request.value("id", json(nullptr));
		// event conditions match only what arrives from HERE on ("did this happen next"); the reply echoes
		// it as `scan_from` so the trail is never mistaken for the matched window
		wait.scan_seq = agent_journal::get().next_seq();
		wait.match_from = wait.scan_seq;
		// the trail defaults to the same point, so a timed-out reply never replays an older matching event;
		// a caller wanting earlier history names a `since`
		const auto given_since = args.find("since");
		wait.trail_since = (given_since == args.end() || given_since->is_null())
			? wait.scan_seq
			: static_cast<std::uint64_t>(std::max<std::int64_t>(0, requested_since));
		wait.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
		m_pending_waits.push_back(std::move(wait));
		return true;
	}

	bool agent_bridge::event_satisfies(const wait_condition& condition, const journal_event& recorded,
	                                   const json& data)
	{
		if (!journal_channel_matches(recorded.channel, condition.channel))
		{
			return false;
		}
		if (!condition.type.empty() && condition.type != recorded.type)
		{
			return false;
		}
		if (!condition.data.admits(recorded.data))
		{
			return false;
		}
		for (const auto& [key, value] : condition.match.items())
		{
			const auto found = data.find(key);
			if (found == data.end() || *found != value)
			{
				return false;
			}
		}
		return true;
	}

	void agent_bridge::append_wait_trail(const pending_wait& wait, json& result)
	{
		std::vector<journal_event> drained;
		// OBSERVE, not consume: the MCP server fires a zero-timeout wait after every tool call, so a consuming
		// trail would swallow the dropped counter the caller's own drain must see
		const agent_journal::drain_result drain =
			agent_journal::get().drain(wait.trail_since, journal_default_drain_max, journal_selector{},
			                           drained, journal_drain_accounting::observe);
		// a wait trail is a drain reply in every respect, collapse included
		json events = journal_events_json(drained);
		result["cursor"] = drain.cursor;
		result["dropped"] = drain.dropped;
		result["truncated"] = drain.truncated;
		result["raw"] = drained.size();
		// where MATCHING began, which is not where the trail began
		result["scan_from"] = wait.match_from;
		result["events"] = std::move(events);
	}

	void agent_bridge::settle_waits(game& active_game)
	{
		if (m_pending_waits.empty())
		{
			return;
		}

		// ONE bounded peek for all waits, from the oldest scan point, into reused scratch; what it could not
		// reach this frame is reached on the next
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
			// WHAT satisfied the wait: the whole event, or the state value read (which one says which kind)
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
					if (event_satisfies(condition, recorded, event_data[e]))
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
			// a timeout is a NORMAL outcome (ok, satisfied false): "this never happened" is often the check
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
			// the state as the wait SETTLED, on both outcomes - it saves a follow-up get_state either way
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
