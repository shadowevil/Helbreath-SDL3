#include "agent_journal.h"

#ifdef DEF_CLAUDE_TESTING

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <utility>

namespace hb::client
{
	namespace
	{

		// Bytes below this are control characters JSON must escape.
		constexpr std::uint8_t first_printable_byte = 0x20;
		// Bytes at or above this are non-ASCII. Everything we author is ASCII (coding standards), but a log
		// line can carry a stray byte from a path or an OS message - and one invalid UTF-8 byte makes the
		// whole drain reply unparseable, which reads to the caller as "the bridge broke". Substituting keeps
		// the reply honest about everything else in it.
		constexpr std::uint8_t first_non_ascii_byte = 0x80;
		constexpr char non_ascii_substitute = '?';

		// Appends `text` as a JSON string literal (quotes included) with the required escapes.
		void append_json_string(std::string& out, std::string_view text)
		{
			out.push_back('"');
			for (const char raw : text)
			{
				const auto byte = static_cast<std::uint8_t>(raw);
				switch (raw)
				{
				case '"':
					out.append("\\\"");
					continue;
				case '\\':
					out.append("\\\\");
					continue;
				case '\n':
					out.append("\\n");
					continue;
				case '\r':
					out.append("\\r");
					continue;
				case '\t':
					out.append("\\t");
					continue;
				case '\b':
					out.append("\\b");
					continue;
				case '\f':
					out.append("\\f");
					continue;
				default:
					break;
				}
				if (byte < first_printable_byte)
				{
					out.append(std::format("\\u{:04x}", static_cast<std::uint32_t>(byte)));
					continue;
				}
				if (byte >= first_non_ascii_byte)
				{
					out.push_back(non_ascii_substitute);
					continue;
				}
				out.push_back(raw);
			}
			out.push_back('"');
		}

		// The wire name of a log level (log_line's `level` field).
		[[nodiscard]] std::string_view level_name(hb::log::level entry_level)
		{
			switch (entry_level)
			{
			case hb::log::level::debug:
				return "debug";
			case hb::log::level::info:
				return "info";
			case hb::log::level::warning:
				return "warning";
			case hb::log::level::error:
				return "error";
			default:
				return "unknown";
			}
		}

		// Which component raised a captured log line. This journal only ever sees the client's own logger,
		// but the field is carried so a consumer never has to infer it.
		constexpr std::string_view log_component_name = "client";

	} // namespace

	//-----------------------------------------------------------------------------
	// journal_fields
	//-----------------------------------------------------------------------------

	void journal_fields::begin_key(std::string_view key)
	{
		if (!m_text.empty())
		{
			m_text.push_back(',');
		}
		append_json_string(m_text, key);
		m_text.push_back(':');
	}

	journal_fields& journal_fields::add(std::string_view key, std::string_view value)
	{
		begin_key(key);
		append_json_string(m_text, value);
		return *this;
	}

	journal_fields& journal_fields::add(std::string_view key, const char* value)
	{
		return add(key, value != nullptr ? std::string_view{value} : std::string_view{});
	}

	journal_fields& journal_fields::add(std::string_view key, bool value)
	{
		begin_key(key);
		m_text.append(value ? "true" : "false");
		return *this;
	}

	journal_fields& journal_fields::add_integer(std::string_view key, std::int64_t value)
	{
		begin_key(key);
		m_text.append(std::format("{}", value));
		return *this;
	}

	journal_fields& journal_fields::add_real(std::string_view key, double value)
	{
		begin_key(key);
		// a non-finite double has no JSON spelling; recording 0 keeps the reply parseable
		m_text.append(std::isfinite(value) ? std::format("{}", value) : "0");
		return *this;
	}

	std::string journal_fields::take()
	{
		std::string finished;
		finished.reserve(m_text.size() + 2);
		finished.push_back('{');
		finished.append(m_text);
		finished.push_back('}');
		m_text.clear();
		return finished;
	}

	//-----------------------------------------------------------------------------
	// agent_journal
	//-----------------------------------------------------------------------------

	agent_journal& agent_journal::get()
	{
		static agent_journal instance;
		return instance;
	}

