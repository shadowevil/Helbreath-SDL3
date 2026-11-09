#pragma once

#include "combat_config.h"
#include "leveling.h"
#include "player_statistics.h"
#include "sky_service.h"

#include "shared/game/shop.h"
#include "shared/util/claude_testing.h"
#include "shared/util/config.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace hb::server
{

	// Ground-item + inventory tunables, from the worldserver.json "items" block (so non-technical
	// edits need no rebuild): items.ground.* and items.inventory_max. Defaults applied when a key is missing.
	struct ground_item_config
	{
		int per_tile_max = 12;       // max items stacked on one tile; a drop onto a full tile is rejected
		int lifetime_ms = 300000;    // a dropped item despawns this long after it lands (5 minutes)
		int owner_protect_ms = 15000; // the owner-only pickup head-start after a drop (15 seconds)
		int inventory_max = 50;      // the bag limit in SLOTS: bag and worn rows count, a stack is one, gold none

		[[nodiscard]] bool operator==(const ground_item_config&) const = default;
	};

	// Creature behaviour dials that span every template (worldserver.json "creatures"); see
	// decisions/server-tuning.md. The three factors are multipliers on the authored values, 1.0 = as authored.
	struct creature_tuning
	{
		double attack_min_seconds = 0.6;   // floor on the rest between two swings, whatever the template says
		int attack_variance_ms = 700;      // each swing rests the template delay less a roll of 0..this
		double wander_stay_chance = 0.25;  // chance a wandering creature idles one more delay
		double sleep_grace_seconds = 60.0; // a settled creature sleeps once no player was in range this long
		int activation_view_percent = 150; // a creature wakes at this percent of the 20-tile view range
		int respawn_jitter_ms = 3000;      // a respawn countdown is the spawn's delay plus a roll of 0..this
		// HB-0394 (1999 cadence): each creature adds a roll of 0..this-1 to its action times, once, at spawn
		// (Game.cpp:8907); and every beat rounds up past a whole action tick, 1999's 300 ms timer (0 = off).
		int action_jitter_ms = 300;
		int action_tick_ms = 300;
		// HB-0390 (user, 2026-10-07): a fresh spawn simulates this long even unseen, then sleeps out of range.
		double spawn_active_seconds = 60.0;
		// HB-0390 (user, 2026-10-08): after boot every map respawns this long (3 minutes), player or not;
		// then only a map with a player does.
		double boot_spawn_window_seconds = 180.0;
		double damage_factor = 1.0;        // on every creature's rolled damage, at the swing
		double health_factor = 1.0;        // on a creature's rolled max HP, when it spawns
		double respawn_rate_factor = 1.0;  // 2.0 respawns twice as fast: divides a countdown when it starts
		bool regen_enabled = true;         // the master switch of creature regeneration
		// HB-0395 (user, 2026-10-07): each creature rolls its mana regen interval in this range once, at spawn, and
		// each regen restores a roll of this percent range of its max MP, capped.
		double mana_regen_min_seconds = 5.0;
		double mana_regen_max_seconds = 10.0;
		int mana_regen_min_percent = 1;
		int mana_regen_max_percent = 5;

		[[nodiscard]] bool operator==(const creature_tuning&) const = default;
	};

	// worldserver.json "players".
	struct player_tuning
	{
		// How long a just-arrived player cannot be hunted or harmed, unless their first input ends it (HB-0151).
		double arrival_grace_seconds = 10.0;

		[[nodiscard]] bool operator==(const player_tuning&) const = default;
	};

	// worldserver.json "summons" (HB-0412): the lifetime of every conjured creature.
	// The city hall officer's rules (HB-0519).
	struct city_hall_tuning
	{
		// Minutes between two civilian <-> combatant switches (user, 2026-10-13).
		int switch_cooldown_minutes = 60;

		[[nodiscard]] bool operator==(const city_hall_tuning&) const = default;
	};

	struct summon_tuning
	{
		// Minutes a summon lasts from the moment it is conjured (user, 2026-10-08: "a time limit of 10m per summon").
		int lifetime_minutes = 10;

		[[nodiscard]] bool operator==(const summon_tuning&) const = default;
	};

	// worldserver.json "chat": the per-player token bucket.
	struct chat_tuning
	{
		double rate_period_seconds = 2.0; // one line is earned back this often
		int rate_burst = 3;               // lines a player may send at once
		// HB-0844: how long an offline owner's linked copy, once read, answers lookups before it is read again (user,
		// 2026-11-09: "Read from database and cache for 30 minutes")
		double link_cache_seconds = 1800.0;
		// HB-0844: how long a linked copy precached at delivery lives if nobody hovers it (user, 2026-11-09: "precache
		// for 15 seconds, then drop if no one looks at it")
		double link_precache_seconds = 15.0;

		[[nodiscard]] bool operator==(const chat_tuning&) const = default;
	};

	// worldserver.json "scripts" (HB-0395): the script framework's own dials.
	struct script_tuning
	{
		// How often every script's state is written to scripts/metadata (plan creature_scripting sect. 5a).
		double state_save_seconds = 60.0;
		// The chance (0-100) any spawn that can take a modifier rolls for one; the rest spawn plain. User, 2026-10-07:
		// "50% normal". It replaces the per-type creatures.modifier_chance_percent, which nothing reads now.
		int modifier_chance_percent = 50;

		[[nodiscard]] bool operator==(const script_tuning&) const = default;
	};

	// Everything worldserver.json tunes that a reload can swap, as the world runtime reads it.
	struct world_config
	{
		combat_config combat;
		leveling_config leveling;
		ground_item_config ground;
		sky_config sky;
		creature_tuning creatures;
		player_tuning players;
		chat_tuning chat;
		script_tuning scripts;
		statistics_tuning statistics;
		summon_tuning summons;
		city_hall_tuning city_hall;
		hb::shared::game::shop_rates shop; // rounded to per-mille as built, the numbers world_rules sends
		// HB-0516: shop.city_tax_percent, server-only - never in world_rules, a packet or a notice
		static constexpr int default_city_tax_percent = 3;
		int city_tax_percent = default_city_tax_percent;
		// HB-0537: shop.buyback_pool_max, the sales a character can buy back; past it the oldest is dropped
		static constexpr int default_buyback_pool_max = 12;
		int buyback_pool_max = default_buyback_pool_max;
		// HB-0887: ledger.enforce - off (grace): a stack that disagrees with its ledger balance is recorded and the
		// ledger adopts it; on: the stack is set to the ledger amount and the holder flagged
		bool ledger_enforce = false;
		// HB-0889: ledger.audit_minutes - how often the server-wide audit and orphan sweep run (also once at boot)
		static constexpr int default_ledger_audit_minutes = 15;
		static constexpr int ledger_audit_minutes_min = 1;
		int ledger_audit_minutes = default_ledger_audit_minutes;
		// HB-0845: persistence.economy_pause_seconds - how long MySQL may stay out of reach before buys, sales, mail,
		// drops, pickups and warehouse moves answer "try again" (two connection retries of 5 s by default)
		static constexpr double default_economy_pause_seconds = 10.0;
		static constexpr double economy_pause_seconds_min = 1.0;
		static constexpr double economy_pause_seconds_max = 600.0;
		double economy_pause_seconds = default_economy_pause_seconds;
		std::size_t max_players = 500;
	};

	// The highest values any character holds: a reload may not lower a cap below them (user, 2026-10-01).
	struct held_maxima
	{
		int per_stat = 0; // the highest single stat
		int level = 0;

		void raise(const stat_block& stats);
	};

	// What one reload does: the document the server runs afterwards and the lines to log.
	struct reload_plan
	{
		nlohmann::json running;
		std::vector<std::string> lines;    // one per changed key that was applied, or put back to the running value
		std::vector<std::string> warnings; // one per changed key that was not, and the loud ones
		bool changed = false;              // `running` differs from before
		std::size_t applied = 0;           // keys whose running value moved: what "N key(s) applied" counts
	};

	// The world server's key table: every worldserver.json key with its default, range, reload class and comment.
	[[nodiscard]] const hb::shared::config::key_table& world_key_table();
	// The comment lines the written worldserver.json opens with.
	[[nodiscard]] std::span<const std::string> world_config_header();

	// The rules that span two keys (a minimum above its maximum); a fault each, empty when the document is sound.
	[[nodiscard]] std::vector<std::string> cross_check_world_config(const nlohmann::json& document);
	// What the seven stats of a character at the level cap can sum to (user, 2026-10-03: not a setting): the creation
	// sum plus every level's points, and never more than seven stats at the per-stat cap.
	[[nodiscard]] int stat_total_max(const combat_config& combat, const leveling_config& leveling);
	// Builds the runtime's config from a checked document.
	[[nodiscard]] world_config build_world_config(const nlohmann::json& document);

	// Decides each changed key: `seen` is the files' last content, `running` what the server runs, `candidate` the
	// files now. A live key moves, a restart key is named and kept, a cap lowered below `held` is refused.
	[[nodiscard]] reload_plan plan_reload(const nlohmann::json& running, const nlohmann::json& seen,
	                                      const nlohmann::json& candidate, const held_maxima& held);

	// Watches worldserver.json and its local override and turns a finished, changed save into a config to apply.
	class config_reloader
	{
	public:
		// How often the tick asks; a change is acted on one poll after it stops moving (2 to 4 s after the save).
		static constexpr double poll_interval_seconds = 2.0;

		// `booted` is the load the server started on.
		config_reloader(const std::filesystem::path& base, const std::filesystem::path& local,
		                const hb::shared::config::candidate& booted);

		// The config to swap in, or nullopt: nothing changed, the save is still moving, or the files were refused.
		[[nodiscard]] std::optional<world_config> poll(const held_maxima& held);

	private:
		std::array<std::filesystem::path, 2> m_files;
		hb::shared::config::file_watch m_watch;
		std::uint64_t m_content_hash = 0;
		nlohmann::json m_seen;    // the files' content at the last accepted load
		nlohmann::json m_running; // what the server runs: `m_seen` less the keys that wait for a restart
	};

#ifdef DEF_CLAUDE_TESTING
	// The table against the parsers' own defaults, the cross rules, the reload plan and a reloader on real files.
	[[nodiscard]] bool self_test_world_config(const std::filesystem::path& scratch_dir);
#endif

} // namespace hb::server
