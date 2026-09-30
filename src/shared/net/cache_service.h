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

	// HOW LONG A LIVE hb_world EDIT MAY TAKE TO REACH A CLIENT: the period of one whole sweep, on each server's
	// reader thread (db_off_tick P5). The user, 2026-09-29: "cache update is very seldom going to happen, and if
	// it needs to happen on demand it will be an admin command to update everyones cache. So cache only needs to
	// be checked efficiently every 60 seconds or so". Shared by both servers; the login server's sweep is also
	// its cold-start recovery.
	inline constexpr double cache_recheck_interval_seconds = 60.0;

	// A REBUILD'S READS OF hb_world, WITH ANY FAILURE REMEMBERED. The facade clears last_failure() at every
	// call, so a check after the last SELECT alone misses an earlier one, whose empty blob would then be pushed
	// as the new truth.
	class cache_catalog_reader
	{
	public:
		explicit cache_catalog_reader(hb::shared::db::database& world);

		// database::select, counted, and a failure recorded.
		[[nodiscard]] std::vector<hb::shared::db::row> select(const std::string& table,
		                                                      const std::vector<std::string>& columns,
		                                                      const hb::shared::db::where& condition);

		[[nodiscard]] bool failed() const
		{
			return m_failed;
		}
		[[nodiscard]] std::size_t statements() const
		{
			return m_statements;
		}

	private:
		hb::shared::db::database& m_world;
		bool m_failed = false;
		std::size_t m_statements = 0;
	};

	// Server-side authority for the client cache (.claude/design/plans/partial/cache-system.md). At load it reads each resource
	// it OWNS from world.db, serializes it to canonical bytes, and hashes them (shared/util/hash.h); it answers
	// a client's cache_sync_request with UNCHANGED or the fresh bytes, and a sweep (rebuild_all on a reader
	// thread, apply_rebuild_all on the owner) yields a cache_update for every resource whose hash changed (the
	// force-push path). Both the login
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

		// THE SWEEP, IN TWO HALVES (db_off_tick P5): owned() and locales() are copied on the owning thread,
		// rebuild_all() runs on the reader thread that owns `world` and touches nothing of this service, and
		// apply_rebuild_all() swaps the result in on the owning thread. Every owned resource is rebuilt in one
		// pass, and every loc_* resource from ONE localization read per locale.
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
		struct rebuilt_set
		{
			std::vector<rebuilt_resource> resources;
			// Every read succeeded. An untrusted set is never swapped in: a failed read built an empty blob.
			bool trusted = false;
			// What the sweep cost, for its log line.
			std::size_t statements = 0;
			std::size_t localization_rows = 0;
			double read_seconds = 0.0;
		};
		[[nodiscard]] const std::vector<cache_resource>& owned() const
		{
			return m_owned;
		}
		[[nodiscard]] const std::vector<std::string>& locales() const
		{
			return m_locales;
		}
		[[nodiscard]] static rebuilt_set rebuild_all(hb::shared::db::database& world,
		                                             std::span<const cache_resource> owned,
		                                             std::span<const std::string> locales);
		// One ready-to-send update per resource whose hash moved, carrying push_locale's bytes for a localized
		// one. The caller sends each to every connected client that handles cache_update.
		[[nodiscard]] std::vector<cache_update> apply_rebuild_all(rebuilt_set rebuilt, const std::string& push_locale);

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

		// Swaps one rebuilt resource in; the update to push when its hash moved.
		[[nodiscard]] std::optional<cache_update> apply_rebuild(rebuilt_resource rebuilt,
		                                                        const std::string& push_locale);

		entry_map m_entries;
		std::vector<cache_resource> m_owned;
		std::vector<std::string> m_locales;
	};

} // namespace hb::shared::net