	agent_journal::agent_journal()
		: m_ring(journal_default_capacity), m_started_at(std::chrono::steady_clock::now())
	{
		// Claim the shared logger's single observer slot for net.log. The journal is a process-lifetime
		// singleton and never deregisters, which is exactly what log::set_observer's removal caveat asks
		// for (a context must outlive its own deregistration).
		hb::log::set_observer(&agent_journal::on_log_line, this);
	}

	void agent_journal::on_log_line(void* context, hb::log::level entry_level, std::string_view message)
	{
		// warning and error only, by default and for now: debug is enormous and client.log remains the
		// place to read it in full (the contract). The two levels split by SEVERITY across the diagnostic
		// channels, so an agent can subscribe to failures alone.
		journal_channel channel = journal_channel::client_warnings;
		if (entry_level == hb::log::level::error)
		{
			channel = journal_channel::client_errors;
		}
		else if (entry_level != hb::log::level::warning)
		{
			return;
		}
		auto* journal = static_cast<agent_journal*>(context);
		if (journal == nullptr || !journal->enabled(channel))
		{
			return;
		}
		// This runs on whichever thread logged, with the logger's lock released. It must not log (that
		// recurses through the same funnel) and must not throw back into the logger.
		try
		{
			journal_fields fields;
			fields.add("level", level_name(entry_level))
				.add("message", message)
				.add("component", log_component_name);
			journal->append(channel, "log_line", fields.take());
		}
		catch (...)
		{
			// nothing to do and nowhere to say it: dropping one journal line is strictly better than
			// unwinding out of a log call
		}
	}

	void agent_journal::begin_frame()
	{
		m_frame.fetch_add(1, std::memory_order_relaxed);
	}

