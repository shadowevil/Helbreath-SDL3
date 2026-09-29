#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The client's per-frame EVENT JOURNAL: a fixed-capacity ring of everything worth noticing as it
	// happens, so a driving agent reads a trail instead of polling and missing everything between polls
	// (.claude/design/plans/completed/agent_bridge_streaming.md, part 1).
	//
	// It is deliberately NOT part of agent_bridge. Emission sites are spread across the client
	// (sound_manager, in_game_screen, world_connection, screen_manager, dialog_manager) and none of them
	// should take a dependency on the bridge's socket to record an event: the bridge stays a socket plus a
	// command dispatcher and only READS this. Debug/testing builds only.
	//
	// APPENDS ARE NOT MAIN-THREAD-ONLY. The log observer (log::set_observer) fires from whichever thread
	// logged, while draining happens on the main thread in the frame pump, so the ring is mutex-guarded.
	// Nothing on the append or drain path may call hb::log - the observer runs with the logger's own lock
	// released, so logging from inside it recurses forever.

	// One event class, as a dotted lowercase channel. This closed set IS the vocabulary; channel
	// SELECTORS (drain filters, config keys, wait conditions) match it by whole dotted segment, so
	// "state" selects all three state channels while "stat" selects nothing.
	//
	// The last four are DIAGNOSTIC channels, grouped by origin and severity rather than by the specific
	// event: an agent subscribes to "everything that went wrong" without having to know which faults
	// exist yet, and a new recoverable fault joins client.warnings instead of minting a channel of its
	// own. `type` still says what happened and `data` still says which thing it happened to.
	enum class journal_channel : std::uint8_t
	{
		state_player,     // player_moved, player_stat_changed, stance_changed
		state_map,        // map_changed
		state_entity,     // entity_appeared, entity_left
		audio_sound,      // sound_play (successful triggers only; a refusal is a client warning), sound_stop, field_loop,
		                  // impact_folded (a cast's impact sound landing with an identical one, sounded once)
		visual_damage,    // damage_number
		visual_effect,    // effect_start, spell_start, spell_shot, cast_beat
		net_packet,       // packet_in, packet_out - ordinary traffic is observational, not diagnostic
		chat_message,     // chat_line (a broadcast arrived, own lines included), chat_send (the input line sent)
		ui_screen,        // screen_changed
		ui_window,        // window_opened, window_closed
		ui_button,        // button_activated
		client_warnings,  // sound_refused, log_line (warning), and future recoverable client faults
		client_errors,    // log_line (error), and future hard client faults
		net_warnings,     // DECLARED but silent: future warnings (a retry, an out-of-order packet)
		net_errors,       // connect_failed, connection_lost, and future connection-level failures
	};

	// Every channel in enum order - the iteration order of journal_config's reply.
	inline constexpr std::array journal_channels{
		journal_channel::state_player,    journal_channel::state_map,     journal_channel::state_entity,
		journal_channel::audio_sound,     journal_channel::visual_damage,  journal_channel::visual_effect,
		journal_channel::net_packet,      journal_channel::chat_message,   journal_channel::ui_screen,
		journal_channel::ui_window,       journal_channel::ui_button,      journal_channel::client_warnings,
		journal_channel::client_errors,   journal_channel::net_warnings,   journal_channel::net_errors,
	};

	constexpr char journal_channel_separator = '.';   // the dotted-segment separator
	constexpr std::string_view journal_channel_all = "*";  // the selector that matches every channel

	// The wire name of a channel. Not user-facing text (nothing here is): it is a protocol token.
	[[nodiscard]] constexpr std::string_view journal_channel_name(journal_channel channel)
	{
		switch (channel)
		{
		case journal_channel::state_player:
			return "state.player";
		case journal_channel::state_map:
			return "state.map";
		case journal_channel::state_entity:
			return "state.entity";
		case journal_channel::audio_sound:
			return "audio.sound";
		case journal_channel::visual_damage:
			return "visual.damage";
		case journal_channel::visual_effect:
			return "visual.effect";
		case journal_channel::net_packet:
			return "net.packet";
		case journal_channel::chat_message:
			return "chat.message";
		case journal_channel::ui_screen:
			return "ui.screen";
		case journal_channel::ui_window:
			return "ui.window";
		case journal_channel::ui_button:
			return "ui.button";
		case journal_channel::client_warnings:
			return "client.warnings";
		case journal_channel::client_errors:
			return "client.errors";
		case journal_channel::net_warnings:
			return "net.warnings";
		case journal_channel::net_errors:
			return "net.errors";
		default:
			return "unknown";
		}
	}

	// Does `selector` (a dotted PREFIX, "" or "*" for everything) select this channel? Matching is by
	// whole segment, never raw string prefix: "state" selects state.player, "stat" selects nothing. A raw
	// prefix test is the kind of thing that passes in testing and quietly over-matches later.
	[[nodiscard]] constexpr bool journal_channel_matches(journal_channel channel, std::string_view selector)
	{
		if (selector.empty() || selector == journal_channel_all)
		{
			return true;
		}
		const std::string_view name = journal_channel_name(channel);
		if (name.size() < selector.size() || name.substr(0, selector.size()) != selector)
		{
			return false;
		}
		return name.size() == selector.size() || name[selector.size()] == journal_channel_separator;
	}

	// Ring capacity. 4096 events is the starting figure from the contract; the bounds keep a
	// journal_config caller from asking for something absurd in either direction.
	constexpr std::size_t journal_default_capacity = 4096;
	constexpr std::size_t journal_min_capacity = 16;
	constexpr std::size_t journal_max_capacity = 65536;

	// How many RAW events one drain returns when the caller names no limit. A drain is one reply LINE on
	// the bridge socket, so an unbounded one is a multi-megabyte line; the caller pages with the returned
	// cursor instead. The ceiling on what a caller may ask for is journal_max_capacity - the ring itself.
	//
	// 1000 rather than the original 512 because the reply now COALESCES runs of consecutive identical
	// events into one counted row (agent_bridge.cpp, journal_events_json): the text a busy scene produces
	// is dominated by the same creature emitting the same event over and over, and collapsing those is
	// what makes a wider window affordable. This still counts RAW events, so cursor arithmetic is
	// unchanged - only the text handed back is denser.
	constexpr std::size_t journal_default_drain_max = 1000;

	// How many RAW events one QUERY returns when the caller names no limit. The live view is a screenful
	// of the newest events, not a transcript; older history is paged with more_older / older_before_seq.
	constexpr std::size_t journal_default_query_max = 200;

	// Does a drain OWN the read accounting it touches, or is it only looking?
	//
	// The dropped counter is a ONE-SHOT warning: whoever reads it clears it, and the next reader is told
	// nothing happened. That is right for the caller pacing itself on the cursor and wrong for every side
	// read - a wait_for's trail, say - because a side read that clears it makes real data loss invisible
	// to the caller whose accounting it actually was. Measured on a 16-event ring: a drain reported 83
	// evictions, and after one intervening wait_for the caller's own drain reported 0.
	enum class journal_drain_accounting : std::uint8_t
	{
		consume,  // the caller pages on this cursor: take the dropped counter and move the read mark
		observe,  // a side read: report what is outstanding, clear nothing, move nothing
	};

	// One recorded event. `data` is a complete JSON OBJECT as text ("{...}"), built by journal_fields -
	// deliberately pre-serialized so an emission site pays no JSON-library cost and no header in the
	// client picks up nlohmann just to record something. The bridge parses it back only when it has to
	// (assembling a reply, or testing a wait_for match).
	struct journal_event
	{
		std::uint64_t seq = 0;    // monotonic from client start, never reused: the cursor basis
		std::uint64_t t_ms = 0;   // milliseconds since the journal came up (the real interval between events)
		std::uint64_t frame = 0;  // the frame counter, so an event correlates with a screenshot of that frame
		journal_channel channel = journal_channel::state_player;
		std::string type;
		std::string data;
	};

	// What ONE drain selects, on two independent axes.
	//
	// `channels` matches by dotted-segment PREFIX (journal_channel_matches), the way it always has.
	// `types` and `exclude_types` match the event's `type` string EXACTLY - a type is a short closed
	// token, and a prefix rule there would make "entity_hp" silently also select a future
	// "entity_hp_regen", which is the over-match the channel rule already refuses to make.
	//
	// An empty list is NO restriction on that axis, so a default-constructed selector drains everything
	// and the pre-existing channel-only calls keep their exact behaviour. With both type lists given,
	// `types` is applied FIRST and `exclude_types` narrows what it admitted - stated in that order
	// because it is the only order in which giving both is not a contradiction.
	//
	// Why this lives in the drain rather than in the caller: `max` counts events the drain RETURNS, and
	// the cursor/truncation contract is written in terms of those. Filtering after the fact would make
	// `max` count events the caller never sees, and a truncated drain would page from the wrong seq -
	// which is precisely the failure a noisy state.entity produces (entity_moved eating the whole budget
	// so the attack_event past it never arrives).
	struct journal_selector
	{
		std::vector<std::string> channels;
		std::vector<std::string> types;
		std::vector<std::string> exclude_types;

		[[nodiscard]] bool matches(journal_channel channel, std::string_view type) const
		{
			if (!channels.empty())
			{
				bool wanted = false;
				for (const std::string& selector : channels)
				{
					if (journal_channel_matches(channel, selector))
					{
						wanted = true;
						break;
					}
				}
				if (!wanted)
				{
					return false;
				}
			}
			if (!types.empty() && std::ranges::find(types, type) == types.end())
			{
				return false;
			}
			return std::ranges::find(exclude_types, type) == exclude_types.end();
		}
	};

	// The slice of history ONE query reads. Every bound is optional and independent; with none of them the
	// query is the LIVE view (the newest events). The time bounds are journal ms (an event's t_ms) and
	// inclusive; the seq bounds are exclusive, so the newest_seq noted before an action is the after_seq
	// that returns exactly what the action produced, and the older_before_seq of one page is the
	// before_seq of the next.
	struct journal_window
	{
		std::optional<std::uint64_t> from_ms;
		std::optional<std::uint64_t> to_ms;
		std::optional<std::uint64_t> after_seq;
		std::optional<std::uint64_t> before_seq;

		[[nodiscard]] bool is_live() const
		{
			return !from_ms && !to_ms && !after_seq && !before_seq;
		}

		[[nodiscard]] bool admits(const journal_event& candidate) const
		{
			if (after_seq && candidate.seq <= *after_seq)
			{
				return false;
			}
			if (before_seq && candidate.seq >= *before_seq)
			{
				return false;
			}
			if (from_ms && candidate.t_ms < *from_ms)
			{
				return false;
			}
			return !to_ms || candidate.t_ms <= *to_ms;
		}
	};

	// A minimal JSON-object builder for an event's `data`. Escapes what JSON requires, so a log line
	// carrying quotes or backslashes cannot corrupt a drain reply.
	class journal_fields
	{
	public:
		journal_fields& add(std::string_view key, std::string_view value);
		// explicit, because without it a string literal would bind to the bool overload (pointer-to-bool
		// is a standard conversion and beats the user-defined conversion to string_view)
		journal_fields& add(std::string_view key, const char* value);
		journal_fields& add(std::string_view key, bool value);

		// Integers and reals go through templates so an int argument cannot be ambiguous between the
		// int64 and bool overloads (both would be plain conversions).
		template <std::integral value_type>
			requires(!std::same_as<value_type, bool>)
		journal_fields& add(std::string_view key, value_type value)
		{
			return add_integer(key, static_cast<std::int64_t>(value));
		}

		template <std::floating_point value_type>
		journal_fields& add(std::string_view key, value_type value)
		{
			return add_real(key, static_cast<double>(value));
		}

		// The finished object text, moved out. Valid exactly once.
		[[nodiscard]] std::string take();

	private:
		journal_fields& add_integer(std::string_view key, std::int64_t value);
		journal_fields& add_real(std::string_view key, double value);
		void begin_key(std::string_view key);

		std::string m_text;  // accumulates `"key":value` pairs; take() wraps it in braces
	};

	class agent_journal
	{
	public:
		// What a drain reports alongside the events themselves.
		struct drain_result
		{
			std::uint64_t cursor = 0;   // pass as the next `since`
			std::uint64_t dropped = 0;  // events evicted UNREAD since the previous drain (never silent)
			bool truncated = false;     // the max was hit: more events are already waiting
		};

		// What a query reports alongside the events themselves. Nothing here is accounting: a query
		// owns no cursor, so it has nothing to move and nothing to clear.
		struct query_result
		{
			std::uint64_t now_ms = 0;                // the journal clock when the query ran
			std::uint64_t newest_seq = 0;            // the newest seq ever recorded (0 before the first event)
			std::uint64_t oldest_seq_retained = 0;   // the oldest seq still in the ring (next_seq when empty)
			std::uint64_t oldest_t_ms_retained = 0;  // its t_ms, so a window reaching past the ring is visible
			bool more_older = false;                 // matching events older than the last one returned exist
			std::uint64_t older_before_seq = 0;      // pass as before_seq to page older (set when more_older)
		};

		static agent_journal& get();

		agent_journal(const agent_journal&) = delete;
		agent_journal& operator=(const agent_journal&) = delete;

		// The whole cost an emission site pays when its channel is off: one relaxed atomic load and a
		// mask test. Call it before building any fields.
		[[nodiscard]] bool enabled(journal_channel channel) const
		{
			return (m_enabled_mask.load(std::memory_order_relaxed) & channel_bit(channel)) != 0;
		}

		// Records one event. Safe from ANY thread. Never logs, never throws.
		void append(journal_channel channel, std::string_view type, std::string data);

		// Advances the frame counter. Called once per frame from the application loop, before the frame's
		// work, so every event appended during the frame carries that frame's number.
		void begin_frame();

		[[nodiscard]] std::uint64_t frame() const
		{
			return m_frame.load(std::memory_order_relaxed);
		}

		// Copies retained events with seq >= `since` that `selector` admits (a default-constructed one
		// admits everything - see journal_selector) into `out`, up to max_events. The ring is NOT emptied
		// by this - a cursor is where a caller got to, not where the data went, so the same window
		// re-drains identically until eviction. `accounting` says whether this drain owns the dropped
		// counter and the read mark (journal_drain_accounting); it is spelled at every call site because a
		// bare bool there would hide which of the two a reply is doing.
		drain_result drain(std::uint64_t since, std::size_t max_events, const journal_selector& selector,
		                   std::vector<journal_event>& out, journal_drain_accounting accounting);

		// Like drain but observes nothing: the dropped counter and the read cursor are untouched. This is
		// how a pending wait_for examines the events appended each frame without stealing them from the
		// caller's own drain accounting. Returns the seq to pass next (one past the newest event copied,
		// so a peek cut short by max_events resumes exactly where it stopped) - which is what keeps a
		// long-pending wait to a bounded amount of work per frame.
		std::uint64_t peek(std::uint64_t since, std::size_t max_events, std::vector<journal_event>& out) const;

		// The event-log read: copies the NEWEST max_events retained events that `window` and `selector`
		// admit into `out`, NEWEST FIRST. Const on purpose - a query never moves the read cursor or clears
		// the dropped counter, so any number of readers can look without stealing from the drain's pager.
		query_result query(const journal_window& window, std::size_t max_events, const journal_selector& selector,
		                   std::vector<journal_event>& out) const;

		// The seq the NEXT appended event will carry - a wait registers this as its scan start, so it
		// matches only events that arrive after it was registered.
		[[nodiscard]] std::uint64_t next_seq() const;

		// Switches a channel on or off. Used by journal_config so a noisy channel cannot flood the ring
		// during an unrelated test.
		void set_enabled(journal_channel channel, bool on);

		// Resizes the ring, keeping the newest events that still fit. Anything discarded that was never
		// read counts as dropped, like a normal eviction. The value is clamped to the capacity bounds and
		// the effective capacity is returned.
		std::size_t set_capacity(std::size_t capacity);

		[[nodiscard]] std::size_t capacity() const;

	private:
		agent_journal();

		// The log observer (part 4's log::set_observer hook): folds warnings and errors into net.log.
		// Runs on whichever thread logged and must neither log nor throw.
		static void on_log_line(void* context, hb::log::level entry_level, std::string_view message);

		[[nodiscard]] static constexpr std::uint32_t channel_bit(journal_channel channel)
		{
			return 1u << static_cast<std::uint32_t>(channel);
		}

		// Milliseconds since the journal came up: the clock every event's t_ms is read from.
		[[nodiscard]] std::uint64_t elapsed_ms() const;

		// Records the eviction of one event, counting it as dropped when nobody had read it yet.
		// Caller holds m_mutex.
		void note_evicted(const journal_event& evicted);

		// Every channel on: recording is on by default in a testing build (the contract), and a caller
		// switches off what it does not want.
		std::atomic<std::uint32_t> m_enabled_mask{~0u};
		std::atomic<std::uint64_t> m_frame{0};

		mutable std::mutex m_mutex;
		std::vector<journal_event> m_ring;  // m_ring.size() IS the capacity; m_head/m_size ride inside it
		std::size_t m_head = 0;             // index of the oldest retained event
		std::size_t m_size = 0;
		std::uint64_t m_next_seq = 1;       // seq 0 is never used, so `since: 0` means "everything retained"
		std::uint64_t m_read_cursor = 0;    // the cursor the last drain reported
		std::uint64_t m_dropped_unread = 0; // evicted with seq >= m_read_cursor since that drain
		std::chrono::steady_clock::time_point m_started_at;
	};

	// Records one event when its channel is on. `build` runs ONLY then, so a disabled channel costs the
	// enabled() test and nothing else - no field formatting, no allocation.
	//
	//   journal_record(journal_channel::audio_sound, "sound_play", [&](journal_fields& fields)
	//   {
	//       fields.add("id", def.id).add("source", source);
	//   });
	template <typename build_fields>
	void journal_record(journal_channel channel, std::string_view type, build_fields&& build)
	{
		agent_journal& journal = agent_journal::get();
		if (!journal.enabled(channel))
		{
			return;
		}
		journal_fields fields;
		build(fields);
		journal.append(channel, type, fields.take());
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
