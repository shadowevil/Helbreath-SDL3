#pragma once

#include "map_service.h"
#include "persistence_character.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

	// One reserved-but-not-yet-claimed world entry: the world server holds the validated spawn and a slot
	// until the client claims it or the deadline passes.
	struct pending_entry
	{
		std::string ticket; // single-use, lowercase hex
		std::int64_t account_id = 0;
		std::int64_t character_id = 0;
		std::string character_name;
		// HB-0886: the session's connection_ledger row (preload_request.connection_id); 0 = none
		std::int64_t connection_id = 0;
		std::int64_t map_id = 0; // resolved spawn map (hb_world maps.id)
		spawn_point spawn;
		bool recalled = false; // the stored position was unusable: the claim saves the landing tile (HB-0483)
		double deadline_seconds = 0.0; // absolute monotonic deadline (loop clock)
		// The whole character, read by the preload job (db_off_tick P4): the claim restores it with no read.
		stored_character character;
	};

	// The world server's reservation table. Small N (bounded by max_players), so a flat vector with linear
	// scans is the right shape; networking-free so it can be unit-tested.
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

		// Drops every reservation of an account (HB-0886: a ban); how many went.
		std::size_t cancel_account(std::int64_t account_id);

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
