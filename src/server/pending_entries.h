#pragma once

#include "map_service.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// One reserved-but-not-yet-claimed world entry: the login server preloaded this character
	// with a single-use ticket; the world server holds the validated spawn and a slot until
	// the client connects and claims it, or the claim deadline passes.
	struct pending_entry
	{
		std::string ticket; // single-use, lowercase hex
		std::int64_t account_id = 0;
		std::int64_t character_id = 0;
		std::string character_name;
		std::string map_name; // resolved spawn map (internal name)
		spawn_point spawn;
		double deadline_seconds = 0.0; // absolute monotonic deadline (loop clock)
	};

	// The world server's reservation table. Small N (bounded by max_players), so a flat
	// vector with linear scans is the right shape. All state is in-memory and transient -
	// nothing here is persisted. Deliberately networking-free so it can be unit-tested.
	class pending_entries
	{
	public:
		// Adds a reservation. A new reservation for an account that already has one supersedes
		// it (a re-issued enter-game replaces the stale pending entry).
		void reserve(pending_entry entry);

		// Removes and returns the entry for a ticket (a claim is single-use); nullopt if none.
		[[nodiscard]] std::optional<pending_entry> claim(std::string_view ticket);

		// Non-destructive lookup; nullptr if absent.
		[[nodiscard]] const pending_entry* find(std::string_view ticket) const;

		// Drops the reservation for a ticket if present (the login server's explicit cancel).
		void cancel(std::string_view ticket);

		[[nodiscard]] bool has_account(std::int64_t account_id) const;

		// Whether an unclaimed, unexpired-or-not-yet-swept reservation names this character. The login server's
		// delete guard reads it: a character being entered is not a character that may be deleted.
		[[nodiscard]] bool has_character(std::int64_t character_id) const;

		// Removes every entry whose deadline is at or before now; returns how many were dropped.
		std::size_t sweep(double now_seconds);

		[[nodiscard]] std::size_t size() const { return m_entries.size(); }

	private:
		std::vector<pending_entry> m_entries;
	};

} // namespace hb::server
