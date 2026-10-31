#pragma once

#include "shared/db/database.h"
#include "shared/game/spell_magnitude.h"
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

	// how long a live hb_world edit may take to reach a client: one whole sweep on each server's reader thread
	// (db_off_tick P5; user, 2026-09-29: "checked efficiently every 60 seconds or so")
	inline constexpr double cache_recheck_interval_seconds = 60.0;

	// A REBUILD'S READS OF hb_world, WITH ANY FAILURE REMEMBERED: the facade clears last_failure() at every call,
	// so an earlier failure would otherwise ship its empty blob as the truth.
	class cache_catalog_reader
	{
	public:
		explicit cache_catalog_reader(hb::shared::db::database& world);

		// database::select_rows, counted, and a failure recorded. Column i of the set is columns[i].
		[[nodiscard]] hb::shared::db::row_set select(const std::string& table, const std::vector<std::string>& columns,
		                                            const hb::shared::db::where& condition);

		// database::for_each_row, counted the same: each row handed to `visit` as the driver holds it, nothing
		// copied (HB-0221). Column i of the row is columns[i]. A failed read may have visited some rows first.
		void for_each(const std::string& table, const std::vector<std::string>& columns,
		              const hb::shared::db::where& condition, const hb::shared::db::row_visitor& visit);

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

	// WHAT ONE OUTCOME SET LETS A TOOLTIP QUOTE, kept apart from the loader so self_test_spell_tooltip_projection
	// can drive it with synthetic records
	struct spell_tooltip_numbers
	{
		// the spell's headline MAGNITUDE band AS AUTHORED (spells.md 4.74): unscaled, the bonus in its own field
		hb::shared::game::magnitude_band magnitude;
		std::int32_t status_ms = 0; // the first `apply_status` row's duration_ms
		// that same apply_status row's magnitude when its status really ticks (rider_tick_band), else the zero band
		hb::shared::game::magnitude_band status_tick;
		// THE ONE HOP A FIELD SPELL NEEDS (legacy world 0093/0094; .claude/design/plans/completed/ground_fields.md 7): its numbers,
		// rider included, live on the payload set its place_field row names
		std::int32_t field_duration_ms = 0; // the place_field row's own duration_ms = the field's LIFETIME
		hb::shared::game::magnitude_band field_magnitude;   // the PAYLOAD set's headline band, applied EACH TICK
		std::int32_t field_status_ms = 0;                   // the PAYLOAD set's rider duration
		hb::shared::game::magnitude_band field_status_tick; // the PAYLOAD set's rider magnitude, under the same gate
		int field_payload_set_id = 0; // the set every field_* number is copied from; 0 = this set places no field
		bool has_magnitude = false;
		bool has_status = false;
		bool has_field = false;
	};

	// What a server applies to the rows it projects, never sent as itself (HB-0516).
	struct cache_build_options
	{
		int city_tax_percent = 0; // items.value travels as after_city_tax(value, this)
	};

	// Server-side authority for the client cache (.claude/design/plans/partial/cache-system.md): owned resources
	// read, serialized to canonical bytes and hashed; the client re-hashes what it stored, so both agree.
	class cache_service
	{
	public:
		// Loads the OWNED resources for each locale and hashes them; false only on a hard failure (an empty blob still
		// hashes stably).
		[[nodiscard]] bool load(hb::shared::db::database& world, std::span<const cache_resource> owned,
		                        std::span<const std::string> locales, const cache_build_options& options = {});

		// The answer to a client handshake: UNCHANGED when the client's hash matches, else the fresh hash + bytes; a
		// resource this service does not own answers UNCHANGED/0.
		[[nodiscard]] cache_sync_response handle(const cache_sync_request& request) const;
		// The bytes held for an owned structure resource; empty when it is not owned or failed to load.
		[[nodiscard]] std::span<const std::uint8_t> structure_bytes(cache_resource resource) const;

		// THE SWEEP, IN TWO HALVES (db_off_tick P5): rebuild_all() on the reader thread that owns `world`, then
		// apply_rebuild_all() on the owning thread; one localization read per locale.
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
		[[nodiscard]] const cache_build_options& options() const
		{
			return m_options;
		}
		[[nodiscard]] static rebuilt_set rebuild_all(hb::shared::db::database& world,
		                                             std::span<const cache_resource> owned,
		                                             std::span<const std::string> locales,
		                                             const cache_build_options& options = {});
		// The updates a swap produced, per served locale (HB-0796): each list holds every moved structure resource
		// and that locale's own moved localized ones, one entry per resource. A session is sent its locale's list.
		using locale_updates = std::map<std::string, std::vector<cache_update>>;
		// Adds `more` to `into`, locale by locale (each resource is in one source only, so lists stay one-per-resource).
		static void merge_updates(locale_updates& into, locale_updates&& more);
		static void merge_updates(locale_updates& into, const locale_updates& more);

		// The ledger a client checks its cache against (HB-0796): every entry held under the empty locale or the served
		// one. A locale this service did not load is served as cache_default_locale, and the reply says so.
		[[nodiscard]] cache_ledger ledger(const std::string& locale) const;
		// The locale a request for `locale` is served under (the default when it was not loaded).
		[[nodiscard]] std::string served_locale(const std::string& locale) const;

		// The per-locale updates for every resource whose hash moved. The caller sends each session its locale's list.
		[[nodiscard]] locale_updates apply_rebuild_all(rebuilt_set rebuilt);

		// A STRUCTURE RESOURCE ITS OWNER SERIALIZES FROM STATE IT HOLDS, never read from hb_world here: the world
		// server's applied object catalog (resources 7 and 8, HB-0334), so a client gets exactly what the server
		// applies. Stored as given; the update to push when its hash moved. Refused (logged) for a localized resource
		// or one `owned` reads from the tables, which would be two sources for one resource.
		[[nodiscard]] locale_updates supply_structure(cache_resource resource, std::vector<std::uint8_t> bytes);
		// The localized twin (HB-0395, script_strings): one blob per locale, each stored under its locale; each
		// locale whose hash moved gets its own update. Refused (logged) for a structure resource or one `owned` reads
		// from the tables.
		[[nodiscard]] locale_updates supply_localized(
			cache_resource resource, std::vector<std::pair<std::string, std::vector<std::uint8_t>>> per_locale);

		// What the loaded entries add up to - DIAGNOSTICS ONLY, so a server that read an unseeded hb_world can say so
		// (loginserver/app.cpp's cold-start check).
		[[nodiscard]] std::size_t total_bytes() const;
		[[nodiscard]] std::size_t entry_count() const { return m_entries.size(); }

#ifdef DEF_CLAUDE_TESTING
		// THE loc_other SLICE (HB-0666): feeds rows of claimed and unclaimed namespaces for two locales through the
		// slicer and checks loc_other holds exactly the unclaimed ones and no key lands in two slices.
		[[nodiscard]] static bool self_test_loc_other();

		// HB-0796: ledger() == the entries held, each hash == fnv1a of handle()'s bytes at client_hash 0, an unknown
		// locale falls back and says so, and two locales' push lists carry their own bytes, one entry per resource.
		[[nodiscard]] static bool self_test_ledger_and_pushes();

		// DOES A SEEDED COLUMN ACTUALLY REACH THE CLIENT? Walks synthetic status_effects rows to the parsed bytes; add
		// a case for every future column that must travel (a missing read passes every other check).
		[[nodiscard]] static bool self_test_status_effect_projection();

		// THE SPELL TOOLTIP NUMBERS, the one DERIVED projection (which outcome a description quotes, and for a field
		// spell which set it lives on), driven with synthetic spell_outcomes rows.
		[[nodiscard]] static bool self_test_spell_tooltip_projection();
#endif

	private:
		// entries keyed by (resource, locale); structure resources are stored under the empty locale.
		using entry_map = std::map<std::pair<cache_resource, std::string>, resource_entry>;

		// THE ONLY WAY AN ENTRY IS MADE, so its hash is always the hash of its own bytes
		[[nodiscard]] static resource_entry make_entry(std::vector<std::uint8_t> bytes);

		// Swaps one rebuilt resource in; its updates are added to `updates` per locale when its hash moved.
		void apply_rebuild(rebuilt_resource rebuilt, locale_updates& updates);

		entry_map m_entries;
		std::vector<cache_resource> m_owned;
		std::vector<std::string> m_locales;
		cache_build_options m_options;
	};

} // namespace hb::shared::net