	std::uint64_t agent_journal::elapsed_ms() const
	{
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - m_started_at);
		return static_cast<std::uint64_t>(elapsed.count());
	}

	void agent_journal::note_evicted(const journal_event& evicted)
	{
		if (evicted.seq >= m_read_cursor)
		{
			++m_dropped_unread;  // nobody had drained this one: it is a real loss and must be reported
		}
	}

	void agent_journal::append(journal_channel channel, std::string_view type, std::string data)
	{
		if (!enabled(channel))
		{
			return;  // re-checked under no lock: journal_record already tested it, direct callers may not have
		}
		const std::uint64_t elapsed = elapsed_ms();
		const auto frame_now = m_frame.load(std::memory_order_relaxed);
		try
		{
			const std::lock_guard<std::mutex> guard(m_mutex);
			const std::size_t capacity = m_ring.size();
			if (capacity == 0)
			{
				return;
			}
			if (m_size == capacity)
			{
				// drop-oldest on overflow
				note_evicted(m_ring[m_head]);
				m_head = (m_head + 1) % capacity;
				--m_size;
			}
			const std::size_t slot = (m_head + m_size) % capacity;
			journal_event& target = m_ring[slot];
			target.seq = m_next_seq++;
			target.t_ms = elapsed;
			target.frame = frame_now;
			target.channel = channel;
			target.type.assign(type);
			target.data = std::move(data);
			++m_size;
		}
		catch (...)
		{
			// an append is never worth taking the client down for, and the observer path must not throw
		}
	}

	agent_journal::drain_result agent_journal::drain(std::uint64_t since, std::size_t max_events,
	                                                 const journal_selector& selector,
	                                                 std::vector<journal_event>& out,
	                                                 journal_drain_accounting accounting)
	{
		drain_result result;
		const std::lock_guard<std::mutex> guard(m_mutex);
		const std::size_t capacity = m_ring.size();
		std::uint64_t last_returned = 0;
		for (std::size_t i = 0; i < m_size; ++i)
		{
			const journal_event& candidate = m_ring[(m_head + i) % capacity];
			if (candidate.seq < since)
			{
				continue;
			}
			if (!selector.matches(candidate.channel, candidate.type))
			{
				continue;
			}
			if (out.size() >= max_events)
			{
				result.truncated = true;
				break;
			}
			out.push_back(candidate);
			last_returned = candidate.seq;
		}
		// A truncated drain may only claim what it actually handed over, or the events past the cut would
		// be skipped forever. An untruncated one consumes everything recorded so far, including events the
		// caller's filter excluded - on EITHER axis, channel or type (it asked not to see them).
		result.cursor = result.truncated ? last_returned + 1 : m_next_seq;
		// The dropped count is REPORTED either way - an observing read that hid it would be worse than
		// one that repeats it - but only a consuming drain clears it and moves the read mark. Leaving the
		// mark where the paging caller put it also keeps note_evicted conservative: an eviction a side
		// read had already seen still counts as unread, which errs toward warning rather than silence.
		result.dropped = m_dropped_unread;
		if (accounting == journal_drain_accounting::consume)
		{
			m_dropped_unread = 0;
			m_read_cursor = result.cursor;
		}
		return result;
	}

	std::uint64_t agent_journal::peek(std::uint64_t since, std::size_t max_events,
	                                  std::vector<journal_event>& out) const
	{
		const std::lock_guard<std::mutex> guard(m_mutex);
		const std::size_t capacity = m_ring.size();
		const std::size_t room = out.size() + max_events;
		std::uint64_t last_copied = 0;
		for (std::size_t i = 0; i < m_size; ++i)
		{
			const journal_event& candidate = m_ring[(m_head + i) % capacity];
			if (candidate.seq < since)
			{
				continue;
			}
			if (out.size() >= room)
			{
				// cut short: resume from the event after the last one copied, next frame
				return last_copied != 0 ? last_copied + 1 : since;
			}
			out.push_back(candidate);
			last_copied = candidate.seq;
		}
		return m_next_seq;
	}

	agent_journal::query_result agent_journal::query(const journal_window& window, std::size_t max_events,
	                                                 const journal_selector& selector,
	                                                 std::vector<journal_event>& out) const
	{
		query_result result;
		result.now_ms = elapsed_ms();
		const std::lock_guard<std::mutex> guard(m_mutex);
		const std::size_t capacity = m_ring.size();
		result.newest_seq = m_next_seq - 1;
		result.oldest_seq_retained = m_size > 0 ? m_ring[m_head].seq : m_next_seq;
		result.oldest_t_ms_retained = m_size > 0 ? m_ring[m_head].t_ms : result.now_ms;
		// newest -> oldest, so the first max_events admitted ARE the newest ones
		for (std::size_t back = 0; back < m_size; ++back)
		{
			const journal_event& candidate = m_ring[(m_head + m_size - 1 - back) % capacity];
			if (window.after_seq && candidate.seq <= *window.after_seq)
			{
				break;  // seq only falls from here, so nothing further can be admitted
			}
			// t_ms is only NEARLY monotonic (an append reads the clock before taking the lock), so the time
			// bounds skip rather than stop the walk
			if (!window.admits(candidate) || !selector.matches(candidate.channel, candidate.type))
			{
				continue;
			}
			if (out.size() >= max_events)
			{
				result.more_older = true;
				result.older_before_seq = out.back().seq;
				break;
			}
			out.push_back(candidate);
		}
		return result;
	}

	std::uint64_t agent_journal::next_seq() const
	{
		const std::lock_guard<std::mutex> guard(m_mutex);
		return m_next_seq;
	}

	void agent_journal::set_enabled(journal_channel channel, bool on)
	{
		const std::uint32_t bit = channel_bit(channel);
		if (on)
		{
			m_enabled_mask.fetch_or(bit, std::memory_order_relaxed);
		}
		else
		{
			m_enabled_mask.fetch_and(~bit, std::memory_order_relaxed);
		}
	}

	std::size_t agent_journal::set_capacity(std::size_t capacity)
	{
		const std::size_t wanted = std::clamp(capacity, journal_min_capacity, journal_max_capacity);
		const std::lock_guard<std::mutex> guard(m_mutex);
		if (wanted == m_ring.size())
		{
			return wanted;
		}
		// keep the NEWEST events that still fit; anything a shrink discards is an eviction like any other
		const std::size_t keep = std::min(m_size, wanted);
		const std::size_t discard = m_size - keep;
		for (std::size_t i = 0; i < discard; ++i)
		{
			note_evicted(m_ring[(m_head + i) % m_ring.size()]);
		}
		std::vector<journal_event> resized(wanted);
		for (std::size_t i = 0; i < keep; ++i)
		{
			resized[i] = std::move(m_ring[(m_head + discard + i) % m_ring.size()]);
		}
		m_ring = std::move(resized);
		m_head = 0;
		m_size = keep;
		return wanted;
	}

	std::size_t agent_journal::capacity() const
	{
		const std::lock_guard<std::mutex> guard(m_mutex);
		return m_ring.size();
	}

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
