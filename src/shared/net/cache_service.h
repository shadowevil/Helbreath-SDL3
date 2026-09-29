#pragma once

#include "shared/db/database.h"
#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hb::shared::net
{

	// HOW LONG A LIVE world.db EDIT MAY TAKE TO REACH A CLIENT (.claude/design/plans/partial/cache-system.md,
	// force-push). It is the period of a FULL sweep, not the period of a call: the sweep is sliced one resource
	// per pass (recheck_next below), so a server calls the recheck this often divided by its resource count and
	// no single tick pays for the whole set. Measured before slicing, a whole-set recheck cost 110-260 ms on
	// the world loop thread in a Debug build with no clients and no NPC load - a stall every five seconds, big
	// enough to bunch a walking player's steps into a burst the movement gate then refused.
	//
	// SHARED BY BOTH SERVERS because both now sweep: the world server for the in-world resources, and the login
	// server for the char-select resources it derives from the same world.db (a cold start could otherwise read
	// an unseeded world.db once and serve near-empty blobs for the life of the process).
	inline constexpr double cache_recheck_interval_seconds = 5.0;

	// Server-side authority for the client cache (.claude/design/plans/partial/cache-system.md). At load it reads each resource
	// it OWNS from world.db, serializes it to canonical bytes, and hashes them (shared/util/hash.h); it answers
	// a client's cache_sync_request with UNCHANGED or the fresh bytes, and a periodic recheck() re-reads the
	// data and yields a cache_update for every resource whose hash changed (the force-push path). Both the login
	// server (char-select resources) and the world server (in-world resources) own an instance, each configured
	// with the subset of resources it serves. Serialization lives here only; the client re-hashes the exact
	// bytes it stored and never re-serializes, so the two sides cannot disagree on the hashed bytes.
	class cache_service
	{
	public:
		// Loads the OWNED resources from world.db for each locale (enUS today) and hashes them. Structure
		// resources (archetype_presets) are locale-free and loaded once. Returns false only on a hard failure;
		// an empty resource is fine (an empty blob still hashes to a stable value).
		[[nodiscard]] bool load(hb::shared::db::database& world, std::span<const cache_resource> owned,
		                        std::span<const std::string> locales);

		// Builds the answer to a client handshake: for each requested resource this service owns, UNCHANGED when
		// the client's hash matches the current one, else the fresh hash + canonical bytes. A request for a
		// resource this service does not own is answered UNCHANGED/0 (another server/phase is its authority), so
		// the response never silently drops an entry.
		[[nodiscard]] cache_sync_response handle(const cache_sync_request& request) const;

		// Re-reads ONE owned resource from world.db, re-hashes it, and returns a ready-to-send cache_update if
		// its hash CHANGED since the last pass over it (localized resources are rebuilt for every locale and
		// pushed as push_locale's bytes). The force-push driver sends each returned update to every connected
		// client.
		//
		// ONE RESOURCE PER CALL, ROUND-ROBIN, and that is the whole point of the shape. This used to re-read,
		// re-serialize and re-hash the ENTIRE owned set in a single call on the world loop's own thread, which
		// measured 110-260 ms in a Debug build with nothing else running - a stall the loop then paid every
		// five seconds, long enough to bunch a walking player's steps into a burst the anti-speedhack gate
		// refused (user report 2026-09-08, and the fault that put the tick-hitch warning in world_runtime).
		// Sliced, the same sweep costs the same total and no single tick pays more than one resource's share.
		//
		// Call it every (the freshness you want) / recheck_resource_count() seconds: the full set is covered
		// once per that many calls, so the staleness bound is unchanged from a whole-set recheck on the same
		// period.
		[[nodiscard]] std::vector<cache_update> recheck_next(hb::shared::db::database& world,
		                                                     const std::string& push_locale);

		// How many calls to recheck_next() cover the whole owned set once.
		[[nodiscard]] std::size_t recheck_resource_count() const { return m_owned.size(); }

		// recheck_next IN TWO HALVES, for a server that reads on another thread (the world server's persistence
		// worker, db_off_tick P2): next_recheck_resource() and locales() are taken on the owning thread, rebuild()
		// runs wherever `world` belongs and touches nothing of this service, and apply_rebuild() swaps the result
		// in on the owning thread, returning the update to push when the resource's hash moved.
		struct resource_entry
		{
			std::vector<std::uint8_t> bytes;
			std::uint64_t hash = 0;
		};
		struct rebuilt_resource
		{
			cache_resource resource{};
			// (locale, entry); a structure resource has one, under the empty locale
			std::vector<std::pair<std::string, resource_entry>> entries;
		};
		// The resource the next slice covers; advances the round-robin cursor. nullopt when nothing is owned.
		[[nodiscard]] std::optional<cache_resource> next_recheck_resource();
		[[nodiscard]] const std::vector<std::string>& locales() const { return m_locales; }
		[[nodiscard]] static rebuilt_resource rebuild(hb::shared::db::database& world, cache_resource resource,
		                                              std::span<const std::string> locales);
		[[nodiscard]] std::optional<cache_update> apply_rebuild(rebuilt_resource rebuilt,
		                                                        const std::string& push_locale);

		// What the loaded entries add up to. DIAGNOSTICS ONLY: a caller weighs them against what a seeded
		// database should produce, so a server that read world.db before it was seeded can say so instead of
		// serving near-empty blobs in silence (loginserver/app.cpp's cold-start check).
		[[nodiscard]] std::size_t total_bytes() const;
		[[nodiscard]] std::size_t entry_count() const { return m_entries.size(); }

#ifdef DEF_CLAUDE_TESTING
		// DOES A SEEDED COLUMN ACTUALLY REACH THE CLIENT? Driven with synthetic world.db records and no
		// database, this walks one status_effects row all the way to the bytes a client parses: record ->
		// cache row -> canonical blob -> parsed row.
		//
		// IT EXISTS BECAUSE THAT QUESTION HAS NOW BEEN ANSWERED WRONG FOUR TIMES. `roll_group`,
		// `speed_scale_pct`, `castable_in_no_damage_zone` and now the two illusion flags were each decided,
		// migrated, seeded and read by a consumer - with the ONE hop that copies the value out of the record
		// never written. Every check passes in that state: the migration applies, the acceptance diff matches,
		// the boot log is clean, and the feature is silently inert. Nothing that inspects the database or the
		// running game can tell "the flag is 0 because nobody was seeded" from "the flag is 0 because nothing
		// reads the column", so the assertion has to be made here or not at all.
		//
		// Add a case to this table for every future column that has to travel to the client.
		[[nodiscard]] static bool self_test_status_effect_projection();

		// THE SPELL TOOLTIP NUMBERS, WHICH ARE THE ONE PROJECTION IN THIS FILE THAT IS AN ARGUMENT RATHER THAN
		// A COPY. Every other cache field is "read the column, write the field"; these are DERIVED - which
		// outcome in a set is the one a description quotes, and for a field spell, which SET that outcome even
		// lives on. Driven with synthetic spell_outcomes records and no database.
		//
		// IT EXISTS BECAUSE THE ONE-HOP MISTAKE IS INVISIBLE AND CONFIDENT. A field spell's own outcome set
		// holds a `place_field` row whose OWN magnitude columns are 0 and unread; the numbers a player takes
		// live on the separate set it names through `field_outcome_set_id`. Reading the placing row's magnitude,
		// or its `apply_status` sibling's duration in place of the field's lifetime, produces a tooltip that is
		// wrong by a factor rather than blank - Poison Cloud claiming its cloud hangs for 8 seconds when it
		// hangs for 30 - and nothing in a running game distinguishes that from correct authoring.
		[[nodiscard]] static bool self_test_spell_tooltip_projection();
#endif

	private:
		// entries keyed by (resource, locale); structure resources are stored under the empty locale.
		using entry_map = std::map<std::pair<cache_resource, std::string>, resource_entry>;

		// THE ONLY WAY AN ENTRY IS MADE, so its hash is always the hash of ITS OWN bytes. The pair used to be
		// assembled by hand at four sites, and the whole cache contract - "the client's hash matches, so its
		// copy is current" - rests on the two never being set apart.
		[[nodiscard]] static resource_entry make_entry(std::vector<std::uint8_t> bytes);

		// reads + serializes + hashes every owned resource/locale into a fresh map. ONE caller: load(). It is
		// NOT what recheck_next uses - that walks one resource per pass and compares hashes in place, which is
		// the whole point of the slicing (a whole-set rebuild cost 110-260 ms on the loop thread).
		[[nodiscard]] entry_map build(hb::shared::db::database& world) const;

		entry_map m_entries;
		std::vector<cache_resource> m_owned;
		std::vector<std::string> m_locales;
		// where the next recheck_next() picks up in m_owned. Wraps; reset by load(), which rebuilds everything
		// anyway. A cursor rather than a timestamp per resource because the order is fixed and the only
		// property that matters is that every resource comes round once per sweep.
		std::size_t m_recheck_cursor = 0;
	};

} // namespace hb::shared::net
