#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "agent_journal.h"

#include "shared/net/tcp_socket.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{

	class game;
	class renderer;

	// External-agent test bridge: a localhost TCP command channel that lets an out-of-process
	// MCP server drive and inspect the running client - screenshots, synthetic input, state
	// queries, and the event journal (agent_journal.h). Protocol is newline-delimited JSON: one
	// request object per line ({"id",..,"cmd",..,"args",..}) answered by one response object per
	// line ({"id",..,"ok",..,"result"|"error"}).
	//
	// Pumped once per frame from the application loop, on the main thread, AFTER render and
	// before present - so a screenshot command captures the frame just drawn, injected input
	// flows through the exact same event path as real input (see events.h), and touching the
	// game/renderer needs no locking.
	//
	// MOST commands answer inside the same poll, but `wait_for` does NOT: it registers a pending
	// wait that later polls settle, so its reply can arrive many frames after its request. Replies
	// are therefore no longer strictly in request order and a caller must correlate on the echoed
	// "id". A held wait costs one check per frame - it never blocks, sleeps, or stops the bridge
	// from serving other commands.
	//
	// Compiled ONLY in debug/testing builds (DEF_CLAUDE_TESTING); release builds contain none of
	// this. In debug it is enabled by default (the application starts it unless --no-agent-bridge).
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

		// Accepts a pending connection, drains and dispatches any complete command lines, writes
		// replies, and settles any pending wait_for. Fully non-blocking: returns immediately when
		// there is nothing to do.
		void poll(game& active_game, renderer& target);

	private:
		// One condition inside a wait_for request. Either an EVENT condition (a channel prefix
		// selector, an optional type, and an optional `match` object every key of which must agree
		// with the event's data) or a STATE condition (a get_state key that must equal a value).
		struct wait_condition
		{
			bool is_state = false;
			std::string channel;        // event form: dotted prefix selector ("" / "*" = any channel)
			std::string type;           // event form: empty matches any type on the channel
			nlohmann::json match;       // event form: the required data keys (an object; may be empty)
			std::string state_key;      // state form: the get_state key to read
			nlohmann::json equals;      // state form: the value that key must equal
			nlohmann::json source;      // the caller's own condition object, echoed back in `matched`
		};

		// A wait_for held across frames. Answered when one of its conditions matches or its deadline
		// passes; discarded unanswered if the client disconnects first.
		struct pending_wait
		{
			nlohmann::json request_id;
			std::vector<wait_condition> conditions;
			std::uint64_t trail_since = 0;  // the `since` the reply's journal trail is drained from
			std::uint64_t scan_seq = 0;     // the next journal seq this wait has yet to examine
			std::uint64_t match_from = 0;   // where matching STARTED; scan_seq walks on from it, this does not
			std::chrono::steady_clock::time_point deadline;
			bool settled = false;           // answered this pass; retired after the sweep
		};

		// Parses one request line, validates the envelope, and builds the reply. Returns true when
		// out_reply holds a response to send now; false when the command was registered for a later poll
		// to answer (wait_for). Never throws: a malformed request is answered, not propagated.
		bool dispatch_line(const std::string& line, game& active_game, renderer& target, std::string& out_reply);

		// Runs one parsed command, filling `result` or setting `error`. Returns true when a reply is owed
		// now, false when the command registered itself for a later poll (wait_for alone). Split out of
		// dispatch_line so ONE catch can stand behind every command as a backstop: each command checks its
		// own argument types, and what none of them anticipated still has to become an error reply rather
		// than an exception in the frame pump.
		bool run_command(const std::string& cmd, const nlohmann::json& request, const nlohmann::json& args,
		                 game& active_game, renderer& target, nlohmann::json& result, std::string& error);

		// journal_drain / journal_query / journal_config: fill `result`, or set `error` on a bad request.
		// journal_drain is the CONSUMING pager the MCP streaming pump runs on; journal_query is the
		// non-consuming event-log read (newest first, live unless a window is given) everything else uses.
		void run_journal_drain(const nlohmann::json& args, nlohmann::json& result, std::string& error);
		void run_journal_query(const nlohmann::json& args, nlohmann::json& result, std::string& error);
		void run_journal_config(const nlohmann::json& args, nlohmann::json& result, std::string& error);
		// wait_for: true when the wait was registered and no reply is owed yet; false when the request was
		// rejected outright (`error` says why) and the caller must answer now.
		bool register_wait(const nlohmann::json& request, const nlohmann::json& args, std::string& error);

		// Evaluates every pending wait against the events appended since it last looked and against the
		// current state, answers the ones that are satisfied or out of time, and drops them. One pass per
		// frame; no blocking and no waiting on anything.
		void settle_waits(game& active_game);

		// Builds the common tail of a wait reply: the journal trail from `since` plus cursor/dropped.
		void append_wait_trail(const pending_wait& wait, nlohmann::json& result);

		// Sends one already-built reply object as a line. Drops the client on failure.
		bool send_reply(const nlohmann::json& reply);

		// Closes the client socket and forgets everything tied to it - including every pending wait,
		// because a wait whose socket has gone must never be answered into the void.
		void drop_client(const char* reason);

		hb::shared::net::tcp_listener m_listener;
		hb::shared::net::tcp_socket m_client;  // one client at a time (the MCP server bridge process)
		std::string m_inbound;                 // accumulates bytes until a full '\n'-terminated line arrives
		std::vector<pending_wait> m_pending_waits;
		// scratch reused by settle_waits so a held wait allocates nothing per frame
		std::vector<journal_event> m_wait_events;
	};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
